#include "application.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <jpeglib.h>
#include <limits>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <notaker/library.hpp>
#include <notaker/markdown.hpp>
#include <notaker/page_format.hpp>
#include <notaker/tools.hpp>
#include <numeric>
#include <png.h>
#include <poll.h>
#include <rummage/core/event_loop.hpp>
#include <rummage/platform/accessibility.hpp>
#include <rummage/ui/activation.hpp>
#include <rummage/ui/clipboard.hpp>
#include <rummage/ui/egl_context.hpp>
#include <rummage/ui/text_field.hpp>
#include <rummage/ui/texture.hpp>
#include <rummage/ui/window.hpp>
#include <set>
#include <sstream>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "controls.hpp"
#include "editor/editor.hpp"
#include "editor/formatted_editor.hpp"
#include "icons.hpp"
#include "noctalia.hpp"
#include "notebook_tree.hpp"
#include "settings_view.hpp"
#include "task_card.hpp"
#include "task_form.hpp"
#include "task_view.hpp"
#include "theme_view.hpp"

namespace notaker {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using rummage::core::EventLoop;

namespace {
bool inside(ui::Rect r, float x, float y) {
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

void trace_event(nlohmann::json event) {
    const char* path = std::getenv("NOTAKER_TRACE_PRESENTATION");
    if (!path || !*path)
        return;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    event["monotonic_ns"] = static_cast<std::uint64_t>(now.tv_sec) * 1000000000ULL + now.tv_nsec;
    std::ofstream out(path, std::ios::app);
    out << event.dump() << '\n';
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("Cannot read " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

std::string lower(std::string s) {
    for (auto& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string short_date(const std::string& s) {
    std::tm parsed{};
    std::istringstream in(s.substr(0, 19));
    in >> std::get_time(&parsed, "%Y-%m-%dT%H:%M:%S");
    if (in.fail())
        return s;
    auto utc = timegm(&parsed);
    std::tm local{};
    localtime_r(&utc, &local);
    char text[40]{};
    std::strftime(text, sizeof(text), "%Y-%m-%d  %H:%M", &local);
    return text;
}

std::string decode_uri(std::string s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto digit = [](char c) {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                return -1;
            };
            int a = digit(s[i + 1]), b = digit(s[i + 2]);
            if (a >= 0 && b >= 0) {
                out.push_back(static_cast<char>(a * 16 + b));
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

bool markdown_path(const fs::path& path) {
    const auto extension = lower(path.extension().string());
    return path.empty() || extension == ".md" || extension == ".markdown";
}

struct Worker {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::function<void()>> tasks;
    bool done{};
    std::thread thread{[this] {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [this] { return done || !tasks.empty(); });
                if (done && tasks.empty())
                    return;
                task = std::move(tasks.front());
                tasks.pop_front();
            }
            try {
                task();
            } catch (const std::exception& e) {
                std::cerr << "Worker: " << e.what() << '\n';
            }
        }
    }};

    ~Worker() {
        {
            std::lock_guard lock(mutex);
            done = true;
        }
        cv.notify_one();
        thread.join();
    }

    void post(std::function<void()> f) {
        {
            std::lock_guard lock(mutex);
            tasks.push_back(std::move(f));
        }
        cv.notify_one();
    }
};

struct Session {
    Note note;
    std::shared_ptr<Document> document;
    std::uint64_t saved{};
    bool saving{}, save_again{}, conflict{}, operation{}, deleted{}, dirty_since{},
        external_missing{};
    std::uint64_t recovery_version{~std::uint64_t{0}};
    std::string pending_reason;
    std::optional<std::string> pending_title;
    EventLoop::SourceId autosave_timer{}, checkpoint_timer{}, format_timer{};
    std::stop_source format_cancel;
    std::uint64_t format_generation{};
    bool suppress_format{}, format_deferred{};
    Clock::time_point edited = Clock::now(), first_dirty = Clock::now();
    std::string status = "Saved";
    std::vector<Diagnostic> diagnostics;
    std::string recreate_source;
    bool recreate_empty{};
    bool importing{};
    std::stop_source import_cancel;

    bool dirty() const { return document->version() != saved || pending_title.has_value(); }

    mutable std::uint64_t title_version{~std::uint64_t{0}};
    mutable std::string derived_title;

    const std::string& title() const {
        if (pending_title)
            return *pending_title;
        if (!note.automatic_title)
            return note.title;
        if (title_version != document->version()) {
            derived_title = first_line_title(document->text());
            title_version = document->version();
        }
        return derived_title;
    }
};

struct PreviewPiece {
    std::string text, target;
    unsigned flags{};
    float x{}, y{}, width{}, height{}, size{};
    ui::Typeface face{ui::Typeface::proportional};
    bool is_image{}, rule{}, code{}, heading{};
    std::optional<bool> task_checked{};
    std::optional<std::size_t> task_marker{};
    std::string task_id{};
};

struct LanguageServerState {
    std::string key;
    std::shared_ptr<LanguageServerSession> session;
};

struct TaskForm {
    Task task;
    std::shared_ptr<Session> session;
    std::optional<TaskBlock> original;
    std::uint64_t version{};
    std::size_t begin{}, end{};
    std::string error;
    TaskFormFields fields{};
};

struct TaskRecord {
    TaskBlock block;
    Note note;
    std::shared_ptr<Session> session;
};

struct TaskUndoChange {
    std::shared_ptr<Session> session;
    std::size_t begin{};
    std::string before, after;
    std::size_t before_size{}, after_size{}, before_hash{}, after_hash{};
};

struct TablePicker {
    ui::TextField columns{"2"}, rows{"3"};
    int focus{};
    std::shared_ptr<Session> session;
    std::uint64_t version{}, generation{};
    std::string error;
    std::size_t first_button{};
    bool source_mode{};
};

struct View {
    enum class PageMode { live, read, source };
    PageMode markdown_mode{PageMode::live}, rendered_mode{PageMode::live};
    std::unique_ptr<ui::Window> window;
    bool scratch{}, preview{}, closing{}, help{}, awaiting_initial{};
    std::shared_ptr<Session> session;
    std::unique_ptr<Editor> editor;
    std::unique_ptr<FormattedEditor> formatted;
    bool editing_formatted{};
    std::optional<TablePicker> table_picker;
    std::uint64_t table_picker_generation{};
    std::string shown_tooltip;
    bool tooltips_enabled{};
    std::string notebook = "Journal", section, query, status;
    std::map<std::string, std::string> selected_sections;
    std::set<std::string> collapsed_pages;
    ui::Rect page_list_rect{};
    std::vector<std::pair<ui::Rect, std::string>> page_rows;
    std::vector<std::pair<ui::Rect, std::string>> page_context_rows;
    std::string pressed_page;
    float page_press_x{}, page_press_y{};
    bool page_dragging{};
    bool showing_tasks{}, theme_open{};
    bool settings_open{};
    SettingsViewState settings;
    std::size_t settings_first_button{};
    ThemeViewState theme_view;
    ThemeDraft theme_draft;
    std::uint64_t theme_base_generation{};
    std::size_t theme_first_button{};
    std::uint64_t theme_dialog_generation{};
    TaskViewState task_view;
    std::optional<TaskForm> task_form;
    std::uint64_t task_form_generation{};
    std::shared_ptr<Session> task_undo_session;
    std::vector<std::vector<TaskUndoChange>> task_undo, task_redo;
    std::vector<TaskUndoChange> task_batch;
    bool collecting_task_batch{};
    std::size_t task_form_first_button{};
    std::set<std::string> search_matches;
    std::map<std::string, std::string> selected_by_notebook;
    std::map<std::string, std::weak_ptr<Session>> selected_sessions;

    struct Position {
        std::size_t cursor, anchor;
        float scroll;
    };

    std::map<const Session*, Position> positions;
    float list_scroll{}, preview_scroll{}, panel_scroll{};
    ui::Rect editor_rect{};
    std::vector<std::pair<ui::Rect, std::function<void()>>> buttons;
    std::unique_ptr<ui::TextField> prompt;
    std::uint64_t prompt_generation{};
    enum class Menu {
        none,
        scratch_notebooks,
        sections,
        pages,
        table,
        styles,
        lists,
        insert,
        formatting
    };
    Menu menu{Menu::none};
    std::optional<ui::Rect> menu_anchor;
    std::shared_ptr<Session> page_menu_session;
    std::shared_ptr<Session> table_menu_session;
    std::uint64_t table_menu_version{};
    std::shared_ptr<Session> formatting_session;
    std::uint64_t formatting_version{}, toolbar_version{~std::uint64_t{0}};
    std::pair<std::size_t, std::size_t> toolbar_selection{};
    MarkupState toolbar_state;
    ui::Rect formatting_rect{};
    std::size_t menu_index{}, menu_first_button{}, menu_scroll{};
    ui::Rect menu_rect{}, tab_strip{};
    float tab_scroll{}, tab_extent{}, pointer_x{}, pointer_y{};
    bool pointer_inside{}, reveal_tab{true}, tab_dragging{};
    std::string pressed_tab;
    float tab_press_x{}, tab_grab_x{};
    std::vector<std::pair<ui::Rect, std::string>> tabs, tab_positions, tooltips;

    std::string prompt_title;
    bool prompt_confirmation{}, confirm_yes_focus{};
    std::size_t prompt_first_button{};
    std::function<void(std::string)> prompt_done;
    std::vector<std::string> panel_lines;
    std::vector<std::function<void()>> panel_actions;
    std::string panel_title;
    std::function<void()> apply_pending;
    std::string pending_preview;
    std::stop_source tool_cancel;
    std::uint64_t tool_generation{};
    bool continuous{};
    EventLoop::SourceId diagnostics_timer{};
    std::shared_ptr<LanguageServerState> server_state = std::make_shared<LanguageServerState>();

    ~View() { tool_cancel.request_stop(); }

    std::uint64_t preview_version = ~std::uint64_t{0};
    MarkdownDocument parsed;
    std::uint64_t preview_requested = ~std::uint64_t{0}, preview_layout_version = ~std::uint64_t{0};
    float preview_width{}, preview_scale{}, preview_height{};
    std::vector<PreviewPiece> preview_pieces;
    std::vector<float> preview_block_y;
    std::optional<std::string> pending_anchor;
    std::uint64_t navigation_generation{};
    EventLoop::SourceId drag_timer{};
};

// A per-library Unix socket forwards launch requests; the library lock remains authoritative.
class Instance {
public:
    int fd{-1};
    fs::path path;
    bool owner{};

    explicit Instance(const fs::path& root) {
        auto canonical = fs::weakly_canonical(fs::absolute(root)).string();
        std::uint64_t hash = 1469598103934665603ULL;
        for (unsigned char c : canonical) {
            hash ^= c;
            hash *= 1099511628211ULL;
        }
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        fs::path dir = runtime ? fs::path(runtime)
                               : fs::path("/tmp") / ("notaker-" + std::to_string(getuid()));
        fs::create_directories(dir);
        struct stat st{};
        if (stat(dir.c_str(), &st) || st.st_uid != getuid())
            throw std::runtime_error("Unsafe runtime directory");
        if (!runtime)
            chmod(dir.c_str(), 0700);
        path = dir / ("notaker-" + std::to_string(hash) + ".sock");
        if (path.string().size() >= sizeof(sockaddr_un::sun_path))
            throw std::runtime_error("Runtime socket path too long");
    }

    ~Instance() {
        if (fd >= 0)
            ::close(fd);
        if (owner)
            ::unlink(path.c_str());
    }

    sockaddr_un address() const {
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::strncpy(a.sun_path, path.c_str(), sizeof(a.sun_path) - 1);
        return a;
    }

    bool forward(const Options& o) {
        int client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (client < 0)
            return false;
        auto a = address();
        if (connect(client, reinterpret_cast<sockaddr*>(&a), sizeof(a))) {
            ::close(client);
            return false;
        }
        timeval timeout{2, 0};
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        auto msg = nlohmann::json{{"scratch", o.scratch}, {"token", o.activation}}.dump() + "\n";
        std::size_t offset = 0;
        while (offset < msg.size()) {
            auto n = send(client, msg.data() + offset, msg.size() - offset, MSG_NOSIGNAL);
            if (n <= 0) {
                ::close(client);
                throw std::runtime_error("Existing NoTaker instance did not accept launch request");
            }
            offset += static_cast<std::size_t>(n);
        }
        char reply[3]{};
        auto n = recv(client, reply, 2, MSG_WAITALL);
        ::close(client);
        if (n != 2 || std::string_view(reply, 2) != "OK")
            throw std::runtime_error(
                "Existing NoTaker instance did not acknowledge launch request");
        return true;
    }

    void listen() {
        ::unlink(path.c_str());
        fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0)
            throw std::runtime_error("Cannot create launch socket");
        auto a = address();
        if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) || ::listen(fd, 8))
            throw std::runtime_error("Cannot bind launch socket");
        chmod(path.c_str(), 0600);
        owner = true;
    }
};

struct Picture {
    unsigned w{}, h{};
    std::vector<std::uint8_t> rgba;
    std::shared_ptr<ui::Texture> texture;
    bool loaded{};
    std::uint64_t used{};
};

Picture load_png(const fs::path& path) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&image, path.c_str()))
        return {};
    if (image.width > 8192 || image.height > 8192 ||
        static_cast<std::uint64_t>(image.width) * image.height > 16 * 1024 * 1024) {
        png_image_free(&image);
        return {};
    }
    image.format = PNG_FORMAT_RGBA;
    Picture p;
    p.w = image.width;
    p.h = image.height;
    p.rgba.resize(PNG_IMAGE_SIZE(image));
    if (!png_image_finish_read(&image, nullptr, p.rgba.data(), 0, nullptr)) {
        png_image_free(&image);
        return {};
    }
    png_image_free(&image);
    return p;
}

struct JpegFailure {
    jpeg_error_mgr base;
    std::jmp_buf jump;
};

void jpeg_failure(j_common_ptr common) {
    auto* failure = reinterpret_cast<JpegFailure*>(common->err);
    std::longjmp(failure->jump, 1);
}

Picture load_jpeg(const fs::path& path) {
    struct State {
        Picture picture;
        jpeg_decompress_struct decoder{};
        JpegFailure failure{};
        FILE* file{};
        bool created{};

        ~State() {
            if (created)
                jpeg_destroy_decompress(&decoder);
            if (file)
                std::fclose(file);
        }
    };

    const auto state = std::make_unique<State>();
    state->file = std::fopen(path.c_str(), "rb");
    if (!state->file)
        return {};
    state->decoder.err = jpeg_std_error(&state->failure.base);
    state->failure.base.error_exit = jpeg_failure;
    // Objects mutated by libjpeg and output storage live on the heap, so longjmp
    // does not leave a modified automatic C++ object with indeterminate state.
    if (setjmp(state->failure.jump))
        return {};
    state->created = true;
    jpeg_create_decompress(&state->decoder);
    jpeg_stdio_src(&state->decoder, state->file);
    jpeg_read_header(&state->decoder, TRUE);
    if (state->decoder.image_width > 8192 || state->decoder.image_height > 8192 ||
        static_cast<std::uint64_t>(state->decoder.image_width) * state->decoder.image_height >
            16 * 1024 * 1024)
        return {};
    state->decoder.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&state->decoder);
    state->picture.w = state->decoder.output_width;
    state->picture.h = state->decoder.output_height;
    state->picture.rgba.resize(static_cast<std::size_t>(state->picture.w) * state->picture.h * 4);
    while (state->decoder.output_scanline < state->decoder.output_height) {
        auto* row = state->picture.rgba.data() +
                    static_cast<std::size_t>(state->decoder.output_scanline) * state->picture.w * 4;
        jpeg_read_scanlines(&state->decoder, &row, 1);
    }
    jpeg_finish_decompress(&state->decoder);
    return std::move(state->picture);
}

Picture load_picture(const fs::path& path) {
    std::error_code error;
    const auto size = fs::file_size(path, error);
    if (error || size > 64 * 1024 * 1024)
        return {};
    std::ifstream input(path, std::ios::binary);
    unsigned char magic[8]{};
    input.read(reinterpret_cast<char*>(magic), 8);
    if (magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G')
        return load_png(path);
    if (magic[0] == 0xff && magic[1] == 0xd8)
        return load_jpeg(path);
    return {};
}

}  // namespace

class Application {
    using SearchIndex = std::vector<std::pair<std::string, std::string>>;
    Options options_;
    Instance& instance_;
    Library library_;
    EventLoop loop_;
    ui::Display display_;
    ui::EglContext egl_{display_};
    ui::FontSystem fonts_;
    rummage::platform::Accessibility accessibility_{loop_};
    ui::Seat seat_{display_};
    ui::Clipboard clipboard_{display_, loop_};
    ui::Activation activation_{display_, loop_};
    std::vector<std::unique_ptr<View>> views_;
    std::map<std::string, std::shared_ptr<Session>> sessions_;
    std::vector<Note> notes_;
    bool task_index_dirty_{true};
    std::vector<TaskRecord> task_records_;
    std::vector<TaskViewEntry> task_entries_;
    std::vector<std::string> task_errors_;
    std::set<std::string> task_invalid_ids_;
    std::shared_ptr<const SearchIndex> search_index_ = std::make_shared<SearchIndex>();
    std::vector<std::string> notebooks_;
    std::vector<std::string> notebook_order_;
    std::map<std::string, std::vector<std::string>> sections_;
    unsigned pending_order_writes_{};
    std::map<std::string, Picture> images_;
    ThemeSettings themes_;
    NoctaliaPaths noctalia_paths_{noctalia_paths()};
    bool noctalia_loading_{};
    std::string noctalia_connection_status_;
    float background_opacity_{1.F};
    std::uint64_t theme_generation_{};
    unsigned pending_theme_writes_{};
    bool theme_write_failed_{};
    std::uint64_t image_use_{};
    Palette palette_;
    IconStyle icon_style_{IconStyle::outline};
    Preferences preferences_;
    bool settings_saving_{};
    std::optional<LibraryChange> next_library_;
    bool light_{}, format_as_you_type_{}, formatter_offer_dismissed_{};
    bool refreshing_{};
    int main_width_{1180}, main_height_{780}, scratch_width_{480}, scratch_height_{400};
    // Workers are destroyed before UI/platform/library state, so callbacks cannot race destruction.
    int theme_watch_{-1};
    int library_watch_{-1};
    std::map<int, fs::path> library_watch_paths_;
    EventLoop::SourceId library_watch_timer_{};
    bool refresh_again_{}, library_loaded_{};
    std::uint64_t discovery_generation_{};
    std::stop_source discovery_stop_;
    Worker discovery_worker_;
    Worker worker_;
    Worker tool_worker_;

public:
    Application(Options options, Instance& instance)
        : options_(std::move(options)), instance_(instance), library_(options_.library) {
        display_.attach(loop_);
        seat_.attach(loop_);
        instance_.listen();
        accessibility_.set_ready_handler([this] { redraw(); });
        notebooks_ = {"Journal"};
        try {
            notebook_order_ = library_.notebook_order();
        } catch (const std::exception& e) {
            options_.startup_message = std::string("Notebook order: ") + e.what();
        }
        try {
            auto config =
                nlohmann::json::parse(read_file(library_.root() / ".notaker" / "ui.json"));
            light_ = config.value("light", false);
            format_as_you_type_ = config.value("format_as_you_type", false);
            formatter_offer_dismissed_ = config.value("formatter_offer_dismissed", false);
            if (config.contains("icon_style") && config["icon_style"].is_string())
                icon_style_ = parse_icon_style(config["icon_style"].get<std::string>());
            main_width_ = std::clamp(config.value("main_width", 1180), 760, 4096);
            main_height_ = std::clamp(config.value("main_height", 780), 460, 2160);
            scratch_width_ = std::clamp(config.value("scratch_width", 480), 320, 1600);
            scratch_height_ = std::clamp(config.value("scratch_height", 400), 200, 1600);
        } catch (...) {
        }
        preferences_.icons = icon_style_;
        preferences_.format_as_you_type = format_as_you_type_;
        try {
            const auto path = library_.root() / ".notaker" / "preferences.json";
            if (fs::exists(path))
                preferences_ =
                    parse_preferences(nlohmann::json::parse(read_file(path)), preferences_);
            icon_style_ = preferences_.icons;
            format_as_you_type_ = preferences_.format_as_you_type;
        } catch (const std::exception& e) {
            options_.startup_message = std::string("Preferences: ") + e.what();
        }
        themes_ = parse_theme_settings(nlohmann::json::object(), light_);
        try {
            themes_ = parse_theme_settings(
                nlohmann::json::parse(read_file(library_.root() / ".notaker" / "theme.json")),
                light_);
        } catch (...) {
        }
        const auto desktop_palette = load_noctalia_palette(noctalia_paths_);
        themes_.noctalia = desktop_palette.colors;
        themes_.noctalia_status = desktop_palette.status;
        apply_palette();
        loop_.add_timer(2s, 2s, [this] { refresh_noctalia(); });
        theme_watch_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (theme_watch_ >= 0) {
            inotify_add_watch(theme_watch_, (library_.root() / ".notaker").c_str(),
                              IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
            loop_.add_fd(theme_watch_, POLLIN, [this](short) {
                alignas(inotify_event) char events[4096];
                auto count = read(theme_watch_, events, sizeof(events));
                for (std::size_t at = 0; count > 0 && at < static_cast<std::size_t>(count);) {
                    auto* event = reinterpret_cast<inotify_event*>(events + at);
                    if (event->len && std::string_view(event->name) == "theme.json" &&
                        !pending_theme_writes_) {
                        const auto generation = theme_generation_;
                        worker_.post([this, generation] {
                            try {
                                nlohmann::json theme = nlohmann::json::object();
                                auto path = library_.root() / ".notaker" / "theme.json";
                                if (fs::exists(path))
                                    theme = nlohmann::json::parse(read_file(path));
                                loop_.post([this, theme, generation] {
                                    if (generation != theme_generation_ || pending_theme_writes_)
                                        return;
                                    try {
                                        auto next = parse_theme_settings(
                                            theme, theme_appearance(themes_).light);
                                        if (serialize_theme_settings(next) ==
                                            serialize_theme_settings(themes_))
                                            return;
                                        next.noctalia = themes_.noctalia;
                                        next.noctalia_status = themes_.noctalia_status;
                                        themes_ = std::move(next);
                                        theme_write_failed_ = false;
                                        ++theme_generation_;
                                        apply_palette();
                                        redraw();
                                    } catch (...) {
                                        for (auto& v : views_)
                                            v->status =
                                                "Invalid theme.json; keeping previous theme";
                                        redraw();
                                    }
                                });
                            } catch (const std::exception& e) {
                                auto message = std::string(e.what());
                                loop_.post([this, message] {
                                    for (auto& v : views_)
                                        v->status = "Theme: " + message;
                                    redraw();
                                });
                            }
                        });
                    }
                    at += sizeof(inotify_event) + event->len;
                }
            });
        }
        seat_.set_key_filter([this](const ui::KeyEvent& e, std::function<void()> next) {
            if (e.pressed && !e.modifiers.ctrl && !e.modifiers.alt &&
                (!e.text.empty() || e.input_edit))
                if (auto* v = view_for(seat_.keyboard_surface()))
                    v->window->trace_input();
            accessibility_.dispatch_key(e, std::move(next));
        });
        seat_.set_key_handler([this](const ui::KeyEvent& e) {
            if (auto* v = view_for(seat_.keyboard_surface()))
                key(*v, e);
        });
        seat_.set_pointer_handler([this](const ui::PointerEvent& e) {
            if (auto* v = view_for(seat_.pointer_surface()))
                accessibility_.dispatch_action([this, v, e] {
                    if (live(v))
                        pointer(*v, e);
                });
        });
        seat_.set_text_input_provider([this] {
            if (auto* v = view_for(seat_.keyboard_surface())) {
                if (v->table_picker) {
                    const auto& picker = *v->table_picker;
                    return picker.focus == 0 ? picker.columns.input_state()
                         : picker.focus == 1 ? picker.rows.input_state() : ui::TextInputState{};
                }
                if (v->menu != View::Menu::none)
                    return ui::TextInputState{};
                if (v->prompt)
                    return v->prompt_confirmation ? ui::TextInputState{} : v->prompt->input_state();
                if (v->task_form && v->task_form->fields.description_focused)
                    return v->task_form->fields.description_editor->input_state();
                if (v->theme_open || v->settings_open)
                    return ui::TextInputState{};
                if (v->preview && v->editing_formatted && v->formatted && !v->showing_tasks &&
                    !v->task_form)
                    return v->formatted->editor.input_state();
                if (v->preview)
                    return ui::TextInputState{};
                if (v->editor && !v->showing_tasks && !v->task_form)
                    return v->editor->input_state();
            }
            return ui::TextInputState{};
        });
        seat_.set_focus_handler([this](wl_surface* surface) {
            for (auto& v : views_) {
                if (v->editor)
                    v->editor->focused = v->window->surface() == surface &&
                                         v->menu == View::Menu::none && !v->showing_tasks &&
                                         !v->task_form && !v->theme_open && !v->settings_open && !v->table_picker;
                v->window->request_redraw();
            }
        });
        clipboard_.set_drop_handler([this](const ui::DropEvent& e) {
            auto* v = view_for(clipboard_.drop_surface());
            if (!v)
                return;
            if (v->showing_tasks || v->task_form || v->theme_open || v->settings_open || v->table_picker) {
                if (e.kind == ui::DropEvent::Kind::enter)
                    clipboard_.accept_drop(std::nullopt, 0, 0);
                return;
            }
            if (e.kind == ui::DropEvent::Kind::enter) {
                auto types = clipboard_.drop_types();
                auto type = preferred(types);
                clipboard_.accept_drop(type.empty() ? std::nullopt : std::optional(type),
                                       ui::kDndCopy, ui::kDndCopy);
            }
            if (e.kind == ui::DropEvent::Kind::drop)
                paste(*v, false, true);
        });
        loop_.add_fd(instance_.fd, POLLIN, [this](short) { accept_launch(); });
        open(options_.scratch, options_.activation);
        if (!options_.startup_message.empty() && !views_.empty()) {
            open_settings(*views_.front());
            views_.front()->settings.error = options_.startup_message;
        }
        watch_library();
        refresh();
        if (options_.smoke_seconds > 0)
            loop_.add_timer(std::chrono::seconds(options_.smoke_seconds), 0ms, [this] {
                for (auto& v : views_)
                    v->closing = true;
                flush_close();
            });
    }

    ~Application() {
        discovery_stop_.request_stop();
        for (const auto& [key, session] : sessions_) {
            session->import_cancel.request_stop();
            cancel_format(session);
        }
        for (auto& v : views_)
            v->tool_cancel.request_stop();
        if (theme_watch_ >= 0)
            ::close(theme_watch_);
        if (library_watch_ >= 0)
            ::close(library_watch_);
    }

    int run() { return loop_.run(); }

    std::optional<LibraryChange> requested_library() const { return next_library_; }

private:
    void refresh_formatter_settings(SettingsViewState& state) {
        const auto options = parse_tool_options(state.tools_config.dump(), state.current_library);
        std::map<std::string, std::vector<std::string>> commands;
        for (const auto& [language, executable] : options.adapters)
            commands[language] = {executable};
        for (const auto& [language, command] : options.formatters)
            commands[language] = command;
        state.formatters.clear();
        for (const auto& [language, command] : commands) {
            const auto executable =
                find_tool_executable(command.front(), options.working_directory);
            const bool custom = options.formatters.contains(language);
            state.formatters.push_back({language, display_formatter_command(command),
                                        executable.empty() ? "Not found: " + command.front()
                                                           : "Available: " + executable.string(),
                                        custom, !executable.empty()});
        }
    }

    void scan_formatter_settings(SettingsViewState& state) {
        try {
            auto updated = state.tools_config;
            const auto options = parse_tool_options(updated.dump(), state.current_library);
            const auto found = scan_formatters(options);
            for (const auto& [language, executable] : found)
                updated["adapters"][language] = executable;
            parse_tool_options(updated.dump(2) + "\n", state.current_library);
            state.tools_config = std::move(updated);
            state.tools_changed = state.tools_changed || !found.empty();
            state.scan_status =
                found.empty() ? "No additional formatters found on PATH."
                              : "Added " + std::to_string(found.size()) +
                                    (found.size() == 1 ? " language. Save settings to keep it."
                                                       : " languages. Save settings to keep them.");
            refresh_formatter_settings(state);
            formatter_offer_dismissed_ = true;
            config();
        } catch (const std::exception& e) {
            state.error = e.what();
        }
    }

    void load_formatter_settings(SettingsViewState& state) {
        try {
            state.tools_original =
                read_tool_configuration(state.current_library / ".notaker/tools.json");
            // Validate before enabling edits; preserve servers and unknown settings.
            parse_tool_options(state.tools_original, state.current_library);
            state.tools_config = nlohmann::json::parse(state.tools_original);
            state.tools_error.clear();
            refresh_formatter_settings(state);
        } catch (const std::exception& e) {
            state.tools_error = e.what();
        }
    }

    void edit_formatter(View& v, std::string label) {
        const auto language = canonical_language(label);
        auto* ptr = &v;
        try {
            // Use the same language validation as the on-disk configuration.
            auto probe = nlohmann::json::object();
            probe["formatters"][language] = std::vector<std::string>{"formatter"};
            parse_tool_options(probe.dump(), v.settings.current_library);
            const auto options =
                parse_tool_options(v.settings.tools_config.dump(), v.settings.current_library);
            auto commands = formatter_presets(options);
            for (const auto& [name, executable] : options.adapters)
                commands.at(name).front() = executable;
            for (const auto& [name, command] : options.formatters)
                commands[name] = command;
            const auto current = commands.find(language);
            const auto initial =
                current == commands.end() ? "" : display_formatter_command(current->second);
            const bool was_adapter =
                options.adapters.contains(language) && !options.formatters.contains(language);
            prompt(v, language + " command · empty removes formatter", initial,
                   [this, ptr, language, initial, was_adapter](std::string value) {
                       if (!live(ptr) || !ptr->settings_open)
                           return;
                       try {
                           if (was_adapter && value == initial)
                               return;
                           const auto command = parse_formatter_command(value);
                           auto updated = ptr->settings.tools_config;
                           for (const auto* key : {"formatters", "adapters"}) {
                               if (!updated.contains(key))
                                   continue;
                               auto& entries = updated[key];
                               for (auto it = entries.begin(); it != entries.end();)
                                   if (canonical_language(it.key()) == language)
                                       it = entries.erase(it);
                                   else
                                       ++it;
                           }
                           if (!command.empty())
                               updated["formatters"][language] = command;
                           parse_tool_options(updated.dump(2) + "\n",
                                              ptr->settings.current_library);
                           ptr->settings.tools_config = std::move(updated);
                           ptr->settings.tools_changed = true;
                           refresh_formatter_settings(ptr->settings);
                       } catch (const std::exception& e) {
                           ptr->settings.error = e.what();
                       }
                       redraw();
                   });
        } catch (const std::exception& e) {
            v.settings.error = e.what();
        }
    }

    void open_settings(View& v, SettingsTab tab = SettingsTab::library) {
        if (settings_saving_)
            return;
        for (auto& view : views_) {
            view->settings_open = false;
            view->theme_open = false;
        }
        apply_palette();
        close_menu(v);
        v.help = false;
        v.settings_open = true;
        SettingsViewState fresh_settings;
        v.settings = std::move(fresh_settings);
        v.settings.tab = tab;
        v.settings.draft = preferences_;
        v.settings.draft.icons = icon_style_;
        v.settings.draft.format_as_you_type = format_as_you_type_;
        v.settings.limits = library_.history_limits();
        v.settings.current_library = library_.root();
        load_formatter_settings(v.settings);
        if (v.editor)
            v.editor->key({.text = {}, .input_edit = ui::TextInputEdit{}});
        seat_.update_text_input();
        redraw();
    }

    void settings_action(View& v, SettingsAction action) {
        if (!v.settings_open || settings_saving_)
            return;
        auto* ptr = &v;
        auto& state = v.settings;
        state.error.clear();
        if (action.kind == SettingsActionKind::Close) {
            v.settings_open = false;
            state.recording.clear();
            seat_.update_text_input();
        } else if (action.kind == SettingsActionKind::ClearLibrary)
            state.change.reset();
        else if (action.kind == SettingsActionKind::CaptureShortcut)
            state.recording = action.value;
        else if (action.kind == SettingsActionKind::Theme)
            open_theme(v);
        else if (action.kind == SettingsActionKind::RefreshFormatters) {
            if (!state.tools_error.empty())
                load_formatter_settings(state);
            else
                refresh_formatter_settings(state);
        } else if (action.kind == SettingsActionKind::ScanFormatters) {
            if (state.tools_error.empty())
                scan_formatter_settings(state);
        } else if (action.kind == SettingsActionKind::EditFormatter) {
            if (state.tools_error.empty())
                edit_formatter(v, action.value);
        } else if (action.kind == SettingsActionKind::AddFormatter) {
            if (state.tools_error.empty())
                prompt(v, "Language name or fence label · e.g. go, ruby, sql", "",
                       [this, ptr](std::string value) {
                           if (live(ptr) && ptr->settings_open)
                               edit_formatter(*ptr, std::move(value));
                       });
        } else if (action.kind == SettingsActionKind::Save) {
            const auto draft = state.draft;
            const auto limits = state.limits;
            const auto change = state.change;
            const auto tools_changed = state.tools_changed;
            const auto tools_config = state.tools_config;
            const auto tools_original = state.tools_original;
            settings_saving_ = state.saving = true;
            worker_.post([this, ptr, draft, limits, change, tools_changed, tools_config,
                          tools_original] {
                try {
                    if (change) {
                        if (change->move) {
                            const auto relative = change->path.lexically_relative(library_.root());
                            if (change->path == library_.root() ||
                                (!relative.empty() && *relative.begin() != ".."))
                                throw std::runtime_error(
                                    "Choose a destination outside the current library");
                            if (fs::exists(change->path) && !fs::is_empty(change->path))
                                throw std::runtime_error(
                                    "Move requires a new or empty destination folder");
                        }
                    }
                    if (tools_changed) {
                        parse_tool_options(tools_config.dump(2) + "\n", library_.root());
                        if (read_tool_configuration(library_.root() / ".notaker/tools.json") !=
                            tools_original)
                            throw std::runtime_error(
                                "tools.json changed outside Settings. Reopen Settings and try "
                                "again.");
                    }
                    const auto previous = library_.history_limits();
                    library_.set_history_limits(limits);
                    bool wrote_tools = false;
                    try {
                        if (tools_changed) {
                            write_preferences(library_.root() / ".notaker/tools.json",
                                              tools_config);
                            wrote_tools = true;
                        }
                        write_preferences(library_.root() / ".notaker" / "preferences.json",
                                          serialize_preferences(draft));
                    } catch (...) {
                        library_.set_history_limits(previous);
                        if (wrote_tools)
                            write_preferences(library_.root() / ".notaker/tools.json",
                                              nlohmann::json::parse(tools_original));
                        throw;
                    }
                    loop_.post([this, ptr, draft, change] {
                        settings_saving_ = false;
                        preferences_ = draft;
                        icon_style_ = draft.icons;
                        format_as_you_type_ = draft.format_as_you_type;
                        for (const auto& [key, session] : sessions_)
                            cancel_format(session);
                        apply_palette();
                        config();
                        if (live(ptr)) {
                            ptr->settings.saving = false;
                            ptr->settings_open = false;
                            ptr->status = "Settings saved";
                        }
                        if (change) {
                            next_library_ = change;
                            for (auto& view : views_)
                                view->closing = true;
                        }
                        flush_close();
                        seat_.update_text_input();
                        redraw();
                    });
                } catch (const std::exception& e) {
                    const auto message = std::string(e.what());
                    loop_.post([this, ptr, message] {
                        settings_saving_ = false;
                        if (live(ptr)) {
                            ptr->settings.saving = false;
                            ptr->settings.error = message;
                        }
                        for (auto& view : views_)
                            view->closing = false;
                        redraw();
                    });
                }
            });
        } else {
            const bool folder = action.kind == SettingsActionKind::OpenLibrary ||
                                action.kind == SettingsActionKind::MoveLibrary;
            const bool count = action.kind == SettingsActionKind::RevisionLimit;
            prompt(v,
                   folder
                       ? (action.kind == SettingsActionKind::MoveLibrary ? "Move library to folder"
                                                                         : "Open notes folder")
                       : (count ? "Maximum revisions per note · 0 = unlimited"
                                : "Maximum age in days · 0 = unlimited"),
                   folder ? library_.root().string()
                          : std::to_string(count ? state.limits.max_revisions
                                                 : state.limits.max_age_days),
                   [this, ptr, action, folder, count](std::string value) {
                       if (!live(ptr) || !ptr->settings_open)
                           return;
                       try {
                           if (folder) {
                               const auto path = normalized_library_path(value);
                               if (path == library_.root())
                                   ptr->settings.change.reset();
                               else
                                   ptr->settings.change = LibraryChange{
                                       path, action.kind == SettingsActionKind::MoveLibrary};
                           } else {
                               if (value.empty() ||
                                   value.find_first_not_of("0123456789") != std::string::npos ||
                                   value.size() > 6)
                                   throw std::invalid_argument(
                                       "Enter a whole number from 0 to 100000");
                               const auto number = std::stoul(value);
                               if (number > 100000)
                                   throw std::invalid_argument(
                                       "Enter a whole number from 0 to 100000");
                               (count ? ptr->settings.limits.max_revisions
                                      : ptr->settings.limits.max_age_days) = number;
                           }
                       } catch (const std::exception& e) {
                           ptr->settings.error = e.what();
                       }
                       redraw();
                   });
        }
        redraw();
    }

    void open_theme(View& v) {
        close_menu(v);
        for (auto& view : views_) {
            view->theme_open = false;
            view->theme_view.dragging = false;
        }
        apply_palette();
        v.theme_open = true;
        ++v.theme_dialog_generation;
        v.theme_view = {};
        v.theme_draft = ThemeDraft(themes_);
        v.theme_base_generation = theme_generation_;
        seat_.update_text_input();
        redraw();
    }

    std::string action_label(const std::string& id, const std::string& label) const {
        const auto& binding = preferences_.shortcuts.at(id);
        return binding.empty() ? label : label + " · " + shortcut_label(binding);
    }

    void refresh_noctalia() {
        const bool previewing =
            std::any_of(views_.begin(), views_.end(), [](const auto& v) { return v->theme_open; });
        if (noctalia_loading_ || (themes_.active != "Noctalia" && !previewing))
            return;
        noctalia_loading_ = true;
        worker_.post([this] {
            auto result = load_noctalia_palette(noctalia_paths_);
            loop_.post([this, result = std::move(result)] {
                noctalia_loading_ = false;
                const bool changed =
                    result.status != themes_.noctalia_status ||
                    (result.colors &&
                     (!themes_.noctalia || result.colors->colors != themes_.noctalia->colors ||
                      result.colors->light != themes_.noctalia->light));
                if (!changed)
                    return;
                if (result.colors)
                    themes_.noctalia = result.colors;
                themes_.noctalia_status = result.status;
                bool previewing = false;
                for (auto& v : views_) {
                    if (!v->theme_open)
                        continue;
                    auto& draft = v->theme_draft;
                    draft.settings.noctalia = themes_.noctalia;
                    draft.settings.noctalia_status = result.status;
                    if (draft.settings.active == "Noctalia" && !draft.modified)
                        draft.select("Noctalia");
                    // A live update never discards an unsaved custom preview.
                    apply_palette(draft.appearance());
                    previewing = true;
                }
                if (!previewing)
                    apply_palette();
                redraw();
            });
        });
    }

    void enable_noctalia() {
        noctalia_connection_status_.clear();
        worker_.post([this] {
            std::string error;
            try {
                connect_noctalia(noctalia_paths_);
                ProcessRequest request;
                request.argv = {"noctalia", "msg", "config-reload"};
                request.timeout = 1500ms;
                request.output_limit = 4096;
                if (run_process(request).ok()) {
                    request.argv = {"noctalia", "msg", "templates-apply"};
                    if (!run_process(request).ok())
                        error = "Noctalia connected; waiting for its next palette update";
                } else if (!load_noctalia_palette(noctalia_paths_).colors)
                    error = "Noctalia connected; start Noctalia to receive its palette";
            } catch (const std::exception& e) {
                error = std::string("Noctalia: ") + e.what();
            }
            loop_.post([this, error] {
                noctalia_connection_status_ = error;
                if (!error.empty() && themes_.active == "Noctalia")
                    for (auto& view : views_)
                        view->status = error;
                refresh_noctalia();
                redraw();
            });
        });
    }

    void apply_palette(std::optional<ThemeAppearance> preview = std::nullopt) {
        const auto appearance = preview.value_or(theme_appearance(themes_));
        palette_ = appearance.palette;
        palette_.icon_style = icon_style_;
        light_ = appearance.light;
        background_opacity_ = appearance.opacity;
        trace_event({{"event", "palette_applied"},
                     {"name", appearance.name},
                     {"background", theme_color_hex(palette_.background)},
                     {"accent", theme_color_hex(palette_.accent)},
                     {"light", light_}});
        for (auto& view : views_) {
            view->window->set_background(palette_.background);
            view->window->set_background_opacity(background_opacity_);
        }
    }

    void publish_theme(ThemeSettings next, std::function<void(bool)> done = {}) {
        const auto value = serialize_theme_settings(next).dump(2) + "\n";
        if (next.active == "Noctalia")
            enable_noctalia();
        if (!theme_write_failed_ && !pending_theme_writes_ &&
            value == serialize_theme_settings(themes_).dump(2) + "\n") {
            if (done)
                done(true);
            return;
        }
        themes_ = std::move(next);
        const auto generation = ++theme_generation_;
        apply_palette();
        config();
        redraw();
        ++pending_theme_writes_;
        const auto path = library_.root() / ".notaker" / "theme.json";
        worker_.post([this, path, value, generation, done = std::move(done)] {
            auto temp = path.parent_path() / (".theme-" + Library::new_id() + ".tmp");
            std::string error;
            try {
                {
                    std::ofstream file(temp, std::ios::binary);
                    file << value;
                    file.close();
                    if (!file)
                        throw std::runtime_error("Cannot write theme settings");
                }
                fs::rename(temp, path);
            } catch (const std::exception& e) {
                error = e.what();
                std::error_code ignored;
                fs::remove(temp, ignored);
            }
            loop_.post([this, generation, error, done] {
                --pending_theme_writes_;
                if (generation == theme_generation_)
                    theme_write_failed_ = !error.empty();
                if (!error.empty() && generation == theme_generation_) {
                    for (auto& view : views_) {
                        view->status = "Theme not saved: " + error;
                        if (view->theme_open)
                            view->theme_view.error = view->status;
                    }
                    redraw();
                }
                if (done)
                    done(error.empty());
            });
        });
    }

    void save_theme_dialog(View& v, ThemeSettings next) {
        auto* ptr = &v;
        const auto dialog = v.theme_dialog_generation;
        v.theme_view.saving = true;
        publish_theme(std::move(next), [this, ptr, dialog](bool success) {
            if (!live(ptr) || ptr->theme_dialog_generation != dialog)
                return;
            ptr->theme_view.saving = false;
            if (success) {
                ptr->theme_open = false;
                ptr->theme_view.dragging = false;
                ptr->status = themes_.active == "Noctalia" && !noctalia_connection_status_.empty()
                                  ? noctalia_connection_status_
                                  : "Colours saved";
                apply_palette();
            }
            seat_.update_text_input();
            redraw();
        });
    }

    void theme_action(View& v, ThemeViewAction action) {
        if (v.theme_view.saving)
            return;
        auto* ptr = &v;
        const auto generation = theme_generation_;
        try {
            if (action.kind == ThemeViewActionKind::Close) {
                v.theme_open = false;
                v.theme_view.dragging = false;
                apply_palette();
                seat_.update_text_input();
                redraw();
                return;
            }
            if (v.theme_base_generation != theme_generation_)
                throw std::runtime_error("Theme changed elsewhere; cancel and reopen settings.");
            const bool needs_name =
                action.kind == ThemeViewActionKind::SaveAs ||
                (action.kind == ThemeViewActionKind::Save && v.theme_draft.modified &&
                 !v.theme_draft.settings.sets.contains(v.theme_draft.settings.active));
            if (needs_name || action.kind == ThemeViewActionKind::EditColor ||
                action.kind == ThemeViewActionKind::EditOpacity) {
                std::string title, initial;
                if (needs_name)
                    title = "Save colour set as";
                else if (action.kind == ThemeViewActionKind::EditOpacity) {
                    title = "Background opacity · 0–100%";
                    initial =
                        std::to_string(static_cast<int>(std::lround(background_opacity_ * 100)));
                } else {
                    for (const auto& role : theme_roles())
                        if (action.value == role.key) {
                            title = std::string(role.label) + " · #RRGGBB";
                            initial = theme_color_hex(palette_.*(role.color));
                            break;
                        }
                }
                const auto dialog_generation = v.theme_dialog_generation;
                prompt(
                    v, title, initial,
                    [this, ptr, generation, dialog_generation, action,
                     needs_name](std::string value) {
                        if (!live(ptr) || !ptr->theme_open ||
                            ptr->theme_dialog_generation != dialog_generation)
                            return;
                        if (generation != theme_generation_) {
                            ptr->status = "Theme changed; reopen this colour setting.";
                            ptr->theme_view.error = ptr->status;
                            return;
                        }
                        try {
                            auto next = ptr->theme_draft;
                            if (needs_name) {
                                if (value.empty())
                                    throw std::invalid_argument("Enter a name for the colour set");
                                save_theme_dialog(*ptr, next.save(value));
                                ptr->theme_base_generation = theme_generation_;
                            } else if (action.kind == ThemeViewActionKind::EditColor)
                                next.color(action.value, value);
                            else {
                                std::size_t used{};
                                float amount{};
                                try {
                                    amount = std::stof(value, &used);
                                } catch (...) {
                                    throw std::invalid_argument(
                                        "Opacity must be a percentage from 0 to 100");
                                }
                                if (!std::isfinite(amount) || amount < 0 || amount > 100 ||
                                    value.substr(used).find_first_not_of(" %\t") !=
                                        std::string::npos)
                                    throw std::invalid_argument(
                                        "Opacity must be a percentage from 0 to 100");
                                next.opacity(amount / 100);
                            }
                            ptr->theme_draft = std::move(next);
                            apply_palette(ptr->theme_draft.appearance());
                            ptr->status.clear();
                            ptr->theme_view.error.clear();
                        } catch (const std::exception& e) {
                            ptr->status = std::string("Theme: ") + e.what();
                            ptr->theme_view.error = ptr->status;
                        }
                        redraw();
                    });
                return;
            }
            auto next = v.theme_draft;
            if (action.kind == ThemeViewActionKind::Select)
                next.select(action.value);
            else if (action.kind == ThemeViewActionKind::SetOpacity)
                next.opacity(action.opacity);
            else if (action.kind == ThemeViewActionKind::Reset)
                next.reset();
            else if (action.kind == ThemeViewActionKind::Save) {
                save_theme_dialog(v, next.save());
                v.theme_base_generation = theme_generation_;
            } else if (action.kind == ThemeViewActionKind::Delete) {
                publish_theme(next.erase());
                v.theme_base_generation = theme_generation_;
                v.theme_view.picking = false;
                v.theme_view.scroll = 0;
            }
            v.theme_draft = std::move(next);
            apply_palette(v.theme_draft.appearance());
            v.status.clear();
            v.theme_view.error.clear();
        } catch (const std::exception& e) {
            v.status = std::string("Theme: ") + e.what();
            v.theme_view.error = v.status;
        }
        redraw();
    }

    View* view_for(wl_surface* surface) {
        for (auto& v : views_)
            if (v->window->surface() == surface)
                return v.get();
        return nullptr;
    }

    bool live(View* ptr) const {
        return std::any_of(views_.begin(), views_.end(), [ptr](auto& v) { return v.get() == ptr; });
    }

    void redraw() {
        for (auto& v : views_)
            v->window->request_redraw();
    }

    void watch_library() {
        library_watch_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (library_watch_ < 0) {
            for (auto& view : views_)
                view->status = "File watching unavailable; Ctrl+R reloads from disk";
            return;
        }
        sync_library_watches({library_.root(), library_.root() / "Journal",
                              library_.root() / "Notebooks", library_.root() / ".notaker",
                              library_.root() / ".notaker" / "metadata"});
        loop_.add_fd(library_watch_, POLLIN, [this](short) {
            alignas(inotify_event) char events[16384];
            bool changed = false;
            for (;;) {
                const auto count = ::read(library_watch_, events, sizeof(events));
                if (count <= 0)
                    break;
                for (std::size_t offset = 0; offset < static_cast<std::size_t>(count);) {
                    const auto* event = reinterpret_cast<const inotify_event*>(events + offset);
                    if (event->mask & IN_IGNORED)
                        library_watch_paths_.erase(event->wd);
                    else if (event->mask &
                             (IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_CREATE |
                              IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF | IN_Q_OVERFLOW)) {
                        const std::string_view name =
                            event->len ? std::string_view(event->name) : std::string_view{};
                        const auto watched = library_watch_paths_.find(event->wd);
                        const bool state_directory =
                            watched != library_watch_paths_.end() &&
                            watched->second == library_.root() / ".notaker";
                        if (name.empty() ||
                            (state_directory ? (name == "metadata" || name == "notebooks.json")
                                             : !name.starts_with('.') && name != "attachments"))
                            changed = true;
                    }
                    offset += sizeof(inotify_event) + event->len;
                }
            }
            if (changed) {
                if (library_watch_timer_)
                    loop_.remove(library_watch_timer_);
                library_watch_timer_ = loop_.add_timer(150ms, 0ms, [this] {
                    library_watch_timer_ = 0;
                    refresh();
                });
            }
        });
    }

    void sync_library_watches(const std::vector<fs::path>& directories) {
        if (library_watch_ < 0)
            return;
        for (auto it = library_watch_paths_.begin(); it != library_watch_paths_.end();) {
            if (std::find(directories.begin(), directories.end(), it->second) ==
                directories.end()) {
                ::inotify_rm_watch(library_watch_, it->first);
                it = library_watch_paths_.erase(it);
            } else
                ++it;
        }
        for (const auto& path : directories) {
            if (std::any_of(library_watch_paths_.begin(), library_watch_paths_.end(),
                            [&](const auto& pair) { return pair.second == path; }))
                continue;
            const int wd = ::inotify_add_watch(
                library_watch_, path.c_str(),
                IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE | IN_ATTRIB |
                    IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR | IN_DONT_FOLLOW);
            if (wd >= 0)
                library_watch_paths_[wd] = path;
        }
    }

    void external_conflict(const std::shared_ptr<Session>& s, bool missing) {
        s->conflict = true;
        s->external_missing = missing;
        s->status = missing ? "Removed externally. Ctrl+S keeps a new copy; Ctrl+R preserves "
                              "recovery and closes this entry."
                            : "Changed externally. Local edits retained; Ctrl+R preserves recovery "
                              "and loads disk.";
        for (auto& view : views_)
            if (view->session == s) {
                view->closing = false;
                view->status.clear();
            }
        const auto version = s->document->version();
        if (s->recovery_version == version)
            return;
        s->recovery_version = version;
        const auto note = s->note;
        const auto body = s->document->text();
        worker_.post([this, s, note, body, version] {
            try {
                const auto path = library_.preserve_recovery(note, body);
                loop_.post([this, s, path, version] {
                    if (s->conflict && s->recovery_version == version) {
                        s->status += " Recovery: " + path.string();
                        redraw();
                    }
                });
            } catch (const std::exception& e) {
                const auto error = std::string(e.what());
                loop_.post([this, s, error] {
                    s->status += " Recovery failed: " + error;
                    redraw();
                });
            }
        });
    }

    void search(View& view) {
        view.search_matches.clear();
        if (view.query.empty())
            return;
        auto* ptr = &view;
        const auto query = view.query;
        const auto index = search_index_;
        const auto started = Clock::now();
        worker_.post([this, ptr, query, index, started] {
            const auto needle = lower(query);
            std::set<std::string> matches;
            for (const auto& [path, text] : *index)
                if (text.find(needle) != std::string::npos)
                    matches.insert(path);
            loop_.post([this, ptr, query, index, started, matches = std::move(matches)]() mutable {
                if (!live(ptr) || ptr->query != query || search_index_ != index)
                    return;
                ptr->search_matches = std::move(matches);
                trace_event(
                    {{"event", "search_complete"},
                     {"matches", ptr->search_matches.size()},
                     {"elapsed_ms",
                      std::chrono::duration<double, std::milli>(Clock::now() - started).count()}});
                redraw();
            });
        });
    }

    void refresh() {
        const auto generation = ++discovery_generation_;
        if (refreshing_) {
            refresh_again_ = true;
            return;
        }
        refreshing_ = true;
        discovery_worker_.post([this, generation] {
            try {
                auto books = library_.notebooks();
                auto notebook_order = library_.notebook_order();
                std::map<std::string, std::vector<std::string>> sections;
                for (const auto& book : books)
                    sections[book] = library_.sections(book);
                loop_.post([this, generation, books] {
                    if (generation == discovery_generation_) {
                        notebooks_ = books;
                        redraw();
                    }
                });
                auto notes = library_.list_notes({}, discovery_stop_.get_token());
                auto index = std::make_shared<SearchIndex>();
                index->reserve(notes.size());
                for (const auto& note : notes)
                    index->emplace_back(note.path.string(), lower(note.title + "\n" + note.body));
                std::vector<fs::path> directories{library_.root(), library_.root() / ".notaker",
                                                  library_.root() / ".notaker" / "metadata"};
                for (const auto& name : {"Journal", "Notebooks"}) {
                    const auto base = library_.root() / name;
                    if (!fs::exists(base))
                        continue;
                    directories.push_back(base);
                    for (auto it = fs::recursive_directory_iterator(base);
                         it != fs::recursive_directory_iterator{}; ++it) {
                        if (it->is_symlink() || it->path().filename().string().starts_with('.')) {
                            if (it->is_directory())
                                it.disable_recursion_pending();
                            continue;
                        }
                        if (it->is_directory())
                            directories.push_back(it->path());
                    }
                }
                loop_.post([this, generation, notes = std::move(notes), books = std::move(books),
                            notebook_order = std::move(notebook_order), sections = std::move(sections),
                            index, directories = std::move(directories)]() mutable {
                    if (generation != discovery_generation_) {
                        refreshing_ = false;
                        refresh_again_ = false;
                        refresh();
                        return;
                    }
                    const auto active = sessions_;
                    for (const auto& [key, s] : active) {
                        if (s->note.path.empty() || s->deleted || s->saving || s->operation)
                            continue;
                        auto found =
                            std::find_if(notes.begin(), notes.end(),
                                         [&](const Note& note) { return note.id == s->note.id; });
                        if (found == notes.end())
                            found = std::find_if(notes.begin(), notes.end(), [&](const Note& note) {
                                return note.path == s->note.path;
                            });
                        if (found == notes.end()) {
                            external_conflict(s, true);
                            continue;
                        }
                        if (found->disk_content == s->note.disk_content &&
                            found->path == s->note.path && found->title == s->note.title &&
                            found->id == s->note.id && found->parent_id == s->note.parent_id &&
                            found->order == s->note.order && found->section == s->note.section)
                            continue;
                        if (s->dirty() || s->conflict) {
                            external_conflict(s, false);
                            continue;
                        }
                        const bool moved = found->path != s->note.path;
                        const bool changed_identity = found->id != s->note.id;
                        cancel_format(s);
                        s->note = *found;
                        if (changed_identity || s->document->text() != found->body)
                            s->document->reset(found->body);
                        s->saved = s->document->version();
                        s->status = "Updated from disk";
                        s->diagnostics.clear();
                        if (moved)
                            remember_session(s);
                        for (auto& view : views_)
                            if (view->session == s) {
                                view->notebook = found->notebook;
                                view->section = found->section;
                                view->selected_sections[found->notebook] = found->section;
                                view->selected_sessions[found->notebook] = s;
                                view->reveal_tab = true;
                                release_language_server(*view);
                                const auto language = language_for_path(s->note.path);
                                view->editor->language = language.empty() ? "markdown" : language;
                                const auto mode = markdown_path(s->note.path) ? view->markdown_mode : View::PageMode::source;
                                view->preview = mode != View::PageMode::source;
                                view->editing_formatted = mode == View::PageMode::live;
                                view->editor->cursor = view->editor->anchor = 0;
                                if (view->editing_formatted)
                                    view->formatted->select_source(0, 0);
                                view->editor->diagnostics.clear();
                                view->preview_version = ~std::uint64_t{0};
                                view->apply_pending = {};
                                view->panel_lines.clear();
                                view->panel_actions.clear();
                            }
                        trace_event({{"event", "external_note_updated"},
                                     {"id", s->note.id},
                                     {"identity_changed", changed_identity}});
                    }
                    notes_ = std::move(notes);
                    task_index_dirty_ = true;
                    search_index_ = index;
                    for (auto& view : views_)
                        search(*view);
                    notebooks_ = std::move(books);
                    sections_ = std::move(sections);
                    if (!pending_order_writes_ && std::none_of(views_.begin(), views_.end(),
                        [](const auto& view) { return view->tab_dragging; }))
                        notebook_order_ = std::move(notebook_order);
                    order_notebooks();
                    sync_library_watches(directories);
                    refreshing_ = false;
                    library_loaded_ = true;
                    trace_event({{"event", "library_ready"},
                                 {"notes", notes_.size()},
                                 {"generation", generation}});
                    for (auto& view : views_)
                        if (view->awaiting_initial && !view->scratch) {
                            view->awaiting_initial = false;
                            if (!view->session || view->session->dirty() || view->session->saving ||
                                view->session->operation ||
                                !view->session->document->text().empty() ||
                                view->session->note.title != "Untitled")
                                continue;
                            for (const auto& note : notes_)
                                if (note.notebook == view->notebook) {
                                    select_note(*view, note);
                                    break;
                                }
                        }
                    redraw();
                    if (refresh_again_) {
                        refresh_again_ = false;
                        refresh();
                    }
                });
            } catch (const std::exception& e) {
                const auto error = std::string(e.what());
                loop_.post([this, error] {
                    refreshing_ = false;
                    for (auto& view : views_)
                        view->status = "Library: " + error;
                    redraw();
                    if (refresh_again_) {
                        refresh_again_ = false;
                        refresh();
                    }
                });
            }
        });
    }

    void order_notebooks() {
        auto rank = [this](const std::string& name) {
            return std::find(notebook_order_.begin(), notebook_order_.end(), name) -
                   notebook_order_.begin();
        };
        std::stable_sort(notebooks_.begin(), notebooks_.end(), [&](const auto& a, const auto& b) {
            const auto ar = rank(a), br = rank(b);
            if (ar != br)
                return ar < br;
            if (a == "Journal" || b == "Journal")
                return a == "Journal" && b != "Journal";
            return a < b;
        });
    }

    void config() {
        nlohmann::json j{{"light", theme_appearance(themes_).light},
                         {"format_as_you_type", format_as_you_type_},
                         {"formatter_offer_dismissed", formatter_offer_dismissed_},
                         {"icon_style", icon_style_choice(icon_style_).key},
                         {"notebook_order", notebook_order_}, // Preserve legacy order until explicitly reordered.
                         {"main_width", main_width_},
                         {"main_height", main_height_},
                         {"scratch_width", scratch_width_},
                         {"scratch_height", scratch_height_}};
        auto path = library_.root() / ".notaker" / "ui.json";
        auto value = j.dump(2);
        worker_.post([path, value] {
            auto temp = path;
            temp += ".tmp";
            {
                std::ofstream f(temp);
                f << value;
                if (!f)
                    throw std::runtime_error("Cannot save UI settings");
            }
            fs::rename(temp, path);
        });
    }

    void accept_launch() {
        for (;;) {
            int client = accept4(instance_.fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (client < 0)
                break;

            struct Pending {
                int fd;
                std::string bytes;
                EventLoop::SourceId source{}, timer{};
            };

            auto request = std::make_shared<Pending>();
            request->fd = client;
            auto close_request = [this, request] {
                if (request->fd < 0)
                    return;
                loop_.remove(request->source);
                loop_.remove(request->timer);
                ::close(request->fd);
                request->fd = -1;
            };
            request->timer = loop_.add_timer(2s, 0ms, close_request);
            request->source =
                loop_.add_fd(client, POLLIN | POLLHUP, [this, request, close_request](short) {
                    char buffer[4096];
                    auto n = read(request->fd, buffer, sizeof(buffer));
                    if (n > 0)
                        request->bytes.append(buffer, static_cast<std::size_t>(n));
                    bool ready = request->bytes.find('\n') != std::string::npos;
                    if (ready) {
                        try {
                            auto message = nlohmann::json::parse(request->bytes);
                            open(message.value("scratch", false), message.value("token", ""));
                            (void)send(request->fd, "OK", 2, MSG_NOSIGNAL);
                        } catch (const std::exception& e) {
                            std::cerr << "Launch request: " << e.what() << '\n';
                        }
                        close_request();
                    } else if (n == 0 || request->bytes.size() > 8192 ||
                               (n < 0 && errno != EAGAIN && errno != EINTR))
                        close_request();
                });
        }
    }

    std::shared_ptr<Session> blank(std::string notebook, std::string section = {},
                                   std::string parent_id = {}) {
        auto s = std::make_shared<Session>();
        s->note.notebook = std::move(notebook);
        s->note.section = std::move(section);
        s->note.parent_id = std::move(parent_id);
        s->note.title = "Untitled";
        s->note.automatic_title = true;
        s->note.kind = s->note.notebook == "Journal" ? "journal" : "note";
        s->document = std::make_shared<Document>();
        s->saved = s->document->version();
        s->status = "New entry";
        sessions_["draft:" + Library::new_id()] = s;
        return s;
    }

    void attach(View& v, std::shared_ptr<Session> s) {
        v.showing_tasks = false;
        v.task_view.drag_id.clear();
        task_index_dirty_ = true;
        ++v.navigation_generation;
        v.pending_anchor.reset();
        release_language_server(v);
        if (v.editor && v.session) {
            if (v.preview && v.editing_formatted && v.formatted)
                v.editor->select(v.formatted->source_anchor(), v.formatted->source_cursor());
            v.positions[v.session.get()] = {v.editor->cursor, v.editor->anchor, v.editor->scroll};
        }
        if (v.session && v.session != s && v.session->dirty() && !v.session->deleted)
            save(v.session, "leave");
        v.awaiting_initial = false;
        v.session = std::move(s);
        v.toolbar_version = ~std::uint64_t{0};
        v.table_picker.reset();
        const auto mode = markdown_path(v.session->note.path) ? v.markdown_mode : View::PageMode::source;
        v.preview = mode != View::PageMode::source;
        v.editing_formatted = mode == View::PageMode::live;
        v.notebook = v.session->note.notebook;
        v.section = v.session->note.section;
        v.selected_sections[v.notebook] = v.section;
        auto ancestor = v.session->note.parent_id;
        std::set<std::string> visited;
        while (!ancestor.empty() && visited.insert(ancestor).second) {
            v.collapsed_pages.erase(ancestor);
            const auto parent = std::find_if(notes_.begin(), notes_.end(),
                [&](const Note& note) { return note.id == ancestor; });
            ancestor = parent == notes_.end() ? "" : parent->parent_id;
        }
        if (std::find(notebooks_.begin(), notebooks_.end(), v.session->note.notebook) ==
            notebooks_.end()) {
            notebooks_.push_back(v.session->note.notebook);
            order_notebooks();
        }
        v.selected_sessions[v.session->note.notebook] = v.session;
        v.editor = std::make_unique<Editor>(v.session->document);
        const auto language = language_for_path(v.session->note.path);
        v.editor->language = language.empty() ? "markdown" : language;
        const auto weak = std::weak_ptr(v.session);
        auto* ptr = &v;
        v.editor->can_edit = [weak] {
            auto session = weak.lock();
            return session && !session->operation && !session->deleted;
        };
        v.editor->changed = [this, weak] {
            if (auto session = weak.lock())
                edited(session);
        };
        v.editor->copy_text = [this](std::string text) {
            clipboard_.offer({{"text/plain;charset=utf-8", text}, {"text/plain", text}},
                             seat_.input_serial());
        };
        v.editor->paste_text = [this, ptr] {
            if (live(ptr))
                paste(*ptr);
        };
        v.formatted = std::make_unique<FormattedEditor>(v.session->document);
        v.formatted->can_edit = v.editor->can_edit;
        v.formatted->changed = v.editor->changed;
        v.formatted->editor.copy_text = v.editor->copy_text;
        v.formatted->editor.paste_text = v.editor->paste_text;
        v.formatted->edit_task = [this, ptr](const std::string& id) {
            task_action(*ptr, {TaskViewActionKind::Edit, id, {}});
        };
        v.formatted->toggle_task = [this, ptr](const std::string& id) {
            const auto version = ptr->session->document->version();
            ptr->status.clear();
            task_action(*ptr, {TaskViewActionKind::ToggleDone, id, {}});
            ptr->formatted->error =
                version == ptr->session->document->version() ? ptr->status : std::string{};
        };
        v.formatted->task_status = [this](const std::string& id) {
            index_tasks();
            const auto entry =
                std::find_if(task_entries_.begin(), task_entries_.end(),
                             [&](const TaskViewEntry& item) { return item.task.id == id; });
            return entry != task_entries_.end() && entry->blocked ? " · Blocked" : "";
        };
        v.formatted->edit_source = [this, ptr] {
            select_page_mode(*ptr, View::PageMode::source);
        };
        v.formatted->tooltip = [ptr](ui::Rect rect, const std::string& label) {
            ptr->tooltips.emplace_back(rect, label);
        };
        v.formatted->draw_image = [this, ptr](ui::Renderer& r, const MarkdownRun& run,
                                              ui::Rect rect) {
            r.push_clip(rect);
            float y = rect.y + 8;
            image(*ptr, r, run, rect.x + 8, y, std::max(1.F, rect.width - 16),
                  std::max(1.F, rect.height - 16));
            r.pop_clip();
        };
        v.formatted->open_image = [this, ptr](const std::string& target) {
            const auto path = image_path(*ptr, target);
            if (!path) {
                ptr->status = "Only local image attachments can be opened here.";
                return;
            }
            tool_worker_.post([path = path->string()] {
                ProcessRequest request;
                request.argv = {"xdg-open", path};
                request.timeout = 5s;
                run_process(request);
            });
        };
        if (auto it = v.positions.find(v.session.get()); it != v.positions.end()) {
            v.editor->cursor = std::min(it->second.cursor, v.session->document->size());
            v.editor->anchor = std::min(it->second.anchor, v.session->document->size());
            v.editor->scroll = it->second.scroll;
        }
        v.editor->normalize_selection();
        if (v.preview && v.editing_formatted)
            v.formatted->select_source(v.editor->cursor, v.editor->anchor);
        trace_event({{"event", "page_mode"}, {"mode", mode_name(mode)}, {"scratch", v.scratch}});
        trace_event({{"event", "document_loaded"}, {"bytes", v.session->document->size()}});
        v.preview_version = v.preview_requested = v.preview_layout_version = ~std::uint64_t{0};
        v.preview_scroll = 0;
        v.panel_lines.clear();
        v.panel_actions.clear();
        v.panel_scroll = 0;
        v.apply_pending = {};
        v.status.clear();
        schedule_diagnostics(v);
        redraw();
    }

    void select_note(View& v, const Note& note) {
        auto key = note.path.string();
        auto it = sessions_.find(key);
        std::shared_ptr<Session> s;
        if (it != sessions_.end())
            s = it->second;
        else {
            s = std::make_shared<Session>();
            s->note = note;
            s->document = std::make_shared<Document>(note.body);
            s->saved = s->document->version();
            sessions_[key] = s;
        }
        v.selected_by_notebook[note.notebook] = key;
        attach(v, s);
    }

    void open(bool scratch, const std::string& token = {}) {
        for (auto& v : views_)
            if (v->scratch == scratch) {
                v->closing = false;
                activation_.activate(token, v->window->surface());
                v->window->request_redraw();
                return;
            }
        auto v = std::make_unique<View>();
        v->scratch = scratch;
        auto* raw = v.get();
        v->window = std::make_unique<ui::Window>(
            display_, egl_, fonts_,
            ui::WindowOptions{.title = scratch ? "NoTaker Scratch" : "NoTaker",
                              .app_id = scratch ? "notaker-scratch" : "notaker",
                              .width = scratch ? scratch_width_ : main_width_,
                              .height = scratch ? scratch_height_ : main_height_,
                              .min_width = scratch ? 320 : 760,
                              .min_height = scratch ? 200 : 460,
                              .background = palette_.background,
                              .background_opacity = background_opacity_,
                              .parent_window = {}});
        v->window->set_draw_handler(
            [this, raw](ui::Renderer& r, const ui::Rect& rect) { draw(*raw, r, rect); });
        v->window->set_close_handler([this, raw] {
            if (raw->session && raw->session->importing)
                raw->session->import_cancel.request_stop();
            if (raw->scratch) {
                scratch_width_ = raw->window->width();
                scratch_height_ = raw->window->height();
            } else {
                main_width_ = raw->window->width();
                main_height_ = raw->window->height();
            }
            config();
            raw->closing = true;
            if (raw->session && raw->session->dirty())
                save(raw->session, "close");
            flush_close();
        });
        if (!token.empty())
            v->window->set_frame_shown_handler([this, raw, token] {
                activation_.activate(token, raw->window->surface());
                raw->window->set_frame_shown_handler({});
            });
        views_.push_back(std::move(v));
        bool selected = false;
        if (!selected && !scratch)
            for (auto& n : notes_)
                if (n.notebook == "Journal") {
                    select_note(*raw, n);
                    selected = true;
                    break;
                }
        if (!selected)
            attach(*raw, blank("Journal"));
        raw->awaiting_initial = !scratch && !library_loaded_;
        raw->window->request_redraw();
    }

    void edited(const std::shared_ptr<Session>& s) {
        task_index_dirty_ = true;
        cancel_format(s);
        if (!s->suppress_format)
            schedule_format(s);
        if (!s->dirty())
            return;
        const auto now = Clock::now();
        if (!s->dirty_since) {
            s->first_dirty = now;
            s->dirty_since = true;
        }
        s->edited = now;
        if (!s->conflict)
            s->status = "Unsaved";
        if (s->autosave_timer)
            loop_.remove(s->autosave_timer);
        if (s->checkpoint_timer)
            loop_.remove(s->checkpoint_timer);
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - s->first_dirty);
        const auto delay = std::max(0ms, std::min(750ms, 5000ms - elapsed));
        s->autosave_timer = loop_.add_timer(delay, 0ms, [this, s] {
            s->autosave_timer = 0;
            save(s, "autosave");
        });
        const auto version = s->document->version();
        s->checkpoint_timer = loop_.add_timer(30s, 0ms, [this, s, version] {
            s->checkpoint_timer = 0;
            if (s->document->version() == version && !s->note.path.empty())
                save(s, "checkpoint");
        });
        s->diagnostics.clear();
        for (auto& v : views_)
            if (v->session == s) {
                v->tool_cancel.request_stop();
                ++v->tool_generation;
                v->editor->diagnostics.clear();
                v->apply_pending = {};
                v->awaiting_initial = false;
                schedule_diagnostics(*v);
            }
        redraw();
        seat_.update_text_input();
    }

    void remember_session(const std::shared_ptr<Session>& s) {
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (it->second == s)
                it = sessions_.erase(it);
            else
                ++it;
        }
        sessions_[s->note.path.empty() ? "draft:" + Library::new_id() : s->note.path.string()] = s;
    }

    void failed_save(const std::shared_ptr<Session>& s, const std::string& error, bool conflict) {
        next_library_.reset();
        s->saving = false;
        s->operation = false;
        s->save_again = false;
        s->pending_reason.clear();
        s->conflict = conflict;
        s->status = error;
        bool shown = false;
        for (auto& v : views_) {
            v->closing = false;
            if (v->session == s) {
                v->status = error;
                shown = true;
            }
        }
        // A failed save of a note left behind by tab switching must stay reachable.
        if (!shown && !views_.empty())
            attach(*views_.front(), s);
        if (conflict)
            refresh();
        redraw();
    }

    void save(const std::shared_ptr<Session>& s, std::string reason) {
        if (!s || s->deleted)
            return;
        // Metadata edits must be written even when the body has not changed.
        if (s->pending_title && reason == "autosave")
            reason = "rename";
        if (s->conflict) {
            if (s->external_missing && reason == "save") {
                s->recreate_empty = true;
                auto ext = lower(s->note.path.extension().string());
                if (ext != ".md" && ext != ".markdown")
                    s->recreate_source = s->note.path.filename().string();
                s->note.path.clear();
                s->note.id.clear();
                s->note.disk_content.clear();
                s->conflict = false;
                s->external_missing = false;
            } else
                return;
        }
        if (s->saving || s->operation) {
            s->save_again = true;
            if (reason != "autosave")
                s->pending_reason = reason;
            return;
        }
        if (!s->dirty() && reason == "autosave")
            return;
        auto body = s->document->text();
        if (s->note.path.empty() && body.empty() && !s->recreate_empty && !s->pending_title) {
            s->saved = s->document->version();
            s->dirty_since = false;
            s->status = "New entry";
            flush_close();
            return;
        }
        auto note = s->note;
        const auto requested_title = s->pending_title;
        if (requested_title) {
            note.title = *requested_title;
            note.automatic_title = false;
        }
        const auto recreate_source = s->recreate_source;
        const auto version = s->document->version();
        s->saving = true;
        s->status = "Saving…";
        for (auto& view : views_)
            if (view->session == s)
                view->status.clear();
        redraw();
        worker_.post([this, s, note = std::move(note), body = std::move(body), version, reason,
                      recreate_source, requested_title]() mutable {
            try {
                if (note.path.empty()) {
                    note = recreate_source.empty()
                               ? library_.create_note(note.notebook, note.title, body, note.section,
                                                      note.parent_id, note.automatic_title)
                               : library_.create_source(note.notebook, recreate_source, body,
                                                        note.section);
                } else
                    library_.save(note, body, reason);
                if (reason != "autosave")
                    library_.checkpoint(note, reason);
                loop_.post([this, s, note = std::move(note), version, requested_title]() mutable {
                    s->note = std::move(note);
                    // A title edited during this save belongs to the next save.
                    if (s->pending_title == requested_title)
                        s->pending_title.reset();
                    s->recreate_source.clear();
                    s->recreate_empty = false;
                    s->saved = version;
                    s->saving = false;
                    s->dirty_since = false;
                    s->status = s->dirty() ? "Unsaved" : "Saved";
                    remember_session(s);
                    const auto pending = s->pending_reason.empty() ? "autosave" : s->pending_reason;
                    const bool again = s->save_again;
                    s->save_again = false;
                    s->pending_reason.clear();
                    if (again || s->dirty())
                        save(s, pending);
                    refresh();
                    flush_close();
                    redraw();
                });
            } catch (const ConflictError& e) {
                const auto error = std::string(e.what()) +
                                   " — Ctrl+R reloads disk and preserves current local edits";
                loop_.post([this, s, error] { failed_save(s, error, true); });
            } catch (const std::exception& e) {
                const auto error = "Save failed: " + std::string(e.what());
                loop_.post([this, s, error, note] {
                    s->note = note;
                    failed_save(s, error, false);
                });
            }
        });
    }

    void flush_close() {
        loop_.post([this] {
            if (settings_saving_)
                return;
            const bool all_closing =
                !views_.empty() &&
                std::all_of(views_.begin(), views_.end(), [](const auto& v) { return v->closing; });
            if (all_closing) {
                for (const auto& [key, session] : sessions_)
                    if (session->importing)
                        session->import_cancel.request_stop();
                // Include detached drafts and notes with a previous failed save.
                const auto sessions = sessions_;
                for (const auto& [key, s] : sessions)
                    if (!s->deleted && (s->dirty() || s->saving || s->operation || s->conflict)) {
                        if (s->conflict) {
                            failed_save(s, s->status, true);
                            return;
                        }
                        if (s->saving || s->operation)
                            return;
                        save(s, "close");
                        return;
                    }
            }
            for (auto it = views_.begin(); it != views_.end();) {
                auto& v = *it;
                if (v->closing &&
                    (!v->session || (!v->session->dirty() && !v->session->saving &&
                                     !v->session->operation && !v->session->conflict))) {
                    if (v->theme_open) {
                        apply_palette();
                        redraw();
                    }
                    release_language_server(*v);
                    if (v->drag_timer)
                        loop_.remove(v->drag_timer);
                    accessibility_.remove_window(v->scratch ? "scratch" : "main");
                    seat_.forget_surface(v->window->surface());
                    if (views_.size() == 1)
                        images_.clear();
                    it = views_.erase(it);
                } else
                    ++it;
            }
            if (views_.empty())
                loop_.quit();
        });
    }

    void prompt(View& v, std::string title, std::string initial,
                std::function<void(std::string)> done) {
        if (v.tab_dragging)
            config();
        v.pressed_tab.clear();
        v.tab_dragging = false;
        ++v.prompt_generation;
        v.prompt_confirmation = false;
        v.prompt_title = std::move(title);
        v.prompt = std::make_unique<ui::TextField>(std::move(initial));
        v.prompt->select_all();
        ui::TextField::focus_input(v.prompt.get());
        v.prompt_done = std::move(done);
        v.window->request_redraw();
        seat_.update_text_input();
    }

    void finish_confirmation(View& v, bool yes) {
        if (!v.prompt || !v.prompt_confirmation)
            return;
        auto done = std::move(v.prompt_done);
        v.prompt.reset();
        v.prompt_confirmation = false;
        ui::TextField::focus_input(nullptr);
        if (yes && done)
            done("yes");
        seat_.update_text_input();
        redraw();
    }

    void new_note(View& v) { attach(v, blank(v.notebook, v.section)); }

    void persist_notebook_order(View& v) {
        const auto order = notebook_order_;
        auto* ptr = &v;
        ++pending_order_writes_;
        worker_.post([this, ptr, order] {
            std::string error;
            try {
                library_.set_notebook_order(order);
            } catch (const std::exception& e) {
                error = e.what();
            }
            loop_.post([this, ptr, error] {
                --pending_order_writes_;
                if (!error.empty() && live(ptr))
                    ptr->status = "Notebook order: " + error;
                refresh();
            });
        });
    }

    void switch_section(View& v, const std::string& section) {
        v.section = section;
        v.selected_sections[v.notebook] = section;
        v.query.clear();
        v.list_scroll = 0;
        const auto rows = page_tree(notes_, v.notebook, section);
        if (!rows.empty())
            select_note(v, *rows.front().note);
        else
            attach(v, blank(v.notebook, section));
        trace_event({{"event", "section_selected"}, {"notebook", v.notebook}, {"section", section}});
    }

    void new_section(View& v) {
        if (v.scratch || v.notebook == "Journal") {
            v.status = "Choose a notebook to create a section";
            redraw();
            return;
        }
        auto* ptr = &v;
        const auto book = v.notebook;
        prompt(v, "New section in " + book, "", [this, ptr, book](std::string section) {
            if (section.empty())
                return;
            worker_.post([this, ptr, book, section] {
                try {
                    library_.create_section(book, section);
                    auto sections = library_.sections(book);
                    loop_.post([this, ptr, book, section, sections = std::move(sections)] {
                        sections_[book] = sections;
                        refresh();
                        if (live(ptr) && ptr->notebook == book)
                            switch_section(*ptr, section);
                        trace_event({{"event", "section_created"}, {"notebook", book},
                                     {"section", section}});
                    });
                } catch (const std::exception& e) {
                    report(ptr, e.what());
                }
            });
        });
    }

    void new_subpage(View& v) {
        const auto s = v.session;
        if (v.scratch || !s || s->note.notebook == "Journal") {
            v.status = "Choose a notebook page to create a subpage";
        } else if (s->note.path.empty() || s->saving || s->operation || s->conflict || s->deleted) {
            v.status = "Save the parent page before creating a subpage";
        } else {
            v.collapsed_pages.erase(s->note.id);
            attach(v, blank(s->note.notebook, s->note.section, s->note.id));
        }
        redraw();
    }

    void move_to_section(View& v) {
        const auto s = v.session;
        if (!s || s->note.path.empty() || s->note.notebook == "Journal") {
            v.status = "Choose a saved notebook page to move into a section";
            redraw();
            return;
        }
        auto* ptr = &v;
        prompt(v, "Move page and subpages to section (empty = unfiled)", s->note.section,
               [this, ptr, s](std::string section) {
                   if (live(ptr) && ptr->session == s)
                       move_session(*ptr, s, s->note.notebook, section);
               });
    }

    // Only metadata changes here. Text, links and attachments remain at the same
    // paths; the storage layer checks relationships and stale-file guards.
    void arrange_page(View& v, const std::string& parent, const std::string& before = {}) {
        const auto s = v.session;
        if (!s || s->note.path.empty() || s->note.notebook == "Journal" || s->deleted) {
            v.status = "Choose a saved notebook page to organise";
            redraw();
            return;
        }
        std::vector<std::shared_ptr<Session>> affected;
        for (const auto& [key, session] : sessions_) {
            (void)key;
            if (session->dirty() || session->saving || session->operation || session->conflict) {
                v.status = "Wait for saves or resolve open notes before organising pages";
                redraw();
                return;
            }
            affected.push_back(session);
        }
        const auto note = s->note;
        std::vector<Note> siblings;
        for (const auto& candidate : notes_)
            if (candidate.id != note.id && candidate.notebook == note.notebook &&
                candidate.section == note.section && candidate.parent_id == parent)
                siblings.push_back(candidate);
        std::sort(siblings.begin(), siblings.end(),
                  [](const Note& a, const Note& b) { return page_less(&a, &b); });
        auto position = std::find_if(siblings.begin(), siblings.end(),
                                     [&](const Note& candidate) { return candidate.id == before; });
        const auto index = static_cast<std::size_t>(position - siblings.begin());
        Note moved = note;
        moved.parent_id = parent;
        bool spaced = true;
        if (siblings.empty())
            moved.order = 1024;
        else if (!index) {
            spaced = siblings.front().order >= std::numeric_limits<std::int64_t>::min() + 1024;
            if (spaced)
                moved.order = siblings.front().order - 1024;
        } else if (index == siblings.size()) {
            spaced = siblings.back().order <= std::numeric_limits<std::int64_t>::max() - 1024;
            if (spaced)
                moved.order = siblings.back().order + 1024;
        } else {
            const auto low = siblings[index - 1].order, high = siblings[index].order;
            moved.order = std::midpoint(low, high);
            spaced = moved.order > low && moved.order < high;
        }
        std::vector<Note> changes;
        if (spaced)
            changes.push_back(moved);
        else {
            siblings.insert(siblings.begin() + index, moved);
            for (std::size_t i = 0; i < siblings.size(); ++i) {
                const auto order = static_cast<std::int64_t>(i + 1) * 1024;
                if (siblings[i].order != order || siblings[i].id == note.id) {
                    siblings[i].order = order;
                    changes.push_back(siblings[i]);
                }
            }
            // Validate/reparent the requested page first. A rejected cycle must
            // not change any unrelated sibling order.
            const auto requested = std::find_if(changes.begin(), changes.end(),
                [&](const Note& candidate) { return candidate.id == note.id; });
            if (requested != changes.end())
                std::rotate(changes.begin(), requested, requested + 1);
        }
        struct HierarchyEdit {
            Note original;
            std::string parent;
            std::int64_t order;
        };
        std::vector<HierarchyEdit> edits;
        for (const auto& change : changes) {
            const auto original = std::find_if(notes_.begin(), notes_.end(),
                [&](const Note& candidate) { return candidate.id == change.id; });
            if (change.id == note.id)
                edits.push_back({note, change.parent_id, change.order});
            else if (original != notes_.end())
                edits.push_back({*original, change.parent_id, change.order});
        }
        for (const auto& session : affected)
            session->operation = true;
        auto* ptr = &v;
        worker_.post([this, ptr, s, affected, edits = std::move(edits), parent]() mutable {
            std::string error;
            try {
                for (auto& edit : edits)
                    library_.set_page_hierarchy(edit.original, edit.parent, edit.order);
            } catch (const std::exception& e) {
                error = e.what();
            }
            try {
                auto updated = library_.list_notes();
                loop_.post([this, ptr, s, affected, parent, error,
                            updated = std::move(updated)]() mutable {
                    for (const auto& session : affected) {
                        auto found = std::find_if(updated.begin(), updated.end(),
                            [&](const Note& candidate) { return candidate.id == session->note.id; });
                        if (found != updated.end()) {
                            session->note = *found;
                            if (session->document->text() != found->body)
                                session->document->reset(found->body);
                            session->saved = session->document->version();
                        }
                        session->operation = false;
                    }
                    notes_ = std::move(updated);
                    if (live(ptr)) {
                        ptr->collapsed_pages.erase(parent);
                        ptr->status = error.empty() ? "Page organisation saved" : error;
                    }
                    trace_event({{"event", "hierarchy_changed"}, {"id", s->note.id},
                                 {"parent", s->note.parent_id}, {"order", s->note.order},
                                 {"error", error}});
                    refresh();
                    flush_close();
                    redraw();
                });
            } catch (const std::exception& e) {
                const auto message = error.empty() ? std::string(e.what()) : error;
                loop_.post([this, ptr, s, affected, message] {
                    for (const auto& session : affected)
                        session->operation = false;
                    operation_error(ptr, s, message);
                    refresh();
                });
            }
        });
        redraw();
    }

    void page_hierarchy_action(View& v, int action) {
        const auto s = v.session;
        if (!s || s->note.path.empty() || s->note.notebook == "Journal") {
            v.status = "Choose a saved notebook page to organise";
            redraw();
            return;
        }
        const auto& note = s->note;
        if (action == 1) { // Promote to the parent's level.
            const auto parent = std::find_if(notes_.begin(), notes_.end(),
                [&](const Note& candidate) { return candidate.id == note.parent_id; });
            if (note.parent_id.empty()) {
                v.status = "This page is already at the top level";
                redraw();
                return;
            }
            arrange_page(v, parent == notes_.end() ? "" : parent->parent_id);
            return;
        }
        std::vector<const Note*> siblings;
        for (const auto& candidate : notes_)
            if (candidate.notebook == note.notebook && candidate.section == note.section &&
                candidate.parent_id == note.parent_id)
                siblings.push_back(&candidate);
        std::sort(siblings.begin(), siblings.end(), page_less);
        const auto current = std::find_if(siblings.begin(), siblings.end(),
            [&](const Note* candidate) { return candidate->id == note.id; });
        if (current == siblings.end())
            return;
        if (action == 0 || action == 2) { // Nest below preceding sibling, or move up.
            if (current == siblings.begin()) {
                v.status = "There is no preceding page at this level";
                redraw();
                return;
            }
            const auto previous = *(current - 1);
            arrange_page(v, action == 0 ? previous->id : note.parent_id,
                         action == 0 ? "" : previous->id);
        } else if (current + 1 != siblings.end()) {
            arrange_page(v, note.parent_id,
                         current + 2 == siblings.end() ? "" : (*(current + 2))->id);
        }
    }

    void switch_book(View& v, std::string book) {
        if (std::find(notebooks_.begin(), notebooks_.end(), book) == notebooks_.end()) {
            notebooks_.push_back(book);
            order_notebooks();
        }
        v.notebook = book;
        v.section = v.selected_sections[book];
        v.reveal_tab = true;
        v.query.clear();
        v.list_scroll = 0;
        if (auto previous_session = v.selected_sessions[book].lock();
            previous_session && !previous_session->deleted &&
            previous_session->note.notebook == book) {
            attach(v, previous_session);
            return;
        }
        auto previous = v.selected_by_notebook[book];
        for (auto& note : notes_)
            if (note.notebook == book && (previous.empty() || note.path == previous)) {
                select_note(v, note);
                return;
            }
        attach(v, blank(book, v.section));
    }

    void new_source(View& v) {
        auto* ptr = &v;
        auto book = v.notebook == "Journal" ? "Programming" : v.notebook;
        const auto section = v.notebook == "Journal" ? "" : v.section;
        prompt(v, "New source file in " + book, "example.cpp", [this, ptr, book, section](std::string name) {
            if (name.empty())
                return;
            worker_.post([this, ptr, book, section, name] {
                try {
                    auto note = library_.create_source(book, name, "", section);
                    loop_.post([this, ptr, note, book] {
                        refresh();
                        if (live(ptr)) {
                            ptr->notebook = book;
                            select_note(*ptr, note);
                        }
                    });
                } catch (const std::exception& e) {
                    report(ptr, e.what());
                }
            });
        });
    }

    void new_book(View& v) {
        auto* ptr = &v;
        prompt(v, "New notebook", "", [this, ptr](std::string name) {
            if (name.empty())
                return;
            worker_.post([this, ptr, name] {
                try {
                    library_.create_notebook(name);
                    loop_.post([this, ptr, name] {
                        refresh();
                        if (live(ptr))
                            switch_book(*ptr, name);
                    });
                } catch (const std::exception& e) {
                    report(ptr, e.what());
                }
            });
        });
    }

    void report(View* v, std::string message) {
        loop_.post([this, v, message = std::move(message)] {
            if (live(v)) {
                v->status = message;
                v->window->request_redraw();
            }
        });
    }

    void operation_error(View* ptr, const std::shared_ptr<Session>& s, const std::string& message) {
        next_library_.reset();
        s->operation = false;
        s->status = message;
        for (auto& view : views_)
            if (view->session == s)
                view->closing = false;
        if (live(ptr))
            ptr->status = message;
        redraw();
    }

    void rename(View& v) {
        auto* ptr = &v;
        const auto s = v.session;
        if (!s)
            return;
        prompt(v, "Edit note title", s->title(), [this, ptr, s](std::string title) {
            if (!live(ptr) || ptr->session != s)
                return;
            if (title.find_first_not_of(" \t\r\n") == std::string::npos) {
                ptr->status = "The title cannot be empty";
                redraw();
                return;
            }
            if (s->conflict) {
                ptr->status = "Resolve the note's save conflict before editing its title";
                redraw();
                return;
            }
            if (s->operation || s->deleted) {
                ptr->status = "Wait for the current operation before renaming";
                redraw();
                return;
            }
            if (title == s->title() && !s->note.automatic_title)
                return;
            s->pending_title = std::move(title);
            save(s, "rename");
            redraw();
        });
    }

    void move_session(View& v, const std::shared_ptr<Session>& s, const std::string& book,
                      const std::string& section = {}) {
        auto* ptr = &v;
        if (!s || s->note.path.empty() || s->deleted ||
            (book == s->note.notebook && section == s->note.section))
            return;
        std::vector<std::shared_ptr<Session>> affected;
        for (const auto& [key, session] : sessions_) {
            if (session->dirty() || session->saving || session->operation || session->conflict) {
                ptr->status =
                    "Save or resolve open notes before moving; linked notes may also change";
                redraw();
                return;
            }
            affected.push_back(session);
        }
        for (const auto& session : affected)
            session->operation = true;
        auto note = s->note;
        worker_.post([this, ptr, s, note, book, section, affected]() mutable {
            try {
                library_.move(note, book, section);
                auto updated = library_.list_notes();
                loop_.post([this, s, note, affected, updated = std::move(updated)] {
                    for (const auto& session : affected) {
                        const auto found =
                            std::find_if(updated.begin(), updated.end(),
                                         [&](const Note& n) { return n.id == session->note.id; });
                        if (found != updated.end()) {
                            session->note = *found;
                            if (session->document->text() != found->body)
                                session->document->reset(found->body);
                            session->saved = session->document->version();
                            session->status = "Saved";
                            remember_session(session);
                            for (auto& view : views_)
                                if (view->session == session) {
                                    view->notebook = found->notebook;
                                    view->section = found->section;
                                    view->selected_sections[found->notebook] = found->section;
                                    view->selected_sessions[found->notebook] = session;
                                    view->reveal_tab = true;
                                    view->editor->cursor =
                                        std::min(view->editor->cursor, session->document->size());
                                    view->editor->anchor =
                                        std::min(view->editor->anchor, session->document->size());
                                    view->preview_version = ~std::uint64_t{0};
                                }
                        }
                        session->operation = false;
                    }
                    for (auto& view : views_)
                        if (view->session == s) {
                            view->notebook = note.notebook;
                            view->section = note.section;
                            view->selected_sections[note.notebook] = note.section;
                            view->status.clear();
                            view->selected_sessions[note.notebook] = s;
                            view->reveal_tab = true;
                        }
                    notes_ = updated;
                    task_index_dirty_ = true;
                    refresh();
                    flush_close();
                    redraw();
                });
            } catch (const std::exception& e) {
                const auto error = std::string(e.what());
                loop_.post([this, ptr, s, affected, error] {
                    for (const auto& session : affected)
                        session->operation = false;
                    operation_error(ptr, s, error);
                    refresh();
                });
            }
        });
    }

    void select_scratch_book(View& v, const std::string& book) {
        const auto s = v.session;
        if (!v.scratch || !s || book.empty() || book == s->note.notebook)
            return;
        if (s->conflict || s->operation || s->deleted) {
            v.status = "Resolve the current note before starting a new capture";
            redraw();
            return;
        }
        // attach flushes the previous capture in its original notebook, including
        // edits made during an in-flight save. Never mutate a shared note's destination.
        attach(v, blank(book));
        v.status = "New capture in " + book + " — previous note kept in " + s->note.notebook;
        seat_.update_text_input();
        redraw();
    }

    void move_note(View& v) {
        auto* ptr = &v;
        const auto s = v.session;
        if (!s || s->note.path.empty())
            return;
        prompt(v, "Move to notebook", v.notebook, [this, ptr, s](std::string book) {
            if (live(ptr) && ptr->session == s)
                move_session(*ptr, s, book);
        });
    }

    void trash_note(View& v) {
        auto* ptr = &v;
        const auto s = v.session;
        if (!s || s->note.path.empty())
            return;
        prompt(v, "Move this note to trash?", "", [this, ptr, s](std::string answer) {
            if (answer != "yes" || !live(ptr) || ptr->session != s)
                return;
            if (s->saving || s->operation || s->conflict) {
                ptr->status = "Wait for saves or resolve the conflict before deleting";
                redraw();
                return;
            }
            auto note = s->note;
            const auto body = s->document->text();
            const auto version = s->document->version();
            s->operation = true;
            worker_.post([this, ptr, s, note, body, version]() mutable {
                try {
                    library_.save(note, body, "before trash");
                    const auto trashed = library_.trash(note);
                    loop_.post([this, s, note, version, trashed] {
                        s->note = note;
                        s->saved = version;
                        s->deleted = true;
                        s->operation = false;
                        if (s->autosave_timer)
                            loop_.remove(s->autosave_timer);
                        if (s->checkpoint_timer)
                            loop_.remove(s->checkpoint_timer);
                        for (auto it = sessions_.begin(); it != sessions_.end();)
                            if (it->second == s)
                                it = sessions_.erase(it);
                            else
                                ++it;
                        for (auto& view : views_)
                            if (view->session == s) {
                                attach(*view, blank(view->notebook, view->section));
                                view->status = "Moved to trash: " + trashed.string();
                            }
                        refresh();
                        flush_close();
                        redraw();
                    });
                } catch (const std::exception& e) {
                    const auto error = std::string(e.what());
                    loop_.post([this, ptr, s, note, error] {
                        s->note = note;
                        operation_error(ptr, s, error);
                    });
                }
            });
        });
        v.prompt_confirmation = true;
        v.confirm_yes_focus = false;
        ui::TextField::focus_input(nullptr);
        seat_.update_text_input();
    }

    void restore_revision(View* ptr, const std::shared_ptr<Session>& s, const Revision& revision) {
        if (!live(ptr) || ptr->session != s)
            return;
        if (s->dirty() || s->saving || s->operation || s->conflict) {
            ptr->status = "Save or resolve current edits before restoring a revision";
            redraw();
            return;
        }
        auto note = s->note;
        s->operation = true;
        worker_.post([this, ptr, s, note, revision]() mutable {
            try {
                library_.restore(note, revision);
                loop_.post([this, s, note] {
                    s->note = note;
                    s->document->reset(note.body);
                    task_index_dirty_ = true;
                    s->saved = s->document->version();
                    s->operation = false;
                    s->status = "Revision restored";
                    for (auto& view : views_)
                        if (view->session == s) {
                            view->apply_pending = {};
                            view->panel_lines.clear();
                            view->editor->cursor = view->editor->anchor = 0;
                            view->preview_version = ~std::uint64_t{0};
                        }
                    refresh();
                    flush_close();
                    redraw();
                });
            } catch (const std::exception& e) {
                const auto error = std::string(e.what());
                loop_.post([this, ptr, s, error] { operation_error(ptr, s, error); });
            }
        });
    }

    void inspect_revision(View* ptr, const std::shared_ptr<Session>& s, const Revision& revision) {
        if (!live(ptr) || ptr->session != s)
            return;
        const auto note = s->note;
        const auto current = s->document->text();
        const auto version = s->document->version();
        worker_.post([this, ptr, s, note, current, version, revision] {
            try {
                const auto previous = library_.revision_body(note, revision);
                auto lines = [](const std::string& text) {
                    std::vector<std::string> result;
                    std::istringstream in(text);
                    std::string line;
                    while (std::getline(in, line))
                        result.push_back(line);
                    return result;
                };
                const auto old = lines(previous), fresh = lines(current);
                std::vector<std::string> diff;
                if (previous == current)
                    diff.push_back("No differences from the current document.");
                else {
                    diff.push_back("− selected revision    + current document");
                    std::size_t prefix = 0, suffix = 0;
                    while (prefix < old.size() && prefix < fresh.size() &&
                           old[prefix] == fresh[prefix])
                        ++prefix;
                    while (suffix < old.size() - prefix && suffix < fresh.size() - prefix &&
                           old[old.size() - 1 - suffix] == fresh[fresh.size() - 1 - suffix])
                        ++suffix;
                    if (prefix > 3)
                        diff.push_back("… " + std::to_string(prefix - 3) + " unchanged lines");
                    for (auto i = prefix > 3 ? prefix - 3 : 0; i < prefix; ++i)
                        diff.push_back("  " + old[i]);
                    const auto old_end = old.size() - suffix, new_end = fresh.size() - suffix;
                    for (auto i = prefix; i < old_end && i < prefix + 500; ++i)
                        diff.push_back("− " + old[i]);
                    if (old_end - prefix > 500)
                        diff.push_back("… remaining removed lines omitted from preview");
                    for (auto i = prefix; i < new_end && i < prefix + 500; ++i)
                        diff.push_back("+ " + fresh[i]);
                    if (new_end - prefix > 500)
                        diff.push_back("… remaining added lines omitted from preview");
                    for (std::size_t i = 0; i < std::min<std::size_t>(suffix, 3); ++i)
                        diff.push_back("  " + fresh[new_end + i]);
                    if (suffix > 3)
                        diff.push_back("… " + std::to_string(suffix - 3) + " unchanged lines");
                    if ((!previous.empty() && previous.back() == '\n') !=
                        (!current.empty() && current.back() == '\n'))
                        diff.push_back("Final newline differs.");
                }
                loop_.post([this, ptr, s, version, revision, diff = std::move(diff)]() mutable {
                    if (!live(ptr) || ptr->session != s)
                        return;
                    if (s->document->version() != version) {
                        ptr->status = "Document changed while comparing; select the revision again";
                        redraw();
                        return;
                    }
                    ptr->panel_title = "Revision " + short_date(revision.timestamp) +
                                       " — differences from current source";
                    ptr->panel_lines = std::move(diff);
                    ptr->panel_actions.clear();
                    ptr->panel_scroll = 0;
                    ptr->apply_pending = [this, ptr, s, revision] {
                        restore_revision(ptr, s, revision);
                    };
                    redraw();
                });
            } catch (const std::exception& e) {
                report(ptr, e.what());
            }
        });
    }

    void history(View& v) {
        auto* ptr = &v;
        const auto s = v.session;
        if (!s || s->note.path.empty())
            return;
        const auto note = s->note;
        worker_.post([this, ptr, s, note] {
            try {
                const auto revisions = library_.history(note);
                loop_.post([this, ptr, s, revisions] {
                    if (!live(ptr) || ptr->session != s)
                        return;
                    ptr->panel_title = "Revision history — select a revision to compare";
                    ptr->panel_scroll = 0;
                    ptr->panel_lines.clear();
                    ptr->panel_actions.clear();
                    ptr->apply_pending = {};
                    for (const auto& revision : revisions) {
                        ptr->panel_lines.push_back(short_date(revision.timestamp) + "  " +
                                                   revision.reason + "  " + revision.id);
                        ptr->panel_actions.push_back(
                            [this, ptr, s, revision] { inspect_revision(ptr, s, revision); });
                    }
                    if (revisions.empty())
                        ptr->panel_lines.push_back(
                            "No saved revisions yet. Ctrl+S creates a checkpoint.");
                    redraw();
                });
            } catch (const std::exception& e) {
                report(ptr, e.what());
            }
        });
    }

    std::string preferred(const std::vector<std::string>& types) {
        for (auto desired : {"text/uri-list", "image/png", "image/jpeg", "text/plain;charset=utf-8",
                             "text/plain", "UTF8_STRING"})
            if (std::find(types.begin(), types.end(), desired) != types.end())
                return desired;
        return {};
    }

    void paste(View& v, bool as_code = false, bool drop = false) {
        if (v.session && v.session->operation) {
            v.status = "Finishing document operation…";
            redraw();
            return;
        }
        auto types = drop ? clipboard_.drop_types() : clipboard_.types();
        const bool into_prompt = static_cast<bool>(v.prompt);
        const bool into_description =
            !into_prompt && v.task_form && v.task_form->fields.description_focused;
        const auto form_generation = v.task_form_generation;
        const auto generation = v.prompt_generation;
        auto type = preferred(types);
        if (into_prompt || into_description) {
            type.clear();
            for (auto mime : {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING"})
                if (std::find(types.begin(), types.end(), mime) != types.end()) {
                    type = mime;
                    break;
                }
        }
        if (type.empty()) {
            v.status = "No supported clipboard content";
            redraw();
            return;
        }
        auto* ptr = &v;
        auto s = v.session;
        auto done = [this, ptr, s, type, as_code, into_prompt, into_description, form_generation,
                     generation](std::optional<std::string> bytes) {
            if (!live(ptr) || ptr->session != s || s->operation)
                return;
            if (into_prompt) {
                if (!ptr->prompt || ptr->prompt_generation != generation)
                    return;
                if (bytes && Document::valid_utf8(*bytes) && bytes->find('\0') == std::string::npos)
                    ptr->prompt->insert(*bytes);
                else if (bytes)
                    ptr->status = "Clipboard text must be UTF-8 without NUL bytes";
                seat_.update_text_input();
                redraw();
                return;
            }
            if (into_description) {
                if (!ptr->task_form || ptr->task_form_generation != form_generation || ptr->prompt)
                    return;
                if (bytes && Document::valid_utf8(*bytes) && bytes->find('\0') == std::string::npos)
                    ptr->task_form->fields.description_editor->insert(*bytes);
                else if (bytes)
                    ptr->task_form->error = "Clipboard text must be UTF-8 without NUL bytes";
                seat_.update_text_input();
                redraw();
                return;
            }
            if (ptr->prompt || ptr->task_form || ptr->theme_open || ptr->settings_open || ptr->table_picker)
                return;
            if (!bytes) {
                ptr->status = "Clipboard transfer failed";
                redraw();
                return;
            }
            if (type == "text/uri-list" || type.starts_with("image/")) {
                import(*ptr, type, *bytes);
                return;
            }
            if (!Document::valid_utf8(*bytes) || bytes->find('\0') != std::string::npos) {
                ptr->status = "Clipboard text must be UTF-8 without NUL bytes";
                redraw();
                return;
            }
            if (as_code) {
                auto text = *bytes;
                if (ptr->preview && ptr->editing_formatted)
                    ptr->editor->select(ptr->formatted->source_anchor(),
                                        ptr->formatted->source_cursor());
                const auto selection = ptr->editor->selection();
                const auto version = s->document->version();
                prompt(*ptr, "Code language (cpp, python, …)", "cpp",
                       [this, ptr, s, text, selection, version](std::string language) {
                           if (live(ptr) && ptr->session == s && !s->operation) {
                               if (s->document->version() != version) {
                                   ptr->status = "The note changed. Paste the code again.";
                                   return;
                               }
                               ptr->editor->select(selection.first, selection.second);
                               ptr->editor->insert(fenced_code(text, language));
                               if (ptr->preview && ptr->editing_formatted)
                                   ptr->formatted->select_source(ptr->editor->cursor,
                                                                 ptr->editor->anchor);
                           }
                       });
            } else if (ptr->preview && ptr->editing_formatted) {
                ptr->formatted->insert(*bytes);
                ptr->status = ptr->formatted->error;
            } else
                ptr->editor->insert(*bytes);
            seat_.update_text_input();
            redraw();
        };
        if (drop)
            clipboard_.read_drop(type, std::move(done));
        else
            clipboard_.read(type, std::move(done));
    }

    void import(View& v, const std::string& type, const std::string& bytes) {
        auto* ptr = &v;
        const auto s = v.session;
        if (s->saving || s->operation || s->conflict) {
            v.status = "Wait for saves or resolve the conflict before importing";
            redraw();
            return;
        }
        auto note = s->note;
        const auto version = s->document->version();
        const auto body = s->document->text();
        if (v.preview && v.editing_formatted) {
            v.formatted->refresh();
            v.editor->select(v.formatted->source_anchor(), v.formatted->source_cursor());
        }
        const auto [first, last] = v.editor->selection();
        v.status = "Importing attachment…";
        s->saving = true;
        s->operation = true;
        s->importing = true;
        s->import_cancel = std::stop_source{};
        const auto stop = s->import_cancel.get_token();
        trace_event({{"event", "attachment_started"}});
        redraw();
        worker_.post([this, ptr, s, note, version, body, first, last, type, bytes, stop]() mutable {
            std::string insertion, error;
            bool cancelled = false;
            auto last_progress = Clock::now();
            auto progress = [this, s, stop, last_progress](std::uint64_t copied,
                                                           std::uint64_t total) mutable {
                if (Clock::now() - last_progress < 100ms)
                    return;
                last_progress = Clock::now();
                const auto percent = total ? static_cast<unsigned>(100.L * copied / total) : 0;
                loop_.post([this, s, stop, percent] {
                    if (!s->importing || stop.stop_requested())
                        return;
                    for (auto& view : views_)
                        if (view->session == s)
                            view->status = "Importing attachment… " + std::to_string(percent) + "%";
                    redraw();
                });
            };
            try {
                if (stop.stop_requested())
                    throw CancelledError{};
                if (note.path.empty())
                    note = library_.create_note(note.notebook, note.title, body, note.section,
                                                note.parent_id, note.automatic_title);
                if (type == "text/uri-list") {
                    std::istringstream lines(bytes);
                    std::string uri;
                    while (std::getline(lines, uri)) {
                        if (!uri.empty() && uri.back() == '\r')
                            uri.pop_back();
                        if (uri.empty() || uri[0] == '#')
                            continue;
                        if (!uri.starts_with("file:///"))
                            throw std::runtime_error("Only local files can be imported");
                        const fs::path path = decode_uri(uri.substr(7));
                        const auto relative =
                            library_.import_attachment(note, path, stop, progress);
                        auto name = path.filename().string();
                        if (!Document::valid_utf8(name))
                            name = "Attachment";
                        for (auto& c : name)
                            if (c == '[' || c == ']' || c == '\n' || c == '\r')
                                c = '_';
                        const auto extension = lower(path.extension().string());
                        const bool image =
                            extension == ".png" || extension == ".jpg" || extension == ".jpeg";
                        insertion += (image ? "![" : "[") + name + "](" + relative + ")\n";
                    }
                } else {
                    const auto relative = library_.import_bytes(
                        note, type == "image/png" ? "pasted-image.png" : "pasted-image.jpg", bytes,
                        stop, progress);
                    insertion = "![Pasted image](" + relative + ")\n";
                }
            } catch (const CancelledError&) {
                cancelled = true;
            } catch (const std::exception& e) {
                error = e.what();
            }
            loop_.post([this, ptr, s, note, version, first, last, insertion, error, cancelled] {
                s->saving = false;
                s->operation = false;
                s->importing = false;
                trace_event({{"event", cancelled       ? "attachment_cancelled"
                                       : error.empty() ? "attachment_imported"
                                                       : "attachment_failed"}});
                if (s->note.path.empty() && !note.path.empty()) {
                    s->note = note;
                    s->saved = version;
                    remember_session(s);
                }
                if (!insertion.empty()) {
                    // Selection is captured at paste time; switching windows cannot redirect the
                    // paste.
                    if (s->document->version() == version)
                        s->document->replace(first, last - first, insertion);
                    else
                        s->document->insert(s->document->size(), insertion);
                    if (live(ptr) && ptr->session == s) {
                        ptr->editor->select(s->document->edit_caret(), s->document->edit_caret());
                        if (ptr->preview && ptr->editing_formatted)
                            ptr->formatted->select_source(s->document->edit_caret(),
                                                          s->document->edit_caret());
                    }
                    edited(s);
                    save(s, "attachment");
                } else if (s->dirty() || s->save_again) {
                    s->save_again = false;
                    save(s, "autosave");
                }
                if (live(ptr) && ptr->session == s)
                    ptr->status =
                        cancelled       ? (insertion.empty() ? "Import cancelled"
                                                             : "Import cancelled; completed files kept")
                        : error.empty() ? ""
                                        : "Import failed: " + error;
                if (!error.empty())
                    for (auto& view : views_)
                        if (view->session == s)
                            view->closing = false;
                refresh();
                flush_close();
                redraw();
            });
        });
    }

    void release_language_server(View& v) {
        v.tool_cancel.request_stop();
        ++v.tool_generation;
        if (v.diagnostics_timer) {
            loop_.remove(v.diagnostics_timer);
            v.diagnostics_timer = 0;
        }
        auto previous = std::move(v.server_state);
        v.server_state = std::make_shared<LanguageServerState>();
        tool_worker_.post([previous = std::move(previous)] { previous->session.reset(); });
    }

    void schedule_diagnostics(View& v) {
        if (v.diagnostics_timer) {
            loop_.remove(v.diagnostics_timer);
            v.diagnostics_timer = 0;
        }
        if (!v.continuous || !v.session)
            return;
        auto* ptr = &v;
        auto s = v.session;
        const auto version = s->document->version();
        v.diagnostics_timer = loop_.add_timer(750ms, 0ms, [this, ptr, s, version] {
            if (!live(ptr) || ptr->session != s)
                return;
            ptr->diagnostics_timer = 0;
            if (ptr->continuous && s->document->version() == version &&
                (!language_for_path(s->note.path).empty() ||
                 (markdown_path(s->note.path) &&
                  code_fence_at(s->document->text(), ptr->editor->cursor))))
                tool(*ptr, false, true);
        });
    }

    void cancel_format(const std::shared_ptr<Session>& s) {
        if (!s)
            return;
        if (s->format_timer)
            loop_.remove(s->format_timer);
        s->format_timer = 0;
        s->format_deferred = false;
        s->format_cancel.request_stop();
        ++s->format_generation;
    }

    bool format_ready(const std::shared_ptr<Session>& s) const {
        if (!s || s->operation || s->deleted || s->conflict || s->importing)
            return false;
        bool attached = false;
        for (const auto& v : views_)
            if (v->session == s && !v->closing) {
                attached = true;
                if (v->editor->composing() || v->editor->dragging() ||
                    (v->preview && v->editing_formatted &&
                     (v->formatted->editor.composing() || v->formatted->editor.dragging())))
                    return false;
            }
        return attached;
    }

    void schedule_format(const std::shared_ptr<Session>& s) {
        if (!format_as_you_type_ || s->suppress_format)
            return;
        if (s->format_timer)
            loop_.remove(s->format_timer);
        s->format_deferred = false;
        s->format_timer = loop_.add_timer(1000ms, 0ms, [this, s] {
            s->format_timer = 0;
            if (format_as_you_type_) {
                if (format_ready(s))
                    format_document(s, nullptr);
                else
                    s->format_deferred = true;
            }
        });
    }

    void apply_format(const std::shared_ptr<Session>& s, const std::string& source,
                      const FormatPageResult& result, bool automatic) {
        if (result.formatted == source)
            return;
        // Store a single minimal replacement, so all blocks undo together without
        // recording another full copy of an otherwise unchanged journal page.
        std::size_t begin = 0, old_end = source.size(), new_end = result.formatted.size();
        while (begin < old_end && begin < new_end && source[begin] == result.formatted[begin])
            ++begin;
        while (begin && begin < source.size() &&
               (static_cast<unsigned char>(source[begin]) & 0xc0) == 0x80)
            --begin;
        while (old_end > begin && new_end > begin &&
               source[old_end - 1] == result.formatted[new_end - 1]) {
            --old_end;
            --new_end;
        }
        while (old_end < source.size() &&
               (static_cast<unsigned char>(source[old_end]) & 0xc0) == 0x80) {
            ++old_end;
            ++new_end;
        }
        for (auto& v : views_) {
            if (auto it = v->positions.find(s.get()); it != v->positions.end()) {
                it->second.cursor = mapped_offset(source, result.replacements, it->second.cursor);
                it->second.anchor = mapped_offset(source, result.replacements, it->second.anchor);
            }
            if (v->session == s) {
                v->editor->cursor = mapped_offset(source, result.replacements, v->editor->cursor);
                v->editor->anchor = mapped_offset(source, result.replacements, v->editor->anchor);
            }
        }
        s->document->break_undo_group();
        s->document->replace(begin, old_end - begin,
                             result.formatted.substr(begin, new_end - begin), false);
        s->document->break_undo_group();
        s->suppress_format = true;
        edited(s);
        s->suppress_format = false;
        for (auto& v : views_)
            if (v->session == s) {
                v->editor->normalize_selection();
                v->editor->ensure_visible();
            }
        trace_event({{"event", "format_applied"},
                     {"automatic", automatic},
                     {"changed_blocks", result.changed_blocks}});
        save(s, automatic ? "autoformat" : "format");
        seat_.update_text_input();
        redraw();
    }

    // A null requesting view denotes an automatic, session-wide job. Main and
    // scratch windows share the same debounce, cancellation and version checks.
    void format_document(const std::shared_ptr<Session>& s, View* requester) {
        const bool automatic = requester == nullptr;
        if (!format_ready(s)) {
            if (requester) {
                requester->status =
                    "Finish the current edit or document operation before formatting";
                redraw();
            }
            return;
        }
        cancel_format(s);
        s->format_cancel = std::stop_source{};
        const auto stop = s->format_cancel.get_token();
        const auto generation = s->format_generation;
        const auto version = s->document->version();
        const auto source = s->document->text();
        const auto path = s->note.path;
        const auto root = library_.root();
        std::uint64_t view_generation = 0;
        if (requester) {
            requester->tool_cancel.request_stop();
            view_generation = ++requester->tool_generation;
            requester->status = "Formatting code blocks…";
            requester->panel_title = "Format page";
            requester->panel_lines.clear();
            requester->panel_actions.clear();
            requester->apply_pending = {};
            requester->pending_preview.clear();
            requester->panel_scroll = 0;
            redraw();
        }
        tool_worker_.post([this, s, requester, automatic, stop, generation, version, source, path,
                           root, view_generation] {
            FormatPageResult result;
            try {
                if (stop.stop_requested())
                    return;
                const auto adapters = load_tool_options(root / ".notaker" / "tools.json", root);
                result = format_page(source, language_for_path(path), markdown_path(path), adapters,
                                     stop);
            } catch (const std::exception& error) {
                result.formatted = source;
                result.issues.push_back({{}, error.what(), 1});
            }
            loop_.post([this, s, requester, automatic, stop, generation, version, source,
                        view_generation, result = std::move(result)] {
                if (stop.stop_requested() || result.cancelled ||
                    s->format_generation != generation || s->document->version() != version ||
                    !format_ready(s) || (automatic && !format_as_you_type_) ||
                    (requester && (!live(requester) || requester->session != s ||
                                   requester->tool_generation != view_generation))) {
                    if (automatic && format_as_you_type_ && !stop.stop_requested() &&
                        s->format_generation == generation && s->document->version() == version)
                        s->format_deferred = true;
                    trace_event({{"event", "format_stale"}, {"automatic", automatic}});
                    return;
                }
                const auto summary =
                    std::to_string(result.changed_blocks) + " code block(s) changed" +
                    (result.issues.empty()
                         ? std::string{}
                         : "; " + std::to_string(result.issues.size()) + " skipped or failed");
                if (automatic) {
                    apply_format(s, source, result, true);
                    for (auto& v : views_)
                        if (v->session == s)
                            v->status = result.issues.empty() ? "Autoformat: " + summary
                                                              : "Autoformat: " + summary + " — " +
                                                                    result.issues.front().message;
                    redraw();
                    return;
                }
                requester->status = summary;
                for (const auto& issue : result.issues)
                    requester->panel_lines.push_back(
                        "Line " + std::to_string(issue.line) +
                        (issue.language.empty() ? "" : " (" + issue.language + ")") + ": " +
                        issue.message);
                if (result.replacements.empty())
                    requester->panel_lines.push_back(
                        result.formatted_blocks ? "Already formatted. No changes."
                        : !result.issues.empty()
                            ? "No formatting changes available; see errors above."
                            : "No code blocks to format. Use a labelled code fence or a source "
                              "file.");
                else {
                    // Preview only changed blocks, with a bounded display for large notes.
                    constexpr std::size_t preview_limit = 2000;
                    auto preview = [&](const std::string& text, const char* prefix) {
                        std::istringstream lines(text);
                        std::string line;
                        while (requester->panel_lines.size() < preview_limit &&
                               std::getline(lines, line))
                            requester->panel_lines.push_back(prefix + line);
                    };
                    for (const auto& edit : result.replacements) {
                        preview(source.substr(edit.begin, edit.end - edit.begin), "− ");
                        preview(edit.text, "+ ");
                    }
                    if (requester->panel_lines.size() >= preview_limit)
                        requester->panel_lines.push_back(
                            "Preview truncated; Apply formats all changed blocks.");
                    requester->apply_pending = [this, s, requester, version, generation,
                                                view_generation, source, result] {
                        if (!live(requester) || requester->session != s)
                            return;
                        if (!format_ready(s) || s->document->version() != version ||
                            s->format_generation != generation ||
                            requester->tool_generation != view_generation) {
                            requester->status = "Document changed; run Format again";
                            requester->apply_pending = {};
                            redraw();
                            return;
                        }
                        apply_format(s, source, result, false);
                        requester->apply_pending = {};
                        requester->panel_lines.clear();
                        requester->pending_preview.clear();
                        redraw();
                    };
                }
                trace_event({{"event", "format_preview"},
                             {"automatic", false},
                             {"changed_blocks", result.changed_blocks},
                             {"skipped_blocks", result.skipped_blocks}});
                redraw();
            });
        });
    }

    void tool(View& v, bool format, bool lsp = false) {
        if (format && !lsp) {
            format_document(v.session, &v);
            return;
        }
        if (v.session && v.session->operation) {
            v.status = "Finishing document operation…";
            redraw();
            return;
        }
        auto* ptr = &v;
        auto s = v.session;
        auto source = s->document->text();
        auto version = s->document->version();
        std::string language = language_for_path(s->note.path), code = source;
        auto fence = markdown_path(s->note.path) ? code_fence_at(source, v.editor->cursor)
                                                 : std::optional<CodeFence>{};
        if (fence) {
            language = fence->language;
            code = fence_text(source, *fence);
        }
        if (fence && canonical_language(fence->language) == "task") {
            v.status = "Task metadata is edited through Tasks or Markdown source";
            redraw();
            return;
        }
        if (language.empty()) {
            v.status = "Place the cursor inside a labelled code fence, or open a source file";
            redraw();
            return;
        }
        v.tool_cancel.request_stop();
        v.tool_cancel = std::stop_source{};
        auto stop = v.tool_cancel.get_token();
        const auto generation = ++v.tool_generation;
        v.status = format ? "Formatting…" : "Checking…";
        v.panel_title = "Code tools";
        v.panel_lines.clear();
        v.panel_actions.clear();
        v.panel_scroll = 0;
        v.apply_pending = {};
        v.pending_preview.clear();
        redraw();
        auto server_state = v.server_state;
        auto config_path = library_.root() / ".notaker" / "tools.json";
        auto note_path = s->note.path;
        auto library_root = library_.root();
        tool_worker_.post([this, ptr, s, source, version, fence, language, code, format, lsp, stop,
                           generation, config_path, note_path, library_root, server_state] {
            ToolResult result;
            try {
                auto adapters = load_tool_options(config_path, library_root);
                LspOptions server;
                server.timeout = adapters.timeout;
                const auto server_language = canonical_language(language);
                bool server_configured = server_language == "cpp" || server_language == "c" ||
                                         server_language == "python";
                server.argv = (server_language == "python")
                                  ? std::vector<std::string>{adapters.ruff, "server"}
                                  : std::vector<std::string>{"clangd"};
                server.working_directory = fence ? library_root : note_path.parent_path();
                if (!fence)
                    server.document_path = note_path;
                else
                    server.document_path = server.working_directory /
                                           ("notaker-snippet-" + std::to_string(fence->open_begin) +
                                            language_extension(server_language));
                if (fs::exists(config_path)) {
                    if (fs::file_size(config_path) > 64 * 1024)
                        throw std::runtime_error("tools.json exceeds 64 KiB");
                    auto config = nlohmann::json::parse(read_file(config_path));
                    if (!config.is_object())
                        throw std::runtime_error("tools.json must contain an object");
                    auto valid_arg = [](const std::string& arg) {
                        return !arg.empty() && arg.size() <= 8192 &&
                               arg.find('\0') == std::string::npos;
                    };
                    auto servers = config.value("servers", nlohmann::json::object());
                    auto name = server_language == "c" ? "cpp" : server_language;
                    if (servers.contains(name)) {
                        server_configured = true;
                        const auto& selected = servers.at(name);
                        server.argv = selected.at("command").get<std::vector<std::string>>();
                        if (server.argv.empty() || server.argv.size() > 32 ||
                            !std::all_of(server.argv.begin(), server.argv.end(), valid_arg))
                            throw std::runtime_error(
                                "Server command must be a nonempty array of valid arguments");
                        if (selected.contains("working_directory")) {
                            server.working_directory =
                                selected.at("working_directory").get<std::string>();
                            if (server.working_directory.is_relative())
                                server.working_directory = library_root / server.working_directory;
                        }
                        if (fence)
                            server.document_path =
                                server.working_directory / server.document_path.filename();
                    }
                }
                if (stop.stop_requested())
                    return;
                if (lsp) {
                    if (!server_configured)
                        throw std::runtime_error("Configure a language server for " + language +
                                                 " in .notaker/tools.json");
                    const auto key =
                        nlohmann::json{{"language", server_language},
                                       {"command", server.argv},
                                       {"directory", server.working_directory.string()},
                                       {"path", server.document_path.string()},
                                       {"timeout", server.timeout.count()}}
                            .dump();
                    if (!server_state->session || server_state->key != key) {
                        server_state->session =
                            std::make_shared<LanguageServerSession>(server_language, server);
                        server_state->key = key;
                    }
                    result = format ? server_state->session->format(code, version, stop)
                                    : server_state->session->check(code, version, stop);
                } else
                    result = format ? format_code(language, code, adapters, stop)
                                    : check_code(language, code, adapters, stop);
            } catch (const std::exception& e) {
                result.message = e.what();
            }
            loop_.post([this, ptr, s, source, version, fence, result = std::move(result), format,
                        generation, stop]() mutable {
                if (!live(ptr) || ptr->session != s || ptr->tool_generation != generation ||
                    stop.stop_requested())
                    return;
                if (s->document->version() != version) {
                    ptr->status = "Tool result discarded because the document changed";
                    redraw();
                    return;
                }
                ptr->status =
                    (result.tool.empty() ? std::string{} : result.tool + ": ") + result.message;
                ptr->panel_title = (result.tool.empty() ? "Code tools" : result.tool) +
                                   (format ? " — formatting preview" : " — diagnostics");
                ptr->panel_lines.clear();
                ptr->panel_actions.clear();
                ptr->panel_scroll = 0;
                s->diagnostics.clear();
                for (auto d : result.diagnostics) {
                    if (fence) {
                        d.begin = fence_source_offset(source, *fence, d.begin);
                        d.end = fence_source_offset(source, *fence, d.end);
                    }
                    s->diagnostics.push_back(d);
                    ptr->panel_lines.push_back(std::to_string(s->document->line_at(d.begin) + 1) +
                                               ": " + d.code + " " + d.message);
                    ptr->panel_actions.push_back([this, ptr, s, version, d] {
                        if (ptr->session != s || s->document->version() != version)
                            return;
                        ptr->preview = false;
                        ptr->editor->select(d.begin, d.end);
                        redraw();
                    });
                }
                for (auto& view : views_)
                    if (view->session == s)
                        view->editor->diagnostics = s->diagnostics;
                if (format && result.success) {
                    std::string before =
                        fence ? source.substr(fence->content_begin,
                                              fence->content_end - fence->content_begin)
                              : source;
                    std::string after =
                        fence ? fence_replacement(*fence, result.formatted) : result.formatted;
                    if (before == after)
                        ptr->panel_lines.push_back("Already formatted. No changes.");
                    else {
                        ptr->pending_preview = after;
                        std::istringstream old(before), fresh(after);
                        std::string line;
                        while (std::getline(old, line))
                            ptr->panel_lines.push_back("− " + line);
                        while (std::getline(fresh, line))
                            ptr->panel_lines.push_back("+ " + line);
                        ptr->apply_pending = [this, ptr, s, version, fence, after, generation] {
                            if (s->operation || ptr->session != s ||
                                ptr->tool_generation != generation ||
                                s->document->version() != version) {
                                ptr->status = "Document changed; run Format again";
                                ptr->apply_pending = {};
                                return;
                            }
                            const auto start = fence ? fence->content_begin : 0;
                            const auto length = fence ? fence->content_end - fence->content_begin
                                                      : s->document->size();
                            ptr->editor->select(start, start + length);
                            ptr->editor->insert(after);
                            ptr->apply_pending = {};
                            ptr->panel_lines.clear();
                            ptr->pending_preview.clear();
                            save(s, "format");
                            redraw();
                        };
                    }
                }
                if (ptr->panel_lines.empty())
                    ptr->panel_lines.push_back(result.success ? "No issues reported."
                                                              : result.message);
                redraw();
            });
        });
    }

    void reload(View& v) {
        auto* ptr = &v;
        const auto s = v.session;
        if (!s || s->note.path.empty() || s->saving || s->operation)
            return;
        auto before = s->note;
        before.title = s->title();
        const auto version = s->document->version();
        const auto body = s->document->text();
        const bool preserve = s->dirty();
        s->operation = true;
        worker_.post([this, ptr, s, before, version, body, preserve] {
            try {
                fs::path recovered;
                const bool missing = !fs::exists(before.path);
                if (preserve || missing)
                    recovered = library_.preserve_recovery(before, body);
                if (missing) {
                    loop_.post([this, s, version, recovered] {
                        s->operation = false;
                        if (s->document->version() != version) {
                            s->status = "Document changed while reloading; current edits retained";
                            redraw();
                            return;
                        }
                        s->deleted = true;
                        s->saved = version;
                        s->conflict = false;
                        for (auto it = sessions_.begin(); it != sessions_.end();)
                            if (it->second == s)
                                it = sessions_.erase(it);
                            else
                                ++it;
                        for (auto& view : views_)
                            if (view->session == s) {
                                attach(*view, blank(view->notebook, view->section));
                                view->status = "Removed entry closed; local copy preserved at " +
                                               recovered.string();
                            }
                        refresh();
                        flush_close();
                        redraw();
                    });
                    return;
                }
                const auto note = library_.load(before.path);
                loop_.post([this, ptr, s, note, version, recovered] {
                    s->operation = false;
                    if (s->document->version() != version) {
                        s->status = "Document changed while reloading; current edits retained";
                        redraw();
                        return;
                    }
                    s->note = note;
                    s->document->reset(note.body);
                    task_index_dirty_ = true;
                    s->saved = s->document->version();
                    s->conflict = false;
                    s->dirty_since = false;
                    s->save_again = false;
                    s->pending_reason.clear();
                    s->pending_title.reset();
                    s->status = recovered.empty() ? "Reloaded"
                                                  : "Reloaded; previous local edits preserved at " +
                                                        recovered.string();
                    for (auto& view : views_)
                        if (view->session == s) {
                            view->status.clear();
                            view->editor->cursor = view->editor->anchor = 0;
                            view->preview_version = ~std::uint64_t{0};
                            view->apply_pending = {};
                        }
                    refresh();
                    flush_close();
                    redraw();
                });
            } catch (const std::exception& e) {
                const auto error = std::string(e.what());
                loop_.post([this, ptr, s, error] { operation_error(ptr, s, error); });
            }
        });
    }

    void index_tasks() {
        if (!task_index_dirty_)
            return;
        task_index_dirty_ = false;
        task_records_.clear();
        task_entries_.clear();
        task_errors_.clear();
        task_invalid_ids_.clear();
        std::set<std::string> open_paths;
        auto add = [&](const Note& note, const std::string& body,
                       std::shared_ptr<Session> session) {
            if (!markdown_path(note.path))
                return;
            auto parsed = parse_tasks(body);
            for (auto& diagnostic : parsed.diagnostics) {
                task_errors_.push_back(note.title + ": " + diagnostic.message);
                if (!diagnostic.task_id.empty())
                    task_invalid_ids_.insert(diagnostic.task_id);
            }
            for (auto& block : parsed.blocks)
                task_records_.push_back({std::move(block), note, session});
        };
        std::set<const Session*> seen;
        for (const auto& [key, session] : sessions_) {
            if (!seen.insert(session.get()).second)
                continue;
            if (!session->note.path.empty())
                open_paths.insert(session->note.path.string());
            if (!session->deleted && !session->external_missing)
                add(session->note, session->document->text(), session);
        }
        for (const auto& note : notes_)
            if (!open_paths.contains(note.path.string()))
                add(note, note.body, {});
        std::vector<Task> tasks;
        for (const auto& record : task_records_)
            tasks.push_back(record.block.task);
        auto diagnostics = validate_tasks(tasks);
        for (const auto& diagnostic : diagnostics)
            task_errors_.push_back(diagnostic.message + " [" + diagnostic.task_id + "]");
        std::map<std::string, const Task*> by_id;
        std::map<std::string, std::vector<std::string>> warnings;
        for (const auto& task : tasks)
            by_id[task.id] = &task;
        for (const auto& diagnostic : diagnostics)
            warnings[diagnostic.task_id].push_back(diagnostic.message);
        for (const auto& record : task_records_) {
            const auto& task = record.block.task;
            bool blocked = !warnings[task.id].empty() || task_invalid_ids_.contains(task.id);
            for (const auto& dependency : task.depends_on) {
                auto it = by_id.find(dependency);
                if (it == by_id.end() || !it->second->done ||
                    task_invalid_ids_.contains(dependency))
                    blocked = true;
            }
            task_entries_.push_back({task, record.note.id, record.note.title, !task.done && blocked,
                                     warnings[task.id]});
        }
    }

    std::optional<TaskRecord> task_record(View& v, const std::string& id) {
        index_tasks();
        if (task_invalid_ids_.contains(id)) {
            v.status = "A malformed task uses this ID. Resolve its source issue before editing.";
            return {};
        }
        std::optional<TaskRecord> result;
        for (const auto& record : task_records_)
            if (record.block.task.id == id) {
                if (result) {
                    v.status =
                        "Duplicate task ID: edit the Markdown to give each task a unique ID.";
                    return {};
                }
                result = record;
            }
        if (!result)
            v.status = "Task no longer exists. The task list has been refreshed.";
        return result;
    }

    std::shared_ptr<Session> task_session(const TaskRecord& record) {
        if (record.session)
            return record.session;
        auto key = record.note.path.string();
        if (auto it = sessions_.find(key); it != sessions_.end())
            return it->second;
        auto session = std::make_shared<Session>();
        session->note = record.note;
        session->document = std::make_shared<Document>(record.note.body);
        session->saved = session->document->version();
        sessions_[key] = session;
        return session;
    }

    bool task_writable(View& v, const std::shared_ptr<Session>& s) {
        if (s->conflict || s->operation || s->deleted || s->external_missing || s->importing) {
            v.status =
                "Task note cannot be changed. Open its source to resolve the pending operation or "
                "conflict.";
            return false;
        }
        return true;
    }

    void task_replace(const std::shared_ptr<Session>& s, std::size_t begin, std::size_t end,
                      const std::string& replacement) {
        auto map = [&](std::size_t offset) {
            if (offset <= begin)
                return offset;
            if (offset < end)
                return begin + replacement.size();
            return offset - (end - begin) + replacement.size();
        };
        for (auto& view : views_) {
            if (auto it = view->positions.find(s.get()); it != view->positions.end()) {
                it->second.cursor = map(it->second.cursor);
                it->second.anchor = map(it->second.anchor);
            }
            if (view->session == s) {
                view->editor->cursor = map(view->editor->cursor);
                view->editor->anchor = map(view->editor->anchor);
            }
        }
        cancel_format(s);
        s->document->break_undo_group();
        s->document->replace(begin, end - begin, replacement);
        s->document->break_undo_group();
        s->suppress_format = true;
        edited(s);
        s->suppress_format = false;
        for (auto& view : views_)
            if (view->session == s)
                view->editor->normalize_selection();
        save(s, "task edit");
        seat_.update_text_input();
    }

    void record_task_change(View& v, TaskUndoChange change) {
        if (change.before == change.after)
            return;
        // Fingerprints guard surrounding Markdown context, including an empty insertion span.
        auto source = change.session->document->text();
        change.after_size = source.size();
        change.after_hash = std::hash<std::string>{}(source);
        source.replace(change.begin, change.after.size(), change.before);
        change.before_size = source.size();
        change.before_hash = std::hash<std::string>{}(source);
        v.task_redo.clear();
        if (v.collecting_task_batch)
            v.task_batch.push_back(std::move(change));
        else {
            v.task_undo.push_back({std::move(change)});
            if (v.task_undo.size() > 100)
                v.task_undo.erase(v.task_undo.begin());
        }
    }

    void finish_task_batch(View& v) {
        v.collecting_task_batch = false;
        if (!v.task_batch.empty()) {
            v.task_undo.push_back(std::move(v.task_batch));
            v.task_batch.clear();
            if (v.task_undo.size() > 100)
                v.task_undo.erase(v.task_undo.begin());
        }
    }

    void undo_task_change(View& v, bool redo) {
        auto& from = redo ? v.task_redo : v.task_undo;
        auto& to = redo ? v.task_undo : v.task_redo;
        if (from.empty()) {
            v.status = redo ? "No task change to redo." : "No task change to undo.";
            return;
        }
        const auto& group = from.back();
        // Preflight the entire operation, including sequential edits within one note.
        std::map<Session*, std::string> sources;
        for (const auto& change : group) {
            if (!task_writable(v, change.session))
                return;
            sources.try_emplace(change.session.get(), change.session->document->text());
        }
        auto check = [&](const TaskUndoChange& change) {
            auto& source = sources.at(change.session.get());
            const auto& expected = redo ? change.before : change.after;
            const auto& replacement = redo ? change.after : change.before;
            if (source.size() != (redo ? change.before_size : change.after_size) ||
                std::hash<std::string>{}(source) != (redo ? change.before_hash : change.after_hash))
                return false;
            if (change.begin > source.size() || expected.size() > source.size() - change.begin ||
                source.compare(change.begin, expected.size(), expected) != 0)
                return false;
            source.replace(change.begin, expected.size(), replacement);
            return true;
        };
        bool valid = true;
        if (redo) {
            for (const auto& change : group)
                if (!check(change)) {
                    valid = false;
                    break;
                }
        } else {
            for (auto it = group.rbegin(); it != group.rend(); ++it)
                if (!check(*it)) {
                    valid = false;
                    break;
                }
        }
        if (!valid) {
            v.status = "Task source changed. Use source-note undo/history to review this edit.";
            return;
        }
        auto apply = [&](const TaskUndoChange& change) {
            const auto& expected = redo ? change.before : change.after;
            const auto& replacement = redo ? change.after : change.before;
            task_replace(change.session, change.begin, change.begin + expected.size(), replacement);
            v.task_undo_session = change.session;
        };
        if (redo)
            for (const auto& change : group)
                apply(change);
        else
            for (auto it = group.rbegin(); it != group.rend(); ++it)
                apply(*it);
        to.push_back(std::move(from.back()));
        from.pop_back();
        v.status = redo ? "Task change redone." : "Task change undone.";
    }

    bool change_task(View& v, const TaskRecord& record, const Task& replacement) {
        auto s = task_session(record);
        if (!task_writable(v, s))
            return false;
        const auto source = s->document->text();
        auto result = update_task(source, record.block, replacement);
        if (!result) {
            v.status = result.error;
            task_index_dirty_ = true;
            return false;
        }
        // A task edit only changes its fenced block; preserve everything outside it.
        const auto suffix = source.size() - record.block.end;
        auto block = result.source.substr(record.block.begin,
                                          result.source.size() - suffix - record.block.begin);
        if (block == record.block.original)
            return true;
        task_replace(s, record.block.begin, record.block.end, block);
        record_task_change(v, {s, record.block.begin, record.block.original, std::move(block)});
        v.task_undo_session = s;
        trace_event({{"event", "task_updated"},
                     {"id", replacement.id},
                     {"order", replacement.order},
                     {"done", replacement.done},
                     {"target", replacement.target.value_or("")}});
        v.status = "Task updated · " + s->note.title;
        return true;
    }

    void show_tasks(View& v, bool calendar) {
        close_menu(v);
        v.showing_tasks = true;
        v.task_view.calendar = calendar;
        v.task_view.scroll = 0;
        v.task_view.drag_id.clear();
        v.help = false;
        v.panel_lines.clear();
        v.apply_pending = {};
        v.status = "Priority is independent of target date. Drag the grip to reorder.";
        index_tasks();
        std::vector<Task> tasks;
        for (const auto& entry : task_entries_)
            tasks.push_back(entry.task);
        std::vector<std::string> ids;
        for (const auto& task : ordered_tasks(tasks))
            ids.push_back(task.id);
        trace_event({{"event", "task_view_opened"}, {"calendar", calendar}, {"ordered_ids", ids}});
        seat_.update_text_input();
        redraw();
    }

    void initialize_task_form(View& v) {
        auto* ptr = &v;
        const auto generation = ++v.task_form_generation;
        initialize_task_form_fields(v.task_form->fields, v.task_form->task);
        auto& editor = *v.task_form->fields.description_editor;
        editor.can_edit = [this, ptr, generation] {
            return live(ptr) && ptr->task_form && ptr->task_form_generation == generation;
        };
        editor.changed = [this, ptr, generation] {
            if (live(ptr) && ptr->task_form && ptr->task_form_generation == generation) {
                ptr->task_form->error.clear();
                seat_.update_text_input();
                redraw();
            }
        };
        editor.copy_text = [this](std::string text) {
            clipboard_.offer({{"text/plain;charset=utf-8", text}, {"text/plain", text}},
                             seat_.input_serial());
        };
        editor.paste_text = [this, ptr, generation] {
            if (live(ptr) && ptr->task_form && ptr->task_form_generation == generation) {
                ptr->task_form->fields.description_focused = true;
                paste(*ptr);
            }
        };
    }

    void edit_task_field(View& v, bool date) {
        if (!v.task_form)
            return;
        if (date) {
            open_task_date_picker(v.task_form->fields, v.task_form->task);
            seat_.update_text_input();
            redraw();
            return;
        }
        auto* ptr = &v;
        const auto id = v.task_form->task.id;
        if (v.task_form->fields.description_editor->composing())
            v.task_form->fields.description_editor->key(
                {.text = {}, .input_edit = ui::TextInputEdit{}});
        v.task_form->fields.description_focused = false;
        prompt(v, "Task title", v.task_form->task.title, [this, ptr, id](std::string value) {
            if (!live(ptr) || !ptr->task_form || ptr->task_form->task.id != id)
                return;
            auto& form = *ptr->task_form;
            form.task.title = std::move(value);
            form.error.clear();
        });
    }

    void new_task(View& v, std::optional<std::pair<std::size_t, std::size_t>> trigger = {}) {
        if (!v.session || !markdown_path(v.session->note.path)) {
            v.status = "Create tasks in a Markdown note.";
            return;
        }
        if (!task_writable(v, v.session))
            return;
        if (!trigger) {
            auto probe = v.session->document->text() + "\n::task";
            if (!task_trigger_at(probe, probe.size())) {
                v.status = "Close the current code fence before appending a task.";
                return;
            }
        }
        index_tasks();
        TaskForm form;
        form.session = v.session;
        form.version = v.session->document->version();
        form.begin = trigger ? trigger->first : v.session->document->size();
        form.end = trigger ? trigger->second : form.begin;
        form.task.id = Library::new_id();
        form.task.target = task_today();
        // Append at the end of the priority queue, irrespective of dates.
        std::int64_t last = 0;
        for (const auto& entry : task_entries_)
            last = std::max(last, entry.task.order);
        form.task.order =
            last <= std::numeric_limits<std::int64_t>::max() - 1024 ? last + 1024 : last;
        v.task_form = std::move(form);
        initialize_task_form(v);
        v.help = false;
        trace_event({{"event", "task_form_opened"}, {"new", true}});
        edit_task_field(v, false);
    }

    void save_task_form(View& v) {
        if (!v.task_form)
            return;
        auto& form = *v.task_form;
        if (form.fields.description_editor->composing()) {
            form.error = "Finish composing text before saving the task.";
            return;
        }
        form.task.description = form.fields.description->text();
        if (form.task.title.find_first_not_of(" \t\r\n") == std::string::npos) {
            form.error = "Give the task a title.";
            return;
        }
        if (!task_writable(v, form.session)) {
            form.error = v.status;
            return;
        }
        if (form.session->document->version() != form.version) {
            form.error = "The source note changed. Cancel and reopen this task before saving.";
            return;
        }
        index_tasks();
        if (form.original) {
            auto current = task_record(v, form.task.id);
            if (!current || task_session(*current) != form.session ||
                current->block.begin != form.original->begin ||
                current->block.original != form.original->original) {
                form.error =
                    "Task identity or source changed. Cancel, resolve task issues and reopen.";
                return;
            }
        }
        std::vector<Task> tasks;
        for (const auto& record : task_records_)
            if (!form.original || record.block.task.id != form.task.id)
                tasks.push_back(record.block.task);
        tasks.push_back(form.task);
        for (const auto& dependency : form.task.depends_on) {
            if (task_invalid_ids_.contains(dependency)) {
                form.error = "A prerequisite has malformed source. Resolve its task issue first.";
                return;
            }
        }
        for (const auto& diagnostic : validate_tasks(tasks)) {
            if (diagnostic.task_id == form.task.id) {
                form.error = diagnostic.message;
                return;
            }
        }
        if (form.original) {
            TaskRecord record{*form.original, form.session->note, form.session};
            if (!change_task(v, record, form.task)) {
                form.error = v.status;
                return;
            }
        } else {
            auto source = form.session->document->text();
            auto block = task_block(form.task);
            if (form.begin && source[form.begin - 1] != '\n')
                block.insert(0, "\n");
            if (form.session->note.path.empty() && form.session->note.title == "Untitled" &&
                (source.empty() || source == "::task" || source == "::Task::")) {
                form.session->note.title = form.task.title;
                form.session->note.automatic_title = false;
            }
            task_replace(form.session, form.begin, form.end, block);
            record_task_change(v, {form.session, form.begin,
                                   source.substr(form.begin, form.end - form.begin), block});
            v.task_undo_session = form.session;
            trace_event({{"event", "task_created"},
                         {"id", form.task.id},
                         {"order", form.task.order},
                         {"target", form.task.target.value_or("")}});
            v.status = "Task created · " + form.session->note.title;
        }
        v.task_form.reset();
        seat_.update_text_input();
        redraw();
    }

    void task_action(View& v, TaskViewAction action) {
        if (action.kind == TaskViewActionKind::SelectSource) {
            index_tasks();
            for (const auto& candidate : task_records_) {
                if (candidate.block.task.id != action.task_id ||
                    (!action.value.empty() && candidate.note.id != action.value))
                    continue;
                const auto record = candidate;
                v.notebook = record.note.notebook;
                attach(v, task_session(record));
                v.preview = false;
                v.editor->select(record.block.begin, record.block.end);
                v.editor->ensure_visible();
                seat_.update_text_input();
                redraw();
                return;
            }
            v.status = "Task source is no longer available.";
            return;
        }
        auto found = task_record(v, action.task_id);
        if (!found)
            return;
        auto record = *found;
        auto task = record.block.task;
        if (action.kind == TaskViewActionKind::Edit) {
            auto s = task_session(record);
            if (!task_writable(v, s))
                return;
            v.task_form = TaskForm{task, s, record.block, s->document->version(), 0, 0, {}, {}};
            initialize_task_form(v);
            trace_event({{"event", "task_form_opened"}, {"new", false}, {"id", task.id}});
        } else if (action.kind == TaskViewActionKind::ToggleDone) {
            std::vector<Task> tasks;
            for (const auto& entry : task_entries_)
                tasks.push_back(entry.task);
            const auto entry =
                std::find_if(task_entries_.begin(), task_entries_.end(),
                             [&](const auto& item) { return item.task.id == task.id; });
            if (!task.done &&
                (task_blocked(task, tasks) || (entry != task_entries_.end() && entry->blocked))) {
                v.status = "Task is blocked. Complete its prerequisites before checking it off.";
                return;
            }
            task.done = !task.done;
            change_task(v, record, task);
        } else if (action.kind == TaskViewActionKind::SetTarget) {
            if (!action.value.empty() && !valid_task_date(action.value)) {
                v.status = "Invalid target date.";
                return;
            }
            task.target = action.value.empty() ? std::nullopt : std::optional(action.value);
            change_task(v, record, task);
        } else if (action.kind == TaskViewActionKind::Reorder) {
            if (action.value == task.id)
                return;
            std::vector<Task> tasks;
            for (const auto& entry : task_entries_)
                if (entry.task.id != task.id)
                    tasks.push_back(entry.task);
            tasks = ordered_tasks(tasks);
            auto position = action.value.empty()
                                ? tasks.end()
                                : std::find_if(tasks.begin(), tasks.end(),
                                               [&](const auto& t) { return t.id == action.value; });
            if (!action.value.empty() && position == tasks.end())
                return;
            const auto index = static_cast<std::size_t>(position - tasks.begin());
            auto lower = index ? tasks[index - 1].order : std::numeric_limits<std::int64_t>::min();
            auto upper = index < tasks.size() ? tasks[index].order
                                              : std::numeric_limits<std::int64_t>::max();
            auto order = std::midpoint(lower, upper);
            if (order > lower && order < upper) {
                task.order = order;
                change_task(v, record, task);
            } else {
                // Rare exhausted/tied ranks: validate every source before making changes.
                tasks.insert(tasks.begin() + index, task);
                for (const auto& item : tasks) {
                    auto candidate = task_record(v, item.id);
                    if (!candidate || !task_writable(v, task_session(*candidate)))
                        return;
                }
                v.task_batch.clear();
                v.collecting_task_batch = true;
                for (std::size_t i = 0; i < tasks.size(); ++i) {
                    auto candidate = task_record(v, tasks[i].id);
                    tasks[i].order = static_cast<std::int64_t>(i + 1) * 1024;
                    if (!candidate || !change_task(v, *candidate, tasks[i])) {
                        finish_task_batch(v);
                        return;
                    }
                }
                finish_task_batch(v);
            }
        }
        seat_.update_text_input();
        redraw();
    }

    void draw_task_form(View& v, ui::Renderer& r, float width, float height) {
        if (!v.task_form)
            return;
        auto* ptr = &v;
        const auto generation = v.task_form_generation;
        auto& form = *v.task_form;
        index_tasks();
        v.task_form_first_button = v.buttons.size();
        draw_task_form_fields(
            form.fields, form.task, task_entries_, form.original.has_value(), form.error, r,
            palette_, width, height,
            [this, ptr, generation, &r](ui::Rect rect, std::string text,
                                        std::function<void()> action, bool selected) {
                button(
                    *ptr, r, rect, text,
                    [this, ptr, generation, action = std::move(action)] {
                        if (live(ptr) && ptr->task_form &&
                            ptr->task_form_generation == generation) {
                            action();
                            seat_.update_text_input();
                            redraw();
                        }
                    },
                    selected);
            },
            [this, ptr, generation](TaskFormAction action) {
                if (!live(ptr) || !ptr->task_form || ptr->task_form_generation != generation)
                    return;
                if (action == TaskFormAction::EditTitle)
                    edit_task_field(*ptr, false);
                else if (action == TaskFormAction::EditDate)
                    edit_task_field(*ptr, true);
                else if (action == TaskFormAction::Save)
                    save_task_form(*ptr);
                else {
                    ptr->task_form.reset();
                    seat_.update_text_input();
                }
                redraw();
            });
    }

    void key(View& v, const ui::KeyEvent& e) {
        if (v.tooltips_enabled) {
            v.tooltips_enabled = false;
            v.window->request_redraw();
        }
        if (v.table_picker) {
            table_picker_key(v, e);
            return;
        }
        if (v.session && v.session->importing && e.keysym == XKB_KEY_Escape) {
            v.session->import_cancel.request_stop();
            v.status = "Cancelling import…";
            redraw();
            return;
        }
        if (v.menu != View::Menu::none) {
            const auto count = menu_count(v);
            if (e.keysym == XKB_KEY_Escape) {
                close_menu(v);
            } else if (count && (e.keysym == XKB_KEY_Up || e.keysym == XKB_KEY_Down ||
                                 e.keysym == XKB_KEY_Tab)) {
                const bool previous =
                    e.keysym == XKB_KEY_Up || (e.keysym == XKB_KEY_Tab && e.modifiers.shift);
                v.menu_index =
                    previous ? (v.menu_index + count - 1) % count : (v.menu_index + 1) % count;
            } else if (e.keysym == XKB_KEY_Home)
                v.menu_index = 0;
            else if (count && e.keysym == XKB_KEY_End)
                v.menu_index = count - 1;
            else if (e.keysym == XKB_KEY_Return || e.keysym == XKB_KEY_KP_Enter)
                activate_menu(v, v.menu_index);
            else if (e.modifiers.ctrl && (e.keysym == XKB_KEY_w || e.keysym == XKB_KEY_q)) {
                close_menu(v);
                key(v, e);
            }
            redraw();
            return;
        }
        if (v.session && v.session->operation) {
            v.status = "Finishing document operation…";
            redraw();
            return;
        }
        auto sym = e.keysym;
        bool ctrl = e.modifiers.ctrl, shift = e.modifiers.shift;
        if (v.prompt) {
            if (v.prompt_confirmation) {
                if (sym == XKB_KEY_Escape)
                    finish_confirmation(v, false);
                else if (sym == XKB_KEY_Tab || sym == XKB_KEY_Left || sym == XKB_KEY_Right)
                    v.confirm_yes_focus = !v.confirm_yes_focus;
                else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space)
                    finish_confirmation(v, v.confirm_yes_focus);
                redraw();
                return;
            }
            if (sym == XKB_KEY_Escape) {
                v.prompt.reset();
                ui::TextField::focus_input(nullptr);
                seat_.update_text_input();
                redraw();
                return;
            }
            if (sym == XKB_KEY_Return) {
                auto value = v.prompt->text();
                auto done = v.prompt_done;
                v.prompt.reset();
                ui::TextField::focus_input(nullptr);
                if (done)
                    done(value);
                seat_.update_text_input();
                redraw();
                return;
            }
            if (ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) {
                paste(v);
                return;
            }
            if (ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_x)) {
                auto text = sym == XKB_KEY_x ? v.prompt->cut() : v.prompt->selected_text();
                clipboard_.offer({{"text/plain;charset=utf-8", text}, {"text/plain", text}},
                                 seat_.input_serial());
            } else if (e.input_edit)
                v.prompt->input_edit(*e.input_edit);
            else
                v.prompt->key(e);
            seat_.update_text_input();
            redraw();
            return;
        }
        if (v.theme_open) {
            if (sym == XKB_KEY_Escape) {
                theme_action(v, {ThemeViewActionKind::Close, {}, 0});
            } else if (ctrl && sym == XKB_KEY_s) {
                theme_action(v, {ThemeViewActionKind::Save, {}, 0});
            } else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Page_Up ||
                       sym == XKB_KEY_Page_Down) {
                const float amount = (sym == XKB_KEY_Up || sym == XKB_KEY_Page_Up) ? -32.F : 32.F;
                v.theme_view.scroll =
                    std::clamp(v.theme_view.scroll + amount, 0.F, v.theme_view.max_scroll);
            }
            seat_.update_text_input();
            redraw();
            return;
        }
        if (v.settings_open) {
            if (settings_saving_)
                return;
            auto& state = v.settings;
            if (!state.recording.empty()) {
                if (sym == XKB_KEY_Escape) {
                    state.recording.clear();
                    state.error.clear();
                } else {
                    const auto chord = shortcut_text(e);
                    if (!chord.empty()) {
                        try {
                            set_shortcut(state.draft.shortcuts, state.recording,
                                         sym == XKB_KEY_BackSpace && !ctrl && !shift &&
                                                 !e.modifiers.alt && !e.modifiers.super
                                             ? ""
                                             : chord);
                            state.recording.clear();
                            state.error.clear();
                        } catch (const std::exception& error) {
                            state.error = error.what();
                        }
                    }
                }
            } else if (sym == XKB_KEY_Escape)
                settings_action(v, {SettingsActionKind::Close, {}});
            else if (ctrl && sym == XKB_KEY_s)
                settings_action(v, {SettingsActionKind::Save, {}});
            else if (sym == XKB_KEY_Tab && state.button_count) {
                state.focus =
                    (state.focus + state.button_count + (shift ? -1 : 1)) % state.button_count;
            } else if ((sym == XKB_KEY_Return || sym == XKB_KEY_space) && state.focus >= 0) {
                const auto index = v.settings_first_button + state.focus;
                if (index < v.buttons.size()) {
                    auto callback = v.buttons[index].second;
                    callback();
                }
            } else if (state.focus >= 0 && state.focus < 5 &&
                       (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Home ||
                        sym == XKB_KEY_End)) {
                const auto next =
                    sym == XKB_KEY_Home ? 0
                    : sym == XKB_KEY_End
                        ? 4
                        : std::clamp(state.focus + (sym == XKB_KEY_Up ? -1 : 1), 0, 4);
                const auto index = v.settings_first_button + next;
                if (index < v.buttons.size()) {
                    auto callback = v.buttons[index].second;
                    callback();
                }
            } else if (sym == XKB_KEY_Right && state.focus >= 0 && state.focus < 5) {
                state.focus = 5;
            } else if (sym == XKB_KEY_Left && state.focus >= 5) {
                state.focus = static_cast<int>(state.tab);
            } else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Page_Up ||
                       sym == XKB_KEY_Page_Down) {
                state.scroll = std::clamp(
                    state.scroll + ((sym == XKB_KEY_Up || sym == XKB_KEY_Page_Up) ? -1.F : 1.F) *
                                       ((sym == XKB_KEY_Up || sym == XKB_KEY_Down) ? 16 : 120),
                    0.F, state.max_scroll);
                state.focus = -1;
            }
            redraw();
            return;
        }
        if (v.task_form) {
            if (task_date_key(v.task_form->fields, v.task_form->task, e)) {
                seat_.update_text_input();
                redraw();
                return;
            }
            if (sym == XKB_KEY_Escape)
                v.task_form.reset();
            else if (ctrl && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter))
                save_task_form(v);
            else if (ctrl && sym == XKB_KEY_Tab) {
                if (v.task_form->fields.description_focused) {
                    v.task_form->fields.description_focused = false;
                    v.task_form->fields.description_editor->key(
                        {.text = {}, .input_edit = ui::TextInputEdit{}});
                } else
                    focus_task_description(v.task_form->fields);
            } else if (v.task_form->fields.description_focused) {
                auto& editor = *v.task_form->fields.description_editor;
                if (ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C || sym == XKB_KEY_x ||
                             sym == XKB_KEY_X)) {
                    auto text = editor.selected();
                    if (!text.empty()) {
                        editor.copy_text(text);
                        if (sym == XKB_KEY_x || sym == XKB_KEY_X)
                            editor.insert("");
                    }
                } else if (ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V))
                    paste(v);
                else
                    editor.key(e);
            } else if (sym == XKB_KEY_Tab)
                focus_task_description(v.task_form->fields);
            else if (sym == XKB_KEY_t || sym == XKB_KEY_T)
                edit_task_field(v, false);
            else if (sym == XKB_KEY_d || sym == XKB_KEY_D)
                edit_task_field(v, true);
            seat_.update_text_input();
            redraw();
            return;
        }
        const auto action = shortcut_action(preferences_.shortcuts, e);
        if (!v.scratch && !v.showing_tasks &&
            (sym == XKB_KEY_Menu || (shift && sym == XKB_KEY_F10))) {
            toggle_menu(v, View::Menu::pages);
            for (const auto& [rect, id] : v.page_context_rows)
                if (v.session && id == v.session->note.id) {
                    v.menu_anchor = ui::Rect{rect.x + 24, rect.y, 0, 0};
                    break;
                }
            return;
        }
        if (v.preview && v.editing_formatted && v.formatted) {
            v.formatted->refresh();
            v.editor->cursor = v.formatted->source_cursor();
            v.editor->anchor = v.formatted->source_anchor();
        }
        if (action == "formatted_edit") {
            toggle_formatted(v);
            redraw();
            return;
        }
        if (!v.showing_tasks && markdown_path(v.session->note.path) &&
            (!v.preview || v.editing_formatted)) {
            if (action == "formatting_menu") {
                open_format_menu(v, View::Menu::formatting, v.formatting_rect);
                return;
            }
            if (action == "bold" || action == "italic" || action == "edit_link") {
                formatting_action(v, action == "bold"     ? Markup::bold
                                     : action == "italic" ? Markup::italic
                                                          : Markup::link);
                return;
            }
        }
        if (action == "settings" || action == "help") {
            open_settings(v, action == "help" ? SettingsTab::shortcuts : SettingsTab::library);
            return;
        }
        if (action == "new_task") {
            new_task(v);
            redraw();
            return;
        }
        if (action == "tasks" || action == "calendar") {
            show_tasks(v, action == "calendar");
            return;
        }
        if (v.showing_tasks) {
            if (sym == XKB_KEY_Escape) {
                v.showing_tasks = false;
                v.task_view.drag_id.clear();
                v.panel_lines.clear();
                v.status.clear();
            } else if (ctrl && (sym == XKB_KEY_z || sym == XKB_KEY_Z || sym == XKB_KEY_y ||
                                sym == XKB_KEY_Y)) {
                undo_task_change(v, shift || sym == XKB_KEY_y || sym == XKB_KEY_Y);
            } else if (action == "close")
                v.window->close();
            else if (action == "quit") {
                for (auto& view : views_)
                    view->window->close();
            } else if (action == "save")
                save(v.session, "save");
            else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Page_Up ||
                     sym == XKB_KEY_Page_Down) {
                const auto delta = (sym == XKB_KEY_Up || sym == XKB_KEY_Page_Up) ? -1.F : 1.F;
                v.task_view.scroll =
                    std::clamp(v.task_view.scroll +
                                   delta * ((sym == XKB_KEY_Up || sym == XKB_KEY_Down) ? 40 : 240),
                               0.F, v.task_view.max_scroll);
            }
            seat_.update_text_input();
            redraw();
            return;
        }
        const bool task_space =
            (!e.input_edit && (sym == XKB_KEY_space || e.text == " ")) ||
            (e.input_edit && e.input_edit->commit == " " && e.input_edit->preedit.empty() &&
             e.input_edit->before == 0 && e.input_edit->after == 0);
        if (!ctrl && !e.modifiers.alt && !e.modifiers.super && (!v.preview || v.editing_formatted) &&
            (task_space || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && v.editor &&
            !v.editor->composing() && (!v.editing_formatted || !v.formatted->editor.composing()) &&
            v.editor->cursor == v.editor->anchor && markdown_path(v.session->note.path)) {
            const auto source = v.session->document->text();
            if (auto begin = task_trigger_at(source, v.editor->cursor)) {
                new_task(v, std::pair{*begin, v.editor->cursor});
                return;
            }
        }
        if ((action == "next_notebook" || action == "previous_notebook") && !v.scratch &&
            !notebooks_.empty()) {
            auto it = std::find(notebooks_.begin(), notebooks_.end(), v.notebook);
            auto index =
                it == notebooks_.end() ? 0 : static_cast<std::size_t>(it - notebooks_.begin());
            index = (index + notebooks_.size() + (action == "previous_notebook" ? -1 : 1)) %
                    notebooks_.size();
            v.reveal_tab = true;
            switch_book(v, notebooks_[index]);
            return;
        }
        if (sym == XKB_KEY_Escape) {
            cancel_format(v.session);
            v.tool_cancel.request_stop();
            ++v.tool_generation;
            v.help = false;
            close_menu(v);
            v.pressed_page.clear();
            v.page_dragging = false;
            v.query.clear();
            v.panel_lines.clear();
            v.apply_pending = {};
            redraw();
            return;
        }
        if (action == "close") {
            v.window->close();
            return;
        }
        if (action == "quit") {
            for (auto& view : views_)
                view->window->close();
            return;
        }
        if (action == "save") {
            save(v.session, "save");
            return;
        }
        if (!v.scratch && (action == "new_section" || action == "new_subpage" ||
                           action == "sections" || action == "page_actions")) {
            if (action == "new_section")
                new_section(v);
            else if (action == "new_subpage")
                new_subpage(v);
            else if (v.notebook != "Journal")
                toggle_menu(v, action == "sections" ? View::Menu::sections : View::Menu::pages);
            else
                v.status = "Choose a notebook to organise sections and pages";
            redraw();
            return;
        }
        if (action == "new_note" || action == "new_notebook" || action == "new_source") {
            if (action == "new_source" && !v.scratch)
                new_source(v);
            else if (action == "new_notebook" && !v.scratch)
                new_book(v);
            else
                new_note(v);
            return;
        }
        if (action == "scratch") {
            activation_.request(display_.seat(), seat_.input_serial(), v.window->surface(),
                                [this](std::string token) { open(true, token); });
            return;
        }
        if (action == "preview") {
            select_page_mode(v, v.preview ? View::PageMode::source : v.rendered_mode);
            return;
        }
        if (action == "insert_table") {
            open_table_picker(v);
            return;
        }
        if (action == "search" || action == "find") {
            const bool find = action == "find";
            auto* ptr = &v;
            prompt(v, find ? "Find in note" : "Search all notes", v.query,
                   [this, ptr, find](std::string query) {
                       if (!live(ptr))
                           return;
                       if (find) {
                           ptr->preview = false;
                           ptr->editor->find(query);
                       } else {
                           ptr->query = query;
                           ptr->list_scroll = 0;
                           search(*ptr);
                       }
                       redraw();
                   });
            return;
        }
        if (action == "reload") {
            reload(v);
            return;
        }
        if (action == "replace") {
            auto* ptr = &v;
            auto session = v.session;
            prompt(v, "Replace all — find text", "", [this, ptr, session](std::string find) {
                if (find.empty() || !live(ptr) || ptr->session != session)
                    return;
                prompt(*ptr, "Replace all — replacement", "",
                       [this, ptr, session, find](std::string replacement) {
                           if (!live(ptr) || ptr->session != session || session->operation)
                               return;
                           auto source = session->document->text();
                           std::size_t at = 0, count = 0;
                           while ((at = source.find(find, at)) != std::string::npos) {
                               source.replace(at, find.size(), replacement);
                               at += replacement.size();
                               ++count;
                           }
                           if (count) {
                               ptr->editor->select(0, session->document->size());
                               ptr->editor->insert(source);
                           }
                           ptr->status = "Replaced " + std::to_string(count) + " occurrences";
                           redraw();
                       });
            });
            return;
        }
        if (action == "history") {
            history(v);
            return;
        }
        if (action == "theme") {
            if (std::any_of(views_.begin(), views_.end(),
                            [](const auto& view) { return view->theme_open; })) {
                v.status = "Save or cancel the colour preview before switching themes.";
                redraw();
                return;
            }
            auto next = themes_;
            select_theme(next, theme_appearance(themes_).light ? "Dark" : "Light");
            publish_theme(std::move(next));
            redraw();
            return;
        }
        if (action == "rename") {
            rename(v);
            return;
        }
        if (action == "apply" && v.apply_pending) {
            auto apply = v.apply_pending;
            apply();
            return;
        }
        if (action == "diagnostics") {
            v.continuous = !v.continuous;
            if (v.continuous)
                tool(v, false, true);
            else {
                release_language_server(v);
                v.status = "Automatic diagnostics off";
            }
            redraw();
            return;
        }
        if (action == "check" || action == "lsp_check") {
            tool(v, false, action == "lsp_check");
            return;
        }
        if (action == "format" || action == "lsp_format") {
            tool(v, true, action == "lsp_format");
            return;
        }
        if (action == "copy_code" ||
            (ctrl && !e.modifiers.alt && !e.modifiers.super &&
             (sym == XKB_KEY_c || sym == XKB_KEY_C || sym == XKB_KEY_x || sym == XKB_KEY_X))) {
            const bool formatted = v.preview && v.editing_formatted;
            auto text = formatted ? v.formatted->selected() : v.editor->selected();
            if (action == "copy_code" && markdown_path(v.session->note.path)) {
                const auto source = v.session->document->text();
                if (const auto block = code_fence_at(source, v.editor->cursor))
                    text = fence_text(source, *block);
            }
            if (!text.empty()) {
                if (formatted && text != v.formatted->editor.selected())
                    v.status =
                        "Copied image Markdown. Paste in Source to keep the image reference.";
                clipboard_.offer({{"text/plain;charset=utf-8", text}, {"text/plain", text}},
                                 seat_.input_serial());
                if (action != "copy_code" && (sym == XKB_KEY_x || sym == XKB_KEY_X)) {
                    if (formatted)
                        v.formatted->insert("");
                    else
                        v.editor->insert("");
                }
            }
            return;
        }
        if (action == "paste_code" || (ctrl && !shift && !e.modifiers.alt && !e.modifiers.super &&
                                       (sym == XKB_KEY_v || sym == XKB_KEY_V))) {
            paste(v, action == "paste_code");
            return;
        }
        if (action == "text_larger" || action == "text_smaller") {
            v.editor->font_size = std::clamp(
                v.editor->font_size + (action == "text_smaller" ? -1.F : 1.F), 11.F, 30.F);
            if (v.formatted)
                v.formatted->editor.font_size = v.editor->font_size;
            redraw();
            return;
        }
        if (v.preview && v.editing_formatted) {
            const bool undo = ctrl && (sym == XKB_KEY_z || sym == XKB_KEY_Z || sym == XKB_KEY_y ||
                                       sym == XKB_KEY_Y);
            cancel_format(v.session);
            v.session->suppress_format = undo;
            const bool handled = v.formatted->key(e);
            v.session->suppress_format = false;
            v.status = v.formatted->error;
            if (handled) {
                seat_.update_text_input();
                redraw();
            }
        } else if (v.preview) {
            if (ctrl &&
                (sym == XKB_KEY_z || sym == XKB_KEY_Z || sym == XKB_KEY_y || sym == XKB_KEY_Y)) {
                v.editor->key(e);
                redraw();
                return;
            }
            bool scrolled = true;
            if (sym == XKB_KEY_Home)
                v.preview_scroll = 0;
            else if (sym == XKB_KEY_End)
                v.preview_scroll = v.preview_height;
            else if (sym == XKB_KEY_Page_Down)
                v.preview_scroll += v.editor_rect.height * .9F;
            else if (sym == XKB_KEY_Page_Up)
                v.preview_scroll -= v.editor_rect.height * .9F;
            else if (sym == XKB_KEY_Down)
                v.preview_scroll += 40;
            else if (sym == XKB_KEY_Up)
                v.preview_scroll -= 40;
            else
                scrolled = false;
            if (scrolled) {
                v.pending_anchor.reset();
                redraw();
            }
        } else {
            const bool undo = ctrl && (sym == XKB_KEY_z || sym == XKB_KEY_Z || sym == XKB_KEY_y ||
                                       sym == XKB_KEY_Y);
            const bool composing = v.editor->composing();
            if (undo || (e.input_edit && !e.input_edit->preedit.empty()))
                cancel_format(v.session);
            v.session->suppress_format = undo;
            const bool handled = v.editor->key(e);
            v.session->suppress_format = false;
            if (e.input_edit && v.editor->composing())
                cancel_format(v.session);
            else if (composing && !v.editor->composing() && !undo)
                schedule_format(v.session);
            if (handled) {
                seat_.update_text_input();
                redraw();
            }
        }
    }

    void schedule_autoscroll(View& v) {
        auto* editor =
            v.preview && v.editing_formatted && v.formatted ? &v.formatted->editor : v.editor.get();
        if (v.drag_timer || !editor || !editor->needs_autoscroll())
            return;
        auto* ptr = &v;
        v.drag_timer = loop_.add_timer(16ms, 16ms, [this, ptr] {
            if (!live(ptr))
                return;
            auto* active = ptr->preview && ptr->editing_formatted && ptr->formatted
                               ? &ptr->formatted->editor
                               : ptr->editor.get();
            if ((ptr->preview && !ptr->editing_formatted) || ptr->prompt || !active ||
                !active->needs_autoscroll()) {
                loop_.remove(ptr->drag_timer);
                ptr->drag_timer = 0;
                return;
            }
            if (active->autoscroll(.016F)) {
                ptr->window->request_redraw();
                seat_.update_text_input();
            }
        });
    }

    bool page_drag(View& v, const ui::PointerEvent& e) {
        if (v.scratch || v.showing_tasks || !v.query.empty() || v.notebook == "Journal")
            return false;
        if (!v.pressed_page.empty()) {
            if (e.kind == ui::PointerEvent::Kind::leave) {
                v.pressed_page.clear();
                v.page_dragging = false;
                return true;
            }
            if (e.kind == ui::PointerEvent::Kind::motion) {
                if (std::hypot(e.x - v.page_press_x, e.y - v.page_press_y) > 6)
                    v.page_dragging = true;
                if (v.page_dragging) {
                    v.status = "Drop at a page edge to reorder, or in its centre to make a subpage";
                    if (e.y < v.page_list_rect.y + 20)
                        v.list_scroll = std::max(0.F, v.list_scroll - 12);
                    if (e.y > v.page_list_rect.bottom() - 20)
                        v.list_scroll += 12;
                }
                return true;
            }
            if (e.kind == ui::PointerEvent::Kind::release && e.button == ui::PointerButton::left) {
                const auto dragged = std::move(v.pressed_page);
                v.pressed_page.clear();
                const bool dragging = v.page_dragging;
                v.page_dragging = false;
                if (!dragging || !v.session || v.session->note.id != dragged)
                    return true;
                v.status.clear();
                for (const auto& [rect, id] : v.page_rows) {
                    if (!inside(rect, e.x, e.y) || id == dragged)
                        continue;
                    const auto target = std::find_if(notes_.begin(), notes_.end(),
                        [&](const Note& note) { return note.id == id; });
                    if (target == notes_.end())
                        break;
                    if (e.y >= rect.y + 16 && e.y <= rect.bottom() - 16) {
                        arrange_page(v, id);
                    } else if (e.y < rect.y + 16) {
                        arrange_page(v, target->parent_id, id);
                    } else {
                        std::vector<const Note*> siblings;
                        for (const auto& candidate : notes_)
                            if (candidate.id != dragged && candidate.notebook == target->notebook &&
                                candidate.section == target->section && candidate.parent_id == target->parent_id)
                                siblings.push_back(&candidate);
                        std::sort(siblings.begin(), siblings.end(), page_less);
                        const auto found = std::find_if(siblings.begin(), siblings.end(),
                            [&](const Note* candidate) { return candidate->id == id; });
                        const auto before = found != siblings.end() && found + 1 != siblings.end()
                                                ? (*(found + 1))->id : "";
                        arrange_page(v, target->parent_id, before);
                    }
                    break;
                }
                return true;
            }
            return true;
        }
        if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left)
            for (const auto& [rect, id] : v.page_rows)
                if (inside(rect, e.x, e.y)) {
                    const auto note = std::find_if(notes_.begin(), notes_.end(),
                        [&](const Note& candidate) { return candidate.id == id; });
                    if (note == notes_.end())
                        return false;
                    v.pressed_page = id;
                    v.page_press_x = e.x;
                    v.page_press_y = e.y;
                    v.page_dragging = false;
                    select_note(v, *note);
                    return true;
                }
        return false;
    }

    void pointer(View& v, const ui::PointerEvent& e) {
        seat_.set_cursor_scale(v.window->scale());
        v.pointer_x = e.x;
        v.pointer_y = e.y;
        v.pointer_inside = e.kind != ui::PointerEvent::Kind::leave;
        if (e.kind == ui::PointerEvent::Kind::enter || e.kind == ui::PointerEvent::Kind::motion)
            v.tooltips_enabled = true;
        else if (e.kind == ui::PointerEvent::Kind::press || e.kind == ui::PointerEvent::Kind::leave)
            v.tooltips_enabled = false;
        v.window->request_redraw();
        if (v.table_picker) {
            table_picker_pointer(v, e);
            return;
        }
        if (v.prompt) {
            if (v.prompt_confirmation) {
                if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left)
                    for (std::size_t i = v.buttons.size(); i-- > v.prompt_first_button;)
                        if (inside(v.buttons[i].first, e.x, e.y)) {
                            auto action = v.buttons[i].second;
                            action();
                            break;
                        }
            } else
                v.prompt->pointer(e);
            redraw();
            return;
        }
        if (v.theme_open) {
            if (theme_view_pointer(v.theme_view, e, [this, &v](ThemeViewAction action) {
                    theme_action(v, std::move(action));
                })) {
                redraw();
                return;
            }
            if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left)
                for (std::size_t i = v.buttons.size(); i-- > v.theme_first_button;)
                    if (inside(v.buttons[i].first, e.x, e.y)) {
                        auto action = v.buttons[i].second;
                        action();
                        break;
                    }
            redraw();
            return;
        }
        if (v.settings_open) {
            if (settings_saving_)
                return;
            if (e.kind == ui::PointerEvent::Kind::scroll) {
                v.settings.scroll =
                    std::clamp(v.settings.scroll + e.scroll_y, 0.F, v.settings.max_scroll);
                v.settings.focus = -1;
            } else if (e.kind == ui::PointerEvent::Kind::press &&
                       e.button == ui::PointerButton::left) {
                for (std::size_t i = v.buttons.size(); i-- > v.settings_first_button;)
                    if (inside(v.buttons[i].first, e.x, e.y)) {
                        auto callback = v.buttons[i].second;
                        v.settings.focus = -1;
                        callback();
                        break;
                    }
            }
            redraw();
            return;
        }
        if (v.task_form) {
            if (task_form_pointer(v.task_form->fields, e)) {
                seat_.update_text_input();
                redraw();
                return;
            }
            if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left) {
                for (std::size_t i = v.buttons.size(); i-- > v.task_form_first_button;) {
                    if (inside(v.buttons[i].first, e.x, e.y)) {
                        auto action = v.buttons[i].second;
                        action();
                        break;
                    }
                }
            }
            seat_.update_text_input();
            redraw();
            return;
        }
        if (v.menu != View::Menu::none) {
            if (e.kind == ui::PointerEvent::Kind::scroll) {
                const float delta = e.scroll_y != 0 ? e.scroll_y : e.scroll_x;
                if (delta == 0)
                    return;
                const auto count = menu_count(v);
                if (count)
                    v.menu_index = static_cast<std::size_t>(
                        std::clamp(static_cast<int>(v.menu_index) + (delta > 0 ? 1 : -1), 0,
                                   static_cast<int>(count) - 1));
            } else if (e.kind == ui::PointerEvent::Kind::press &&
                       e.button == ui::PointerButton::left) {
                if (inside(v.menu_rect, e.x, e.y)) {
                    for (std::size_t i = v.buttons.size(); i-- > v.menu_first_button;)
                        if (inside(v.buttons[i].first, e.x, e.y)) {
                            auto action = v.buttons[i].second;
                            action();
                            break;
                        }
                } else
                    close_menu(v);
            }
            return;
        }
        if (!v.pressed_tab.empty()) {
            if (e.kind == ui::PointerEvent::Kind::motion) {
                if (std::abs(e.x - v.tab_press_x) > 5)
                    v.tab_dragging = true;
                if (v.tab_dragging) {
                    if (e.x < v.tab_strip.x + 24)
                        v.tab_scroll = std::max(0.F, v.tab_scroll - 16);
                    if (e.x > v.tab_strip.right() - 24)
                        v.tab_scroll = std::min(v.tab_extent, v.tab_scroll + 16);
                    const auto found =
                        std::find(notebooks_.begin(), notebooks_.end(), v.pressed_tab);
                    if (found != notebooks_.end()) {
                        std::size_t destination = 0;
                        for (const auto& [rect, book] : v.tab_positions)
                            if (book != v.pressed_tab && e.x > rect.x + rect.width / 2)
                                ++destination;
                        const auto from = static_cast<std::size_t>(found - notebooks_.begin());
                        if (from != destination) {
                            auto book = *found;
                            notebooks_.erase(found);
                            notebooks_.insert(
                                notebooks_.begin() + std::min(destination, notebooks_.size()),
                                book);
                            notebook_order_ = notebooks_;
                        }
                    }
                }
            } else if (e.kind == ui::PointerEvent::Kind::release &&
                       e.button == ui::PointerButton::left) {
                if (v.tab_dragging)
                    persist_notebook_order(v);
                v.pressed_tab.clear();
                v.tab_dragging = false;
            }
            return;
        }
        if (!v.scratch && !v.showing_tasks && inside(v.tab_strip, e.x, e.y)) {
            if (e.kind == ui::PointerEvent::Kind::scroll) {
                v.reveal_tab = false;
                v.tab_scroll = std::clamp(
                    v.tab_scroll + (e.scroll_x != 0 ? e.scroll_x : e.scroll_y), 0.F, v.tab_extent);
                return;
            }
            if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left) {
                for (auto it = v.tabs.rbegin(); it != v.tabs.rend(); ++it)
                    if (inside(it->first, e.x, e.y)) {
                        v.pressed_tab = it->second;
                        v.tab_press_x = e.x;
                        v.tab_grab_x = e.x - it->first.x;
                        for (const auto& [rect, book] : v.tab_positions)
                            if (book == it->second)
                                v.tab_grab_x = e.x - rect.x;
                        v.tab_dragging = false;
                        switch_book(v, it->second);
                        return;
                    }
            }
        }

        if (!v.scratch && !v.showing_tasks && e.kind == ui::PointerEvent::Kind::press &&
            e.button == ui::PointerButton::right) {
            for (const auto& [rect, id] : v.page_context_rows)
                if (inside(rect, e.x, e.y)) {
                    const auto note = std::find_if(notes_.begin(), notes_.end(),
                        [&](const Note& candidate) { return candidate.id == id; });
                    if (note != notes_.end())
                        open_page_menu(v, *note, e.x, e.y);
                    return;
                }
            if (inside(v.page_list_rect, e.x, e.y)) {
                toggle_menu(v, View::Menu::pages);
                v.menu_anchor = ui::Rect{e.x, e.y, 0, 0};
                return;
            }
        }

        if (page_drag(v, e))
            return;

        if (v.showing_tasks && task_view_pointer(v.task_view, e, [this, &v](TaskViewAction action) {
                task_action(v, std::move(action));
            })) {
            redraw();
            return;
        }
        if (v.editor && !v.editor->dragging() &&
            (v.prompt || v.preview || !inside(v.editor_rect, e.x, e.y) ||
             e.kind == ui::PointerEvent::Kind::leave)) {
            if (v.editor->pointer({.kind = ui::PointerEvent::Kind::leave}))
                v.window->request_redraw();
        }
        const auto w = static_cast<float>(v.window->width()),
                   h = static_cast<float>(v.window->height());
        if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left &&
            (e.x < 5 || e.x > w - 5 || e.y < 5 || e.y > h - 5)) {
            auto edge = e.x < 5 ? (e.y < 5 ? ui::Edge::top_left
                                           : (e.y > h - 5 ? ui::Edge::bottom_left : ui::Edge::left))
                                : (e.x > w - 5 ? (e.y < 5 ? ui::Edge::top_right
                                                          : (e.y > h - 5 ? ui::Edge::bottom_right
                                                                         : ui::Edge::right))
                                               : (e.y < 5 ? ui::Edge::top : ui::Edge::bottom));
            v.window->resize(display_.seat(), seat_.input_serial(), edge);
            return;
        }
        if (e.kind == ui::PointerEvent::Kind::scroll && !v.panel_lines.empty() &&
            e.x >= v.editor_rect.x && e.y >= v.editor_rect.bottom()) {
            v.panel_scroll =
                std::clamp(v.panel_scroll + e.scroll_y, 0.F,
                           std::max(0.F, static_cast<float>(v.panel_lines.size()) * 22 - 150));
            redraw();
            return;
        }
        if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left) {
            for (auto it = v.buttons.rbegin(); it != v.buttons.rend(); ++it)
                if (inside(it->first, e.x, e.y)) {
                    auto action = it->second;
                    action();
                    redraw();
                    return;
                }
        }
        if (v.showing_tasks) {
            if (e.kind == ui::PointerEvent::Kind::press && e.y < 30 &&
                v.window->client_decorations())
                v.window->move(display_.seat(), seat_.input_serial());
            return;
        }
        if (v.preview && v.editing_formatted && v.formatted->editor.dragging() &&
            (e.kind == ui::PointerEvent::Kind::motion ||
             e.kind == ui::PointerEvent::Kind::release)) {
            v.formatted->pointer(e);
            schedule_autoscroll(v);
            seat_.update_text_input();
            redraw();
            return;
        }
        if (v.editor && v.editor->dragging() &&
            (e.kind == ui::PointerEvent::Kind::motion ||
             e.kind == ui::PointerEvent::Kind::release)) {
            v.editor->pointer(e);
            if (!v.editor->dragging() && v.session->format_deferred)
                schedule_format(v.session);
            schedule_autoscroll(v);
            seat_.update_text_input();
            redraw();
            return;
        }
        if (!v.scratch && e.x < 256 && e.y > 116) {
            if (e.kind == ui::PointerEvent::Kind::scroll) {
                v.list_scroll = std::max(0.F, v.list_scroll + e.scroll_y);
                redraw();
            }
            return;
        }
        if (inside(v.editor_rect, e.x, e.y)) {
            seat_.set_cursor(ui::CursorShape::text);
            if (v.preview && v.editing_formatted) {
                v.formatted->pointer(e);
                schedule_autoscroll(v);
                v.status = v.formatted->error;
                seat_.update_text_input();
                redraw();
            } else if (v.preview && e.kind == ui::PointerEvent::Kind::scroll) {
                v.preview_scroll = std::max(0.F, v.preview_scroll + e.scroll_y);
                redraw();
            } else if (!v.preview) {
                v.editor->pointer(e);
                schedule_autoscroll(v);
                seat_.update_text_input();
                redraw();
            }
        } else
            seat_.set_cursor(ui::CursorShape::standard);
        if (e.kind == ui::PointerEvent::Kind::press && e.y < 30 && v.window->client_decorations())
            v.window->move(display_.seat(), seat_.input_serial());
    }

    void close_menu(View& v) {
        v.menu = View::Menu::none;
        v.menu_anchor.reset();
        seat_.update_text_input();
    }

    void open_page_menu(View& v, const Note& note, float x, float y) {
        select_note(v, note);
        v.pressed_page.clear();
        v.page_dragging = false;
        toggle_menu(v, View::Menu::pages);
        v.menu_anchor = ui::Rect{x, y, 0, 0};
        trace_event({{"event", "page_menu_opened"}, {"id", note.id}});
    }

    static std::vector<Markup> formatting_actions(View::Menu menu) {
        if (menu == View::Menu::styles)
            return {Markup::paragraph, Markup::heading1, Markup::heading2, Markup::heading3,
                    Markup::heading4,  Markup::heading5, Markup::heading6};
        if (menu == View::Menu::lists)
            return {Markup::bullets, Markup::numbers, Markup::checklist, Markup::indent,
                    Markup::outdent};
        if (menu == View::Menu::insert)
            return {Markup::link,       Markup::image, Markup::attachment,
                    Markup::code_block, Markup::table, Markup::rule};
        if (menu == View::Menu::formatting)
            return {
                Markup::bold,       Markup::italic,    Markup::strikethrough, Markup::code,
                Markup::link,       Markup::paragraph, Markup::heading1,      Markup::heading2,
                Markup::heading3,   Markup::heading4,  Markup::heading5,      Markup::heading6,
                Markup::bullets,    Markup::numbers,   Markup::checklist,     Markup::quote,
                Markup::code_block, Markup::table,     Markup::image,         Markup::attachment,
                Markup::rule,       Markup::indent,    Markup::outdent,       Markup::clear,
                Markup::undo,       Markup::redo};
        return {};
    }

    void open_format_menu(View& v, View::Menu menu, ui::Rect anchor) {
        auto& editor = v.preview && v.editing_formatted ? v.formatted->editor : *v.editor;
        if (editor.composing()) {
            v.status = "Finish composing text before formatting.";
            redraw();
            return;
        }
        toggle_menu(v, menu);
        v.menu_anchor = ui::Rect{anchor.x, anchor.bottom() + 4, 0, 0};
        v.formatting_session = v.session;
        v.formatting_version = v.session->document->version();
    }

    std::vector<std::string> menu_labels(const View& v) const {
        const auto formatting = formatting_actions(v.menu);
        if (!formatting.empty()) {
            std::vector<std::string> labels;
            for (auto action : formatting)
                labels.emplace_back(markup_label(action));
            return labels;
        }
        if (v.menu == View::Menu::table)
            return {"Insert row above",    "Insert row below", "Delete row",
                    "Move row up",         "Move row down",    "Insert column left",
                    "Insert column right", "Delete column",    "Move column left",
                    "Move column right",   "Insert new table…"};
        if (v.menu == View::Menu::pages)
            return {"New page", "New subpage", "Make subpage of previous page", "Promote page",
                    "Move page up", "Move page down", "Move to section…", "Move to notebook…",
                    "Rename page…", "Move to trash…"};
        if (v.menu == View::Menu::sections) {
            std::vector<std::string> labels;
            const auto found = sections_.find(v.notebook);
            if (found != sections_.end())
                for (const auto& section : found->second)
                    labels.push_back(section.empty() ? "Unfiled pages" : section);
            return labels;
        }
        return notebooks_;
    }

    std::size_t menu_count(const View& v) const { return menu_labels(v).size(); }

    bool page_action_enabled(const View& v, std::size_t index) const {
        const auto& s = v.session;
        if (!s || s != v.page_menu_session)
            return false;
        if (index == 0)
            return true;
        if (s->deleted || s->conflict || s->operation || s->saving)
            return false;
        if (index == 8)
            return true;
        if (s->note.path.empty())
            return false;
        if (index >= 7)
            return true;
        if (s->note.notebook == "Journal")
            return false;
        if (index == 3 && s->note.parent_id.empty())
            return false;
        if (index == 2 || index == 4 || index == 5)
            return std::any_of(notes_.begin(), notes_.end(), [&](const Note& candidate) {
                return candidate.id != s->note.id && candidate.notebook == s->note.notebook &&
                       candidate.section == s->note.section && candidate.parent_id == s->note.parent_id &&
                       (index == 5 ? page_less(&s->note, &candidate) : page_less(&candidate, &s->note));
            });
        return true;
    }

    void toggle_menu(View& v, View::Menu menu) {
        v.menu = v.menu == menu ? View::Menu::none : menu;
        v.menu_anchor.reset();
        v.menu_index = v.menu_scroll = 0;
        if (v.menu == View::Menu::pages)
            v.page_menu_session = v.session;
        if (v.menu == View::Menu::table) {
            v.table_menu_session = v.session;
            v.table_menu_version = v.session->document->version();
        }
        if (menu == View::Menu::scratch_notebooks) {
            const auto it = std::find(notebooks_.begin(), notebooks_.end(), v.notebook);
            if (it != notebooks_.end())
                v.menu_index = it - notebooks_.begin();
        }
        if (menu == View::Menu::sections) {
            const auto found = sections_.find(v.notebook);
            if (found != sections_.end()) {
                const auto it = std::find(found->second.begin(), found->second.end(), v.section);
                if (it != found->second.end())
                    v.menu_index = it - found->second.begin();
            }
        }
        v.help = false;
        if (v.menu != View::Menu::none && v.editor)
            v.editor->key(ui::KeyEvent{.text = {}, .input_edit = ui::TextInputEdit{}});
        seat_.update_text_input();
        redraw();
    }

    void activate_menu(View& v, std::size_t index) {
        const auto formatting = formatting_actions(v.menu);
        if (!formatting.empty()) {
            close_menu(v);
            if (v.session != v.formatting_session ||
                v.session->document->version() != v.formatting_version)
                v.status = "The note changed. Select the text again.";
            else if (index < formatting.size())
                formatting_action(v, formatting[index]);
            redraw();
            return;
        }
        if (v.menu == View::Menu::table) {
            close_menu(v);
            if (v.session != v.table_menu_session ||
                v.session->document->version() != v.table_menu_version) {
                v.status = "The note changed. Select the table cell again.";
            } else if (index == 10) {
                open_table_picker(v);
            } else {
                const TableOperation operations[]{
                    TableOperation::insert_row_above,    TableOperation::insert_row_below,
                    TableOperation::delete_row,          TableOperation::move_row_up,
                    TableOperation::move_row_down,       TableOperation::insert_column_left,
                    TableOperation::insert_column_right, TableOperation::delete_column,
                    TableOperation::move_column_left,    TableOperation::move_column_right};
                if (index < std::size(operations)) {
                    v.formatted->edit_table(operations[index]);
                    v.status = v.formatted->error;
                    seat_.update_text_input();
                    trace_event(
                        {{"event", "table_action"}, {"action", index}, {"error", v.status}});
                }
            }
            v.table_menu_session.reset();
        } else if (v.menu == View::Menu::scratch_notebooks && index < notebooks_.size()) {
            const auto book = notebooks_[index];
            close_menu(v);
            select_scratch_book(v, book);
        } else if (v.menu == View::Menu::sections) {
            const auto found = sections_.find(v.notebook);
            if (found != sections_.end() && index < found->second.size()) {
                const auto section = found->second[index];
                close_menu(v);
                switch_section(v, section);
            }
        } else if (v.menu == View::Menu::pages) {
            if (!page_action_enabled(v, index))
                return;
            close_menu(v);
            switch (index) {
            case 0: new_note(v); break;
            case 1: new_subpage(v); break;
            case 2: page_hierarchy_action(v, 0); break;
            case 3: page_hierarchy_action(v, 1); break;
            case 4: page_hierarchy_action(v, 2); break;
            case 5: page_hierarchy_action(v, 3); break;
            case 6: move_to_section(v); break;
            case 7: move_note(v); break;
            case 8: rename(v); break;
            case 9: trash_note(v); break;
            default: break;
            }
        }
        redraw();
    }

    void notebook_tabs(View& v, ui::Renderer& r, float width) {
        v.tabs.clear();
        v.tab_strip = {64, 64, width - 128, 52};
        std::vector<std::pair<ui::Rect, std::string>> layout;
        float x = 0;
        for (const auto& book : notebooks_) {
            const float w = std::clamp(r.fonts().layout(book, 13, r.scale()).width / r.scale() + 48,
                                       110.F, 190.F);
            layout.emplace_back(ui::Rect{x, 70, w, 46}, book);
            x += w + 4;
        }
        v.tab_extent = std::max(0.F, x - 4 - v.tab_strip.width);
        if (v.reveal_tab) {
            for (const auto& [rect, book] : layout)
                if (book == v.notebook) {
                    if (rect.x < v.tab_scroll)
                        v.tab_scroll = rect.x;
                    if (rect.right() > v.tab_scroll + v.tab_strip.width)
                        v.tab_scroll = rect.right() - v.tab_strip.width;
                    break;
                }
            v.reveal_tab = false;
        }
        v.tab_scroll = std::clamp(v.tab_scroll, 0.F, v.tab_extent);
        v.tab_positions = layout;
        for (auto& [rect, book] : v.tab_positions)
            rect.x += v.tab_strip.x - v.tab_scroll;
        auto paint = [&](ui::Rect rect, const std::string& book, bool floating = false) {
            rect.x += v.tab_strip.x - v.tab_scroll;
            if (floating)
                rect.x = std::clamp(v.pointer_x - v.tab_grab_x, v.tab_strip.x,
                                    v.tab_strip.right() - rect.width);
            const auto hit = rect.intersect(v.tab_strip);
            if (hit.empty())
                return;
            const bool selected = book == v.notebook;
            button(
                v, r, rect, book, [this, ptr = &v, book] { switch_book(*ptr, book); }, selected, {},
                true);
            v.buttons.back().first = hit;
            v.tabs.emplace_back(hit, book);
        };
        r.push_clip(v.tab_strip);
        for (auto it = layout.rbegin(); it != layout.rend(); ++it)
            if (it->second != v.notebook)
                paint(it->first, it->second);
        for (const auto& [rect, book] : layout)
            if (book == v.notebook)
                paint(rect, book, v.tab_dragging);
        r.pop_clip();
    }

    void menu_overlay(View& v, ui::Renderer& r, float width, float height) {
        if (v.menu == View::Menu::none)
            return;
        v.tooltips.clear();
        const std::size_t count = menu_count(v);
        if (!count) {
            close_menu(v);
            return;
        }
        float top = v.menu == View::Menu::table ? std::min(v.editor_rect.y, height - 80)
                          : v.menu == View::Menu::scratch_notebooks ? 88.F
                          : v.menu == View::Menu::sections          ? 162.F
                                                                    : 200.F;
        const float menu_width = std::min(v.menu == View::Menu::pages ? 300.F : 260.F, width - 32);
        if (v.menu_anchor) {
            const float menu_height = std::min(16 + static_cast<float>(count) * 34, height - 32);
            top = std::clamp(v.menu_anchor->y, 16.F, std::max(16.F, height - menu_height - 16));
        }
        const auto labels = menu_labels(v);
        const auto visible = std::min(
            count, static_cast<std::size_t>(std::max(1.F, std::floor((height - top - 32) / 34))));
        v.menu_index = std::min(v.menu_index, count - 1);
        if (v.menu_index < v.menu_scroll)
            v.menu_scroll = v.menu_index;
        if (v.menu_index >= v.menu_scroll + visible)
            v.menu_scroll = v.menu_index + 1 - visible;
        const float left = v.menu_anchor ? std::clamp(v.menu_anchor->x, 16.F, width - menu_width - 16)
                          : v.menu == View::Menu::table
                               ? std::min(v.editor_rect.x + 16, width - menu_width - 16)
                               : 16;
        v.menu_rect = {left, top, menu_width, 16 + static_cast<float>(visible) * 34};
        if (auto* frame = ui::AccessibleFrame::current())
            frame->dialog(!formatting_actions(v.menu).empty()       ? "Formatting"
                          : v.menu == View::Menu::scratch_notebooks ? "Start a capture in notebook"
                          : v.menu == View::Menu::sections          ? "Sections"
                          : v.menu == View::Menu::table             ? "Table actions"
                                                        : "Page actions: " + v.session->title(),
                          v.menu_rect);
        r.draw_shadow(v.menu_rect, ui::Corners::all(9), 8, palette_.background.with_alpha(.8F));
        r.draw_box(v.menu_rect, {.fill = palette_.panel,
                                 .radius = ui::Corners::all(9),
                                 .border_width = 1,
                                 .border = palette_.muted});
        v.menu_first_button = v.buttons.size();
        for (std::size_t row = 0; row < visible; ++row) {
            const auto index = v.menu_scroll + row;
            const auto& label = labels[index];
            ui::Rect rect{v.menu_rect.x + 8, top + 8 + static_cast<float>(row) * 34,
                          menu_width - 16, 30};
            button(
                v, r, rect, label, [this, ptr = &v, index] { activate_menu(*ptr, index); },
                index == v.menu_index, {}, false, 0, {},
                v.menu != View::Menu::pages || page_action_enabled(v, index));
            const auto formatting = formatting_actions(v.menu);
            if ((!formatting.empty() && v.toolbar_state.active(formatting[index])) ||
                (v.menu == View::Menu::scratch_notebooks && labels[index] == v.notebook) ||
                (v.menu == View::Menu::sections && sections_.at(v.notebook)[index] == v.section))
                draw_icon(r, {rect.right() - 24, rect.y + 6, 18, 18}, Icon::check, palette_.accent,
                          icon_style_);
        }
    }

    void button(View& v, ui::Renderer& r, ui::Rect rect, std::string text,
                std::function<void()> action, bool selected = false, std::optional<Icon> icon = {},
                bool tab = false, float trailing = 0, std::string tooltip = {}, bool enabled = true,
                bool icon_label = false) {
        rummage::core::AccessibleNode node;
        node.id = "action-" + std::to_string(v.buttons.size());
        node.name = text;
        node.role = rummage::core::AccessibleRole::button;
        node.selected = selected;
        node.enabled = enabled;
        auto* ptr = &v;
        node.perform = [this, ptr, action, enabled](const rummage::core::AccessibleEdit& e) {
            if (!live(ptr) || !enabled)
                return false;
            if (e.kind == rummage::core::AccessibleEdit::Kind::activate) {
                action();
                redraw();
                return true;
            }
            return false;
        };
        r.accessible(std::move(node), rect);
        const bool hovered = enabled && v.pointer_inside && inside(rect, v.pointer_x, v.pointer_y);
        draw_control(r, rect, palette_, selected, hovered, tab, icon == Icon::trash,
                     icon.has_value());
        if (icon) {
            draw_icon(r,
                      {rect.x + (icon_label ? 10 : (rect.width - 20) / 2),
                       rect.y + (rect.height - 20) / 2, 20, 20},
                      *icon,
                      !enabled                         ? palette_.muted.with_alpha(.45F)
                      : hovered && icon == Icon::trash ? palette_.error
                      : selected                       ? palette_.accent
                      : hovered                        ? palette_.text
                                                       : palette_.muted,
                      icon_style_);
            if (icon_label)
                r.draw_text(text, rect.x + 38, rect.y + (rect.height - 14) / 2, 12,
                            selected ? palette_.accent : palette_.text, rect.width - 44);
        } else {
            const float padding = tab ? 18 : (rect.width < 40 ? 6 : 10);
            r.draw_text(text, rect.x + padding, rect.y + (rect.height - (tab ? 16 : 15)) / 2,
                        tab ? 13 : 12,
                        !enabled   ? palette_.muted
                        : selected ? palette_.accent
                                   : palette_.text,
                        rect.width - padding * 2 - trailing);
        }
        v.tooltips.emplace_back(rect, tooltip.empty() ? text : std::move(tooltip));
        v.buttons.emplace_back(rect, enabled ? std::move(action) : std::function<void()>{[] {}});
    }

    std::optional<fs::path> image_path(const View& v, const std::string& target) {
        if (!v.session || v.session->note.path.empty())
            return std::nullopt;
        if (target.starts_with("file:///"))
            return fs::path(decode_uri(target.substr(7)));
        if (target.find(':') != std::string::npos)
            return std::nullopt;
        return (v.session->note.path.parent_path() / decode_uri(target)).lexically_normal();
    }

    void image(View& v, ui::Renderer& r, const MarkdownRun& run, float x, float& y, float width,
               float maximum_height = 360) {
        auto path = image_path(v, run.target);
        if (!path) {
            r.draw_text("Image: " + run.text + " (external resource)", x, y, 13, palette_.muted,
                        width);
            y += 32;
            return;
        }
        auto key = path->string();
        auto it = images_.find(key);
        if (it == images_.end()) {
            // Limit decoded images and GPU textures to a bounded working set.
            std::size_t bytes = 0;
            for (const auto& [name, p] : images_) {
                (void)name;
                bytes += static_cast<std::size_t>(p.w) * p.h * 4;
            }
            while (bytes > 64 * 1024 * 1024 && !images_.empty()) {
                auto oldest = std::min_element(
                    images_.begin(), images_.end(),
                    [](const auto& a, const auto& b) { return a.second.used < b.second.used; });
                bytes -= static_cast<std::size_t>(oldest->second.w) * oldest->second.h * 4;
                images_.erase(oldest);
            }
            images_[key] = {};
            worker_.post([this, key, path = *path] {
                auto pic = load_picture(path);
                pic.loaded = true;
                loop_.post([this, key, pic = std::move(pic)]() mutable {
                    images_[key] = std::move(pic);
                    for (auto& view : views_)
                        view->preview_layout_version = ~std::uint64_t{0};
                    redraw();
                });
            });
            r.draw_text("Loading image…", x, y, 13, palette_.muted, width);
            y += 160;
            return;
        }
        auto& p = it->second;
        p.used = ++image_use_;
        if (!p.loaded) {
            r.draw_text("Loading image…", x, y, 13, palette_.muted, width);
            y += 160;
            return;
        }
        if (p.rgba.empty() && !p.texture) {
            r.draw_text("Image unavailable: " + run.text, x, y, 13, palette_.muted, width);
            y += 32;
            return;
        }
        float w = std::min(width, static_cast<float>(p.w)),
              h = w * static_cast<float>(p.h) / static_cast<float>(p.w);
        if (h > maximum_height) {
            w *= maximum_height / h;
            h = maximum_height;
        }
        if (!p.texture) {
            p.texture = std::make_shared<ui::Texture>(p.w, p.h, p.rgba);
            p.rgba.clear();
            p.rgba.shrink_to_fit();
        }
        r.draw_image(*p.texture, {x, y, w, h}, ui::Corners::all(6));
        y += h + 16;
    }

    void navigate_editor_anchor(View& v, std::string fragment) {
        const auto session = v.session;
        if (!session)
            return;
        const auto version = session->document->version();
        const auto generation = v.navigation_generation;
        const auto source = session->document->text();
        auto* ptr = &v;
        worker_.post([this, ptr, session, version, generation, source, fragment] {
            std::optional<std::size_t> offset;
            if (fragment == "#")
                offset = 0;
            else {
                const auto parsed = parse_markdown(source);
                if (const auto heading = find_heading(parsed, fragment))
                    offset = parsed.blocks[*heading].source_begin;
            }
            loop_.post([this, ptr, session, version, generation, fragment, offset] {
                if (!live(ptr) || ptr->session != session || ptr->navigation_generation != generation ||
                    session->document->version() != version)
                    return;
                if (ptr->preview && !ptr->editing_formatted)
                    ptr->pending_anchor = fragment;
                else if (offset) {
                    ptr->editor->select(*offset, *offset);
                    if (ptr->preview && ptr->editing_formatted)
                        ptr->formatted->select_source(*offset, *offset);
                    ptr->status.clear();
                } else
                    ptr->status = "Heading not found: " + fragment;
                trace_event({{"event", "anchor_navigation"}, {"found", offset.has_value()},
                             {"source_offset", offset.value_or(0)}});
                redraw();
            });
        });
    }

    void follow_note_link(View& view, fs::path path, std::string fragment) {
        auto* ptr = &view;
        const auto generation = ++view.navigation_generation;
        view.status = "Opening note…";
        worker_.post(
            [this, ptr, generation, path = std::move(path), fragment = std::move(fragment)] {
                try {
                    auto note = library_.load(path);
                    loop_.post([this, ptr, generation, note = std::move(note), fragment] {
                        if (!live(ptr) || ptr->navigation_generation != generation)
                            return;
                        View* destination = ptr;
                        destination->notebook = note.notebook;
                        select_note(*destination, note);
                        if (!fragment.empty()) {
                            if (destination->preview && !destination->editing_formatted)
                                destination->pending_anchor = fragment;
                            else
                                navigate_editor_anchor(*destination, fragment);
                        }
                        redraw();
                    });
                } catch (const std::exception& error) {
                    const auto message = std::string(error.what());
                    loop_.post([this, ptr, generation, message] {
                        if (live(ptr) && ptr->navigation_generation == generation) {
                            ptr->status = "Cannot open note: " + message;
                            redraw();
                        }
                    });
                }
            });
    }

    static const char* mode_name(View::PageMode mode) {
        switch (mode) {
        case View::PageMode::live: return "live";
        case View::PageMode::read: return "read";
        case View::PageMode::source: return "source";
        }
        return "source";
    }

    void select_page_mode(View& v, View::PageMode mode) {
        if (!v.formatted || !v.session || !markdown_path(v.session->note.path)) {
            v.status = "Live editing and reading view are available for Markdown notes.";
            return;
        }
        if (v.editor->composing() || v.formatted->editor.composing()) {
            v.status = "Finish composing text before switching editing modes.";
            return;
        }
        if (v.preview && v.editing_formatted)
            v.editor->select(v.formatted->source_anchor(), v.formatted->source_cursor());
        if (mode == View::PageMode::live)
            v.formatted->select_source(v.editor->cursor, v.editor->anchor);
        v.markdown_mode = mode;
        if (mode != View::PageMode::source)
            v.rendered_mode = mode;
        v.preview = mode != View::PageMode::source;
        v.editing_formatted = mode == View::PageMode::live;
        v.status.clear();
        trace_event({{"event", "page_mode"}, {"mode", mode_name(mode)}, {"scratch", v.scratch}});
        trace_event({{"event", "formatted_mode"}, {"enabled", v.editing_formatted}});
        seat_.update_text_input();
        redraw();
    }

    void toggle_formatted(View& v) {
        select_page_mode(v, v.preview && v.editing_formatted ? View::PageMode::read : View::PageMode::live);
    }

    float mode_selector(View& v, ui::Renderer& r, float x, float y) {
        auto* ptr = &v;
        const auto mode = !v.preview ? View::PageMode::source
                        : v.editing_formatted ? View::PageMode::live : View::PageMode::read;
        r.draw_box({x - 2, y - 2, 124, 34},
                   {.fill = palette_.panel, .radius = ui::Corners::all(6)});
        button(
            v, r, {x, y, 36, 30}, "Live edit",
            [this, ptr] { select_page_mode(*ptr, View::PageMode::live); },
            mode == View::PageMode::live, Icon::rename, false, 0,
            "Live edit — write directly in the formatted page");
        button(
            v, r, {x + 42, y, 36, 30}, "Read",
            [this, ptr] { select_page_mode(*ptr, View::PageMode::read); },
            mode == View::PageMode::read, Icon::preview, false, 0,
            "Read — view the page without editing");
        button(
            v, r, {x + 84, y, 36, 30}, "Source",
            [this, ptr] { select_page_mode(*ptr, View::PageMode::source); },
            mode == View::PageMode::source, Icon::source, false, 0,
            action_label("preview", "Source — edit Markdown"));
        return x + 136;
    }

    static std::optional<std::size_t> table_dimension(const std::string& value, std::size_t maximum) {
        if (value.empty() || value.size() > 3 ||
            value.find_first_not_of("0123456789") != std::string::npos)
            return std::nullopt;
        std::size_t number{};
        for (const char digit : value)
            number = number * 10 + static_cast<unsigned>(digit - '0');
        if (!number || number > maximum)
            return std::nullopt;
        return number;
    }

    void table_picker_focus(View& v, int focus) {
        if (!v.table_picker)
            return;
        auto& picker = *v.table_picker;
        picker.columns.input_edit({});
        picker.rows.input_edit({});
        picker.focus = focus;
        if (focus == 0)
            picker.columns.select_all();
        else if (focus == 1)
            picker.rows.select_all();
        ui::TextField::focus_input(focus == 0 ? &picker.columns : focus == 1 ? &picker.rows : nullptr);
        seat_.update_text_input();
    }

    void open_table_picker(View& v) {
        if (!v.session || v.showing_tasks || v.prompt || v.task_form || v.settings_open ||
            v.theme_open || v.session->operation || v.session->deleted)
            return;
        if (!markdown_path(v.session->note.path)) {
            v.status = "Tables can be inserted into Markdown notes.";
            redraw();
            return;
        }
        if (v.preview && !v.editing_formatted)
            select_page_mode(v, View::PageMode::live);
        if (v.editor->composing() || v.formatted->editor.composing())
            return;
        v.formatted->refresh();
        if (!v.preview)
            v.formatted->select_source(v.editor->cursor, v.editor->anchor);
        v.table_picker.emplace();
        v.table_picker->source_mode = !v.preview;
        auto& picker = *v.table_picker;
        picker.session = v.session;
        picker.version = v.session->document->version();
        picker.generation = ++v.table_picker_generation;
        picker.columns.set_accessible_name("Table columns (1 to 20)");
        picker.rows.set_accessible_name("Table body rows (1 to 100)");
        picker.columns.select_all();
        table_picker_focus(v, 0);
        trace_event({{"event", "table_picker_open"}, {"scratch", v.scratch}});
        redraw();
    }

    void finish_table_picker(View& v, bool insert) {
        if (!v.table_picker)
            return;
        auto& picker = *v.table_picker;
        if (!insert) {
            v.table_picker.reset();
            ui::TextField::focus_input(nullptr);
            trace_event({{"event", "table_picker_cancelled"}});
            seat_.update_text_input();
            redraw();
            return;
        }
        const auto columns = table_dimension(picker.columns.text(), 20);
        const auto rows = table_dimension(picker.rows.text(), 100);
        if (!columns || !rows) {
            picker.error = "Enter 1–20 columns and 1–100 body rows.";
            table_picker_focus(v, !columns ? 0 : 1);
            redraw();
            return;
        }
        if (v.session != picker.session || v.session->document->version() != picker.version ||
            v.session->operation || v.session->conflict || v.session->deleted) {
            picker.error = "The page changed. Cancel and try again.";
            redraw();
            return;
        }
        const bool source_mode = picker.source_mode;
        v.table_picker.reset();
        ui::TextField::focus_input(nullptr);
        const auto version = v.session->document->version();
        v.formatted->insert_table(*rows, *columns);
        if (source_mode)
            v.editor->select(v.formatted->source_anchor(), v.formatted->source_cursor());
        v.status = v.formatted->error;
        trace_event({{"event", "table_inserted"}, {"rows", *rows}, {"columns", *columns},
                     {"changed", version != v.session->document->version()}, {"error", v.status}});
        seat_.update_text_input();
        redraw();
    }

    void table_picker_key(View& v, const ui::KeyEvent& e) {
        if (!v.table_picker)
            return;
        auto& picker = *v.table_picker;
        if (e.keysym == XKB_KEY_Escape)
            finish_table_picker(v, false);
        else if (e.keysym == XKB_KEY_Tab)
            table_picker_focus(v, (picker.focus + (e.modifiers.shift ? 3 : 1)) % 4);
        else if (e.keysym == XKB_KEY_Return || e.keysym == XKB_KEY_KP_Enter ||
                 (picker.focus >= 2 && e.keysym == XKB_KEY_space))
            finish_table_picker(v, picker.focus != 2);
        else if (e.modifiers.ctrl && (e.keysym == XKB_KEY_w || e.keysym == XKB_KEY_q)) {
            finish_table_picker(v, false);
            key(v, e);
        } else if (picker.focus < 2) {
            auto& field = picker.focus == 0 ? picker.columns : picker.rows;
            if (e.keysym == XKB_KEY_Up || e.keysym == XKB_KEY_Down) {
                const int maximum = picker.focus == 0 ? 20 : 100;
                const int number = static_cast<int>(table_dimension(field.text(), maximum).value_or(1));
                field.set_text(std::to_string(std::clamp(number + (e.keysym == XKB_KEY_Up ? 1 : -1), 1, maximum)));
                field.select_all();
            } else if (e.modifiers.ctrl && (e.keysym == XKB_KEY_v || e.keysym == XKB_KEY_V)) {
                const auto types = clipboard_.types();
                std::string type;
                for (const auto* desired : {"text/plain;charset=utf-8", "text/plain", "UTF8_STRING"})
                    if (std::find(types.begin(), types.end(), desired) != types.end()) {
                        type = desired;
                        break;
                    }
                if (!type.empty()) {
                    auto* ptr = &v;
                    const auto generation = picker.generation;
                    const int focus = picker.focus;
                    clipboard_.read(type, [this, ptr, generation, focus](std::optional<std::string> bytes) {
                        if (!live(ptr) || !ptr->table_picker ||
                            ptr->table_picker->generation != generation || !bytes)
                            return;
                        if (bytes->size() <= 3 && bytes->find_first_not_of("0123456789") == std::string::npos) {
                            auto& field = focus == 0 ? ptr->table_picker->columns : ptr->table_picker->rows;
                            field.insert(*bytes);
                        } else
                            ptr->table_picker->error = "Paste a whole number within the displayed range.";
                        seat_.update_text_input();
                        redraw();
                    });
                }
            } else if (e.modifiers.ctrl && (e.keysym == XKB_KEY_c || e.keysym == XKB_KEY_C ||
                                             e.keysym == XKB_KEY_x || e.keysym == XKB_KEY_X)) {
                const auto text = field.selected_text();
                if (!text.empty()) {
                    clipboard_.offer({{"text/plain;charset=utf-8", text}, {"text/plain", text}}, seat_.input_serial());
                    if (e.keysym == XKB_KEY_x || e.keysym == XKB_KEY_X)
                        field.cut();
                }
            } else if (e.input_edit)
                field.input_edit(*e.input_edit);
            else
                field.key(e);
        }
        seat_.update_text_input();
        redraw();
    }

    void table_picker_pointer(View& v, const ui::PointerEvent& e) {
        if (!v.table_picker)
            return;
        auto& picker = *v.table_picker;
        if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left) {
            if (inside(picker.columns.bounds(), e.x, e.y))
                table_picker_focus(v, 0);
            else if (inside(picker.rows.bounds(), e.x, e.y))
                table_picker_focus(v, 1);
            else {
                for (std::size_t i = v.buttons.size(); i-- > picker.first_button;)
                    if (inside(v.buttons[i].first, e.x, e.y)) {
                        const auto action = v.buttons[i].second;
                        action();
                        return;
                    }
                return;
            }
        }
        if (picker.focus == 0)
            picker.columns.pointer(e);
        else if (picker.focus == 1)
            picker.rows.pointer(e);
        seat_.update_text_input();
    }

    void draw_table_picker(View& v, ui::Renderer& r, float width, float height) {
        if (!v.table_picker)
            return;
        v.tooltips.clear();
        auto& picker = *v.table_picker;
        auto* ptr = &v;
        const float h = std::min(220.F, height - 24);
        const float w = std::min(400.F, width - 24);
        const ui::Rect box{(width - w) / 2, (height - h) / 2, w, h};
        const bool compact = h < 200;
        if (auto* frame = ui::AccessibleFrame::current())
            frame->dialog("Insert table", box);
        r.draw_shadow(box, ui::Corners::all(12), 12, palette_.background.with_alpha(.8F));
        r.draw_box(box, {.fill = palette_.panel, .radius = ui::Corners::all(12),
                         .border_width = 1, .border = palette_.accent});
        draw_icon(r, {box.x + 18, box.y + 13, 22, 22}, Icon::table, palette_.accent, icon_style_);
        r.draw_text("Insert table", box.x + 50, box.y + 14, 18, palette_.text, w - 70);
        const float field_width = (w - 56) / 2;
        const float field_y = box.y + (compact ? 58 : 68);
        r.draw_text("Columns · 1–20", box.x + 20, field_y - 20, 12, palette_.muted, field_width);
        r.draw_text("Body rows · 1–100", box.x + 36 + field_width, field_y - 20, 12,
                    palette_.muted, field_width);
        if (seat_.keyboard_surface() == v.window->surface())
            ui::TextField::focus_input(picker.focus == 0 ? &picker.columns : picker.focus == 1 ? &picker.rows : nullptr);
        picker.columns.draw(r, {box.x + 20, field_y, field_width, 32}, 16,
                            {palette_.background, picker.focus == 0 ? palette_.accent : palette_.muted,
                             palette_.text, palette_.selection, palette_.accent});
        picker.rows.draw(r, {box.x + 36 + field_width, field_y, field_width, 32}, 16,
                         {palette_.background, picker.focus == 1 ? palette_.accent : palette_.muted,
                          palette_.text, palette_.selection, palette_.accent});
        r.draw_text("One header row is added above the body rows.", box.x + 20,
                    field_y + (compact ? 38 : 44), 11, palette_.muted, w - 40);
        r.draw_text(picker.error.empty() ? "Tab: next field · Enter: insert · Escape: cancel" : picker.error,
                    box.x + 20, field_y + (compact ? 54 : 64), 11,
                    picker.error.empty() ? palette_.muted : palette_.error, w - 40);
        picker.first_button = v.buttons.size();
        button(v, r, {box.right() - 198, box.bottom() - 40, 84, 28}, "Cancel",
               [this, ptr] { finish_table_picker(*ptr, false); }, picker.focus == 2,
               {}, false, 0, "Cancel table insertion (Escape)");
        button(v, r, {box.right() - 104, box.bottom() - 40, 84, 28}, "Insert",
               [this, ptr] { finish_table_picker(*ptr, true); }, picker.focus == 3,
               {}, false, 0, "Insert the table (Enter)");
    }

    std::pair<std::size_t, std::size_t> formatting_selection(View& v) {
        if (v.preview && v.editing_formatted) {
            v.formatted->refresh();
            return v.formatted->source_selection();
        }
        return v.editor->selection();
    }

    void apply_markup(View& v, Markup action, const std::string& argument = {}) {
        auto& editor = v.preview && v.editing_formatted ? v.formatted->editor : *v.editor;
        if (editor.composing() || (editor.can_edit && !editor.can_edit())) {
            v.status = "Finish the current edit before formatting.";
            return;
        }
        if (v.preview && v.editing_formatted) {
            v.formatted->apply_markup(action, argument);
            v.status = v.formatted->error;
        } else {
            const auto [begin, end] = v.editor->selection();
            const auto change =
                markup_edit(v.session->document->text(), begin, end, action, argument);
            v.status = change.error;
            if (change.error.empty()) {
                v.session->document->break_undo_group();
                v.session->document->replace(change.begin, change.count, change.text);
                v.editor->select(change.anchor, change.cursor);
                edited(v.session);
            }
        }
        seat_.update_text_input();
        redraw();
    }

    void formatting_action(View& v, Markup action) {
        if (!v.session || v.showing_tasks || (v.preview && !v.editing_formatted) ||
            !markdown_path(v.session->note.path))
            return;
        auto& editor = v.preview ? v.formatted->editor : *v.editor;
        if (editor.composing() || (editor.can_edit && !editor.can_edit())) {
            v.status = "Finish the current edit before formatting.";
            redraw();
            return;
        }
        if (action == Markup::undo || action == Markup::redo) {
            const ui::KeyEvent event{.keysym = XKB_KEY_z,
                                     .text = {},
                                     .modifiers = {.ctrl = true, .shift = action == Markup::redo}};
            if (v.preview)
                v.formatted->key(event);
            else
                v.editor->key(event);
            seat_.update_text_input();
            redraw();
            return;
        }
        if (action == Markup::table) {
            if (v.preview && v.formatted->in_table())
                toggle_menu(v, View::Menu::table);
            else
                open_table_picker(v);
            return;
        }
        if (action == Markup::link || action == Markup::image || action == Markup::code_block ||
            action == Markup::attachment) {
            const auto session = v.session;
            const auto version = session->document->version();
            const auto selection = formatting_selection(v);
            const bool formatted = v.preview;
            std::string initial;
            if (action == Markup::code_block) {
                if (const auto fence = code_fence_at(session->document->text(), selection.first))
                    initial = fence->language;
            }
            if (action == Markup::link) {
                if (formatted)
                    initial = v.formatted->link_target();
                else {
                    const auto parsed = parse_markdown(session->document->text());
                    for (const auto& block : parsed.blocks)
                        for (const auto& run : block.runs)
                            if ((run.flags & link) && run.source_begin &&
                                selection.first >= *run.source_begin &&
                                selection.first <= run.source_end)
                                initial = run.target;
                }
            }
            prompt(v,
                   action == Markup::link    ? "Link destination (empty removes an existing link)"
                   : action == Markup::image ? "Image URL or library-relative path"
                   : action == Markup::attachment ? "Local image or file path"
                                                  : "Code language (optional, e.g. python)",
                   initial,
                   [this, ptr = &v, session, version, selection, formatted,
                    action](std::string value) {
                       if (!live(ptr) || ptr->session != session)
                           return;
                       if (session->document->version() != version || ptr->preview != formatted) {
                           ptr->status = "The note changed. Select the text again.";
                           return;
                       }
                       if (formatted)
                           ptr->formatted->select_source(selection.second, selection.first);
                       else
                           ptr->editor->select(selection.first, selection.second);
                       if (action == Markup::attachment) {
                           if (value.empty())
                               return;
                           std::error_code error;
                           const auto path = fs::absolute(value, error);
                           if (error || !fs::is_regular_file(path, error)) {
                               ptr->status = "Choose an existing local file.";
                               return;
                           }
                           std::string uri = "file://";
                           for (unsigned char c : path.string()) {
                               if (c <= 32 || c == '%' || c == '#') {
                                   constexpr char hex[] = "0123456789ABCDEF";
                                   uri += '%';
                                   uri += hex[c >> 4];
                                   uri += hex[c & 15];
                               } else
                                   uri += static_cast<char>(c);
                           }
                           import(*ptr, "text/uri-list", uri);
                       } else
                           apply_markup(*ptr, action, value);
                   });
            return;
        }
        apply_markup(v, action);
    }

    void formatting_controls(View& v, ui::Renderer& r, float x, float y, float available) {
        auto* ptr = &v;
        v.formatting_rect = {x, y, available, 30};
        const auto selection = formatting_selection(v);
        if (v.toolbar_version != v.session->document->version() ||
            v.toolbar_selection != selection) {
            v.toolbar_version = v.session->document->version();
            v.toolbar_selection = selection;
            v.toolbar_state =
                markup_state(v.session->document->text(), selection.first, selection.second);
        }
        const float right = x + available;
        auto menu = [&](float size, const std::string& label, View::Menu kind,
                        std::optional<Icon> icon = {}) {
            const ui::Rect rect{x, y, size, 30};
            button(
                v, r, rect, label, [this, ptr, kind, rect] { open_format_menu(*ptr, kind, rect); },
                v.menu == kind, icon, false, kind == View::Menu::styles ? 14 : 0,
                kind == View::Menu::formatting ? action_label("formatting_menu", "All formatting")
                                               : label);
            if (kind == View::Menu::styles)
                draw_icon(r, {rect.right() - 19, y + 8, 14, 14}, Icon::chevron_down, palette_.muted,
                          icon_style_);
            x += size + 6;
        };
        if (available < 200) {
            menu(std::min(available, 92.F), "Format", View::Menu::formatting);
            return;
        }
        menu(96,
             v.toolbar_state.heading ? "Heading " + std::to_string(v.toolbar_state.heading)
                                     : "Paragraph",
             View::Menu::styles);
        auto control = [&](Markup action, Icon icon) {
            if (x + 72 > right)
                return;
            const bool enabled = action == Markup::undo   ? v.session->document->can_undo()
                                 : action == Markup::redo ? v.session->document->can_redo()
                                                          : true;
            button(
                v, r, {x, y, 30, 30}, markup_label(action),
                [this, ptr, action] { formatting_action(*ptr, action); },
                v.toolbar_state.active(action), icon, false, 0,
                action == Markup::bold     ? action_label("bold", "Bold")
                : action == Markup::italic ? action_label("italic", "Italic")
                : action == Markup::link   ? action_label("edit_link", "Link")
                : action == Markup::table  ? action_label("insert_table", "Table")
                : action == Markup::undo   ? "Undo (Ctrl+Z)"
                : action == Markup::redo   ? "Redo (Ctrl+Shift+Z)"
                                           : markup_label(action),
                enabled);
            x += 36;
        };
        control(Markup::bold, Icon::bold);
        control(Markup::italic, Icon::italic);
        if (x + 72 <= right)
            menu(30, "Lists and indentation", View::Menu::lists, Icon::bullets);
        if (x + 72 <= right)
            menu(30, "Insert", View::Menu::insert, Icon::new_note);
        control(Markup::strikethrough, Icon::strikethrough);
        control(Markup::code, Icon::source);
        control(Markup::link, Icon::link);
        control(Markup::quote, Icon::quote);
        control(Markup::table, Icon::table);
        control(Markup::image, Icon::picture);
        control(Markup::rule, Icon::divider);
        control(Markup::undo, Icon::undo);
        control(Markup::redo, Icon::redo);
        menu(30, "All formatting", View::Menu::formatting, Icon::more);
    }

    void preview(View& v, ui::Renderer& r, ui::Rect bounds) {
        auto session = v.session;
        const auto version = session->document->version();
        if (v.preview_version != version && v.preview_requested != version) {
            v.preview_requested = version;
            auto source = session->document->text();
            auto* ptr = &v;
            worker_.post([this, ptr, session, version, source = std::move(source)] {
                try {
                    auto parsed = parse_markdown(source);
                    loop_.post([this, ptr, session, version, parsed = std::move(parsed)]() mutable {
                        if (!live(ptr) || ptr->session != session ||
                            session->document->version() != version)
                            return;
                        ptr->parsed = std::move(parsed);
                        ptr->preview_version = version;
                        ptr->preview_layout_version = ~std::uint64_t{0};
                        redraw();
                    });
                } catch (const std::exception& e) {
                    auto error = std::string(e.what());
                    loop_.post([this, ptr, session, version, error] {
                        if (!live(ptr) || ptr->session != session ||
                            session->document->version() != version)
                            return;
                        ptr->status = "Preview failed: " + error;
                        ptr->parsed = {};
                        ptr->preview_version = version;
                        ptr->preview_layout_version = ~std::uint64_t{0};
                        redraw();
                    });
                }
            });
        }
        if (v.preview_version != version) {
            r.draw_text("Preparing preview…", bounds.x + 24, bounds.y + 24, 14, palette_.muted,
                        bounds.width - 48);
            return;
        }
        const float available = std::max(30.F, bounds.width - 60);
        if (v.preview_layout_version != version || v.preview_width != available ||
            v.preview_scale != r.scale()) {
            v.preview_pieces.clear();
            v.preview_block_y.clear();
            const auto embedded = parse_tasks(session->document->text());
            float y = 24;
            for (const auto& block : v.parsed.blocks) {
                v.preview_block_y.push_back(y);
                if (block.kind == BlockKind::code && block.source_begin) {
                    const auto task =
                        std::find_if(embedded.blocks.begin(), embedded.blocks.end(),
                                     [&](const TaskBlock& candidate) {
                                         return candidate.begin == *block.source_begin;
                                     });
                    if (task != embedded.blocks.end()) {
                        PreviewPiece card;
                        card.task_id = task->task.id;
                        card.text = task->task.title;
                        card.task_checked = task->task.done;
                        if (task->task.target)
                            card.text += "   ·   " + *task->task.target;
                        card.x = 30;
                        card.y = y;
                        card.width = available;
                        card.height = 38;
                        v.preview_pieces.push_back(std::move(card));
                        y += 52;
                        continue;
                    }
                }
                const bool code = block.kind == BlockKind::code;
                const float size = block.kind == BlockKind::heading
                                       ? std::max(18.F, 32.F - static_cast<float>(block.level) * 3)
                                       : 16;
                const float line_height = size * 1.6F;
                const bool list_item = block.kind == BlockKind::list_item;
                const float indent =
                    list_item && block.level > 1
                        ? std::min((block.level - 1) * 20.F, std::max(0.F, available - 60))
                        : 0;
                const float content_start = indent + (block.task_checked ? 24.F : 0.F);
                float x = content_start;
                if (block.task_checked) {
                    PreviewPiece marker;
                    marker.x = 30 + indent;
                    marker.y = y + 3;
                    marker.width = marker.height = 14;
                    marker.task_checked = block.task_checked;
                    marker.task_marker = block.task_marker;
                    v.preview_pieces.push_back(std::move(marker));
                }
                if (block.kind == BlockKind::rule) {
                    v.preview_pieces.push_back({{},
                                                {},
                                                0,
                                                30,
                                                y,
                                                available,
                                                1,
                                                16,
                                                ui::Typeface::proportional,
                                                false,
                                                true});
                    y += 22;
                    continue;
                }
                auto newline = [&] {
                    x = content_start;
                    y += line_height;
                };
                for (const auto& run : block.runs) {
                    if (run.flags & RunFlag::image) {
                        if (x > content_start)
                            newline();
                        float height = 160;
                        auto path = image_path(v, run.target);
                        if (!path)
                            height = 32;
                        else if (auto found = images_.find(path->string());
                                 found != images_.end() && found->second.loaded) {
                            const auto& p = found->second;
                            if (!p.w || !p.h)
                                height = 32;
                            else
                                height = std::min(360.F, std::min(available - content_start,
                                                                  static_cast<float>(p.w)) *
                                                             static_cast<float>(p.h) /
                                                             static_cast<float>(p.w)) +
                                         16;
                        }
                        v.preview_pieces.push_back({run.text, run.target, run.flags,
                                                    30 + content_start, y,
                                                    available - content_start, height, size,
                                                    ui::Typeface::proportional, true, false});
                        y += height;
                        continue;
                    }
                    const auto face =
                        code || (run.flags & RunFlag::inline_code) ? ui::Typeface::monospace
                        : (run.flags & RunFlag::strong) && (run.flags & RunFlag::emphasis)
                            ? ui::Typeface::bold_italic
                        : (run.flags & RunFlag::strong) || block.kind == BlockKind::heading
                            ? ui::Typeface::bold
                        : (run.flags & RunFlag::emphasis) ? ui::Typeface::italic
                                                          : ui::Typeface::proportional;
                    auto width = [&](std::string_view text) {
                        return r.fonts()
                                   .layout(text, size, r.scale(), 0, ui::Ellipsis::end, face)
                                   .width /
                               r.scale();
                    };
                    for (std::size_t at = 0; at < run.text.size();) {
                        if (run.text[at] == '\n') {
                            newline();
                            ++at;
                            continue;
                        }
                        if (run.text[at] == '\r') {
                            ++at;
                            continue;
                        }
                        auto end = at + 1;
                        const bool whitespace = run.text[at] == ' ' || run.text[at] == '\t';
                        while (end < run.text.size() && run.text[end] != '\n' &&
                               run.text[end] != '\r' &&
                               ((run.text[end] == ' ' || run.text[end] == '\t') == whitespace))
                            ++end;
                        std::string token = run.text.substr(at, end - at);
                        at = end;
                        if (token.find('\t') != std::string::npos) {
                            std::string expanded;
                            for (char c : token)
                                if (c == '\t')
                                    expanded += "    ";
                                else
                                    expanded += c;
                            token = std::move(expanded);
                        }
                        if (!code && whitespace)
                            token = " ";
                        float extent = width(token);
                        if (x > content_start && x + extent > available)
                            newline();
                        if (!code && whitespace && x == content_start)
                            continue;
                        // Split long tokens only at grapheme boundaries, using measured widths.
                        Document graphemes(token);
                        std::size_t begin = 0;
                        while (begin < token.size()) {
                            const auto remaining = std::string_view(token).substr(begin);
                            std::size_t finish = token.size();
                            if (width(remaining) > available - x) {
                                finish = graphemes.next_grapheme(begin);
                                for (auto next = graphemes.next_grapheme(finish);
                                     next > finish && next <= token.size();
                                     next = graphemes.next_grapheme(finish)) {
                                    if (width(std::string_view(token).substr(begin, next - begin)) >
                                        available - x)
                                        break;
                                    finish = next;
                                }
                            }
                            const auto part = token.substr(begin, finish - begin);
                            extent = width(part);
                            v.preview_pieces.push_back(
                                {part, run.target, run.flags, 30 + x, y, extent, line_height, size,
                                 face, false, false, code, block.kind == BlockKind::heading});
                            x += extent;
                            begin = finish;
                            if (begin < token.size())
                                newline();
                        }
                    }
                }
                y += line_height + (list_item ? 4 : 14);
            }
            v.preview_height = y;
            v.preview_width = available;
            v.preview_scale = r.scale();
            v.preview_layout_version = version;
            trace_event({{"event", "preview_ready"}, {"blocks", v.parsed.blocks.size()}});
        }
        if (v.pending_anchor) {
            const bool top = *v.pending_anchor == "#";
            const auto heading = find_heading(v.parsed, *v.pending_anchor);
            if (top) {
                v.preview_scroll = 0;
                v.status.clear();
            } else if (heading && *heading < v.preview_block_y.size()) {
                v.preview_scroll = std::max(0.F, v.preview_block_y[*heading] - 24);
                v.status.clear();
            } else {
                v.status = "Heading not found: " + *v.pending_anchor;
            }
            trace_event({{"event", "anchor_navigation"},
                         {"found", top || heading.has_value()},
                         {"scroll", v.preview_scroll}});
            v.pending_anchor.reset();
        }
        v.preview_scroll =
            std::clamp(v.preview_scroll, 0.F, std::max(0.F, v.preview_height - bounds.height + 24));
        r.push_clip(bounds);
        for (const auto& piece : v.preview_pieces) {
            const float x = bounds.x + piece.x, y = bounds.y + piece.y - v.preview_scroll;
            if (y + piece.height < bounds.y || y > bounds.y + bounds.height)
                continue;
            if (piece.rule) {
                r.fill_rect({x, y, piece.width, 1}, palette_.raised);
                continue;
            }
            if (!piece.task_id.empty()) {
                auto* ptr = &v;
                index_tasks();
                const auto entry = std::find_if(
                    task_entries_.begin(), task_entries_.end(),
                    [&](const TaskViewEntry& item) { return item.task.id == piece.task_id; });
                const auto label =
                    piece.text +
                    (entry != task_entries_.end() && entry->blocked ? " · Blocked" : "");
                auto activate = [this, ptr, id = piece.task_id, session, version](auto kind) {
                    if (!live(ptr))
                        return;
                    if (ptr->session != session || session->document->version() != version) {
                        ptr->status = "The note changed. Click the refreshed task again.";
                        return;
                    }
                    task_action(*ptr, {kind, id, {}});
                };
                const ui::Rect row{x, y, piece.width, piece.height};
                button(v, r, row, "",
                       [activate] { activate(TaskViewActionKind::Edit); });
                v.buttons.back().first = v.buttons.back().first.intersect(bounds);
                if (auto* frame = ui::AccessibleFrame::current())
                    for (auto it = frame->nodes.rbegin(); it != frame->nodes.rend(); ++it)
                        if (it->role == rummage::core::AccessibleRole::button) {
                            it->name = "Edit task: " + label;
                            break;
                        }
                const bool checked = piece.task_checked.value_or(false);
                draw_task_card(r, row, palette_, label, checked);
                const auto hit = task_card_checkbox(row).intersect(bounds);
                auto toggle = [activate] { activate(TaskViewActionKind::ToggleDone); };
                v.buttons.emplace_back(hit, toggle);
                rummage::core::AccessibleNode node;
                node.id = "task-completed-" + piece.task_id;
                node.name = "Completed: " + piece.text;
                node.role = rummage::core::AccessibleRole::check_box;
                node.checkable = true;
                node.checked = checked;
                node.perform = [this, toggle](const rummage::core::AccessibleEdit& event) {
                    if (event.kind != rummage::core::AccessibleEdit::Kind::activate)
                        return false;
                    toggle();
                    redraw();
                    return true;
                };
                r.accessible(std::move(node), hit);
                continue;
            }
            if (piece.task_checked) {
                r.draw_box({x, y, piece.width, piece.height},
                           {.fill = ui::Color::rgba(0),
                            .radius = ui::Corners::all(2),
                            .border_width = 1,
                            .border = *piece.task_checked ? palette_.accent : palette_.muted});
                if (*piece.task_checked)
                    draw_icon(r, {x, y, piece.width, piece.height}, Icon::check, palette_.accent,
                              palette_.icon_style);
                if (piece.task_marker) {
                    auto* ptr = &v;
                    const auto offset = *piece.task_marker;
                    const ui::Rect hit{x - 4, std::max(y - 4, bounds.y), 22,
                                       std::max(0.F, std::min(y + 18, bounds.bottom()) -
                                                         std::max(y - 4, bounds.y))};
                    auto toggle = [this, ptr, session, version, offset] {
                        if (!live(ptr))
                            return;
                        if (ptr->session != session || session->document->version() != version ||
                            !task_writable(*ptr, session))
                            return;
                        const auto source = session->document->text();
                        if (offset >= source.size() ||
                            (source[offset] != ' ' && source[offset] != 'x' &&
                             source[offset] != 'X'))
                            return;
                        task_replace(session, offset, offset + 1,
                                     source[offset] == ' ' ? "x" : " ");
                    };
                    v.buttons.emplace_back(hit, toggle);
                    rummage::core::AccessibleNode node;
                    node.id = "checklist-" + std::to_string(offset);
                    node.name = "Toggle checklist item";
                    node.role = rummage::core::AccessibleRole::check_box;
                    node.checkable = true;
                    node.checked = *piece.task_checked;
                    node.perform = [this, toggle](const rummage::core::AccessibleEdit& event) {
                        if (event.kind != rummage::core::AccessibleEdit::Kind::activate)
                            return false;
                        toggle();
                        redraw();
                        return true;
                    };
                    r.accessible(std::move(node), hit);
                }
                continue;
            }
            if (piece.is_image) {
                float image_y = y;
                image(v, r, {piece.text, piece.flags, piece.target}, x, image_y, piece.width);
                continue;
            }
            const auto color =
                (piece.flags & RunFlag::link) || piece.heading ? palette_.accent : palette_.text;
            if (piece.code || (piece.flags & RunFlag::inline_code))
                r.fill_rect({x - 2, y - 2, piece.width + 4, piece.height}, palette_.panel);
            r.draw_text(piece.text, x, y, piece.size, color, 0, ui::Ellipsis::end, piece.face);
            if (piece.flags & RunFlag::strike)
                r.fill_rect({x, y + piece.size * .6F, piece.width, 1}, palette_.muted);
            if (piece.flags & RunFlag::link) {
                r.fill_rect({x, y + piece.size + 2, piece.width, 1}, palette_.accent);
                const float left = std::max(x, bounds.x), top = std::max(y, bounds.y),
                            right = std::min(x + piece.width, bounds.x + bounds.width),
                            bottom = std::min(y + piece.height, bounds.y + bounds.height);
                if (right > left && bottom > top) {
                    auto* ptr = &v;
                    auto target = piece.target;
                    v.buttons.emplace_back(
                        ui::Rect{left, top, right - left, bottom - top}, [this, ptr, target] {
                            std::string url = target;
                            if (!target.starts_with("https://") && !target.starts_with("http://")) {
                                if (target.find(':') != std::string::npos) {
                                    ptr->status = "Unsupported link scheme";
                                    return;
                                }
                                if (target.starts_with('#')) {
                                    ptr->pending_anchor = target;
                                    redraw();
                                    return;
                                }
                                const auto fragment = target.find('#');
                                const auto local = (ptr->session->note.path.parent_path() /
                                                    decode_uri(target.substr(0, fragment)))
                                                       .lexically_normal();
                                const auto ext = lower(local.extension().string());
                                const auto relative = local.lexically_relative(library_.root());
                                const bool library_note =
                                    !relative.empty() && (*relative.begin() == "Journal" ||
                                                          *relative.begin() == "Notebooks");
                                if (library_note && (ext == ".md" || ext == ".markdown")) {
                                    follow_note_link(*ptr, local,
                                                     fragment == std::string::npos
                                                         ? ""
                                                         : target.substr(fragment));
                                    return;
                                }
                                url = local.string();
                            }
                            tool_worker_.post([url] {
                                ProcessRequest request;
                                request.argv = {"xdg-open", url};
                                request.timeout = 5s;
                                run_process(request);
                            });
                        });
                }
            }
        }
        r.pop_clip();
    }

    void notebook_sidebar(View& v, ui::Renderer& r, float height) {
        auto* ptr = &v;
        const bool tree = v.query.empty() && v.notebook != "Journal";
        const bool journal = v.query.empty() && v.notebook == "Journal";
        r.fill_background({0, 116, 256, height - 146}, palette_.panel);
        r.fill_rect({255, 116, 1, height - 146}, mix_color(palette_.panel, palette_.muted, .14F));
        if (tree) {
            button(v, r, {12, 128, 188, 30}, v.section.empty() ? "Unfiled pages" : v.section,
                   [this, ptr] { toggle_menu(*ptr, View::Menu::sections); },
                   v.menu == View::Menu::sections, {}, false, 18);
            draw_icon(r, {174, 135, 16, 16}, Icon::chevron_down, palette_.muted, icon_style_);
            button(v, r, {206, 128, 36, 30}, action_label("new_section", "New section"),
                   [this, ptr] { new_section(*ptr); }, false, Icon::new_section);
            button(
                v, r, {12, 166, 36, 30}, "New page", [this, ptr] { new_note(*ptr); }, false,
                Icon::new_note);
            button(
                v, r, {208, 166, 36, 30}, "Page actions",
                [this, ptr] { toggle_menu(*ptr, View::Menu::pages); }, v.menu == View::Menu::pages,
                Icon::more);
        } else {
            r.draw_text(journal ? "JOURNAL" : "SEARCH RESULTS", 20, 137, 11, palette_.muted, 216);
            button(
                v, r, {208, 128, 36, 30}, "New page", [this, ptr] { new_note(*ptr); }, false,
                Icon::new_note);
        }
        std::vector<PageTreeRow> rows;
        if (tree)
            rows = page_tree(notes_, v.notebook, v.section, v.collapsed_pages);
        else {
            for (const auto& note : notes_)
                if (journal ? note.notebook == v.notebook
                            : v.search_matches.contains(note.path.string()))
                    rows.push_back({&note, 0, false});
            if (journal)
                std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
                    return a.note->created > b.note->created;
                });
        }
        std::size_t groups = 0;
        std::string previous_day;
        if (journal)
            for (const auto& row : rows) {
                const auto day = short_date(row.note->created).substr(0, 10);
                if (day != previous_day) {
                    ++groups;
                    previous_day = day;
                }
            }
        previous_day.clear();
        const float list_top = tree ? 206.F : 166.F;
        const float row_height = tree ? 64.F : 86.F;
        const float list_height = std::max(1.F, height - list_top - 44);
        v.page_list_rect = {0, list_top, 256, list_height};
        v.page_rows.clear();
        v.page_context_rows.clear();
        v.list_scroll = std::clamp(v.list_scroll, 0.F,
            std::max(0.F, static_cast<float>(rows.size()) * row_height +
                          static_cast<float>(groups) * 28 - list_height));
        r.push_clip(v.page_list_rect);
        float y = list_top + 2 - v.list_scroll;
        for (const auto& row : rows) {
            const auto& note = *row.note;
            if (journal) {
                const auto day = short_date(note.created).substr(0, 10);
                if (day != previous_day) {
                    if (y + 28 > list_top && y < height - 44)
                        r.draw_text(day, 22, y + 5, 11, palette_.accent, 210);
                    y += 28;
                    previous_day = day;
                }
            }
            if (y + row_height - 8 > list_top && y < height - 44) {
                const bool selected = v.session && v.session->note.id == note.id;
                const float indent = tree ? static_cast<float>(std::min<std::size_t>(row.depth, 6)) * 14 : 0;
                const ui::Rect card{12 + indent, y, 232 - indent, row_height - 8};
                const auto hit = card.intersect(v.page_list_rect);
                const bool hovered = v.pointer_inside && inside(card, v.pointer_x, v.pointer_y);
                if (selected || hovered)
                    r.draw_box(card, {.fill = mix_color(palette_.raised, palette_.accent,
                                                        selected ? .12F : .04F),
                                      .radius = ui::Corners::all(5)});
                if (selected)
                    r.draw_box({card.x, card.y + 12, 3, card.height - 24},
                               {.fill = palette_.accent, .radius = ui::Corners::all(1.5F)});
                const float text_x = tree ? 44 + indent : 22;
                r.draw_text(note.title, text_x, y + 10, 14,
                            selected ? palette_.accent : palette_.text, 204 - text_x);
                if (tree) {
                    std::string snippet = note.body.substr(0, 120);
                    std::replace(snippet.begin(), snippet.end(), '\n', ' ');
                    r.draw_text(snippet.empty() ? "Empty page" : snippet, text_x, y + 34, 11,
                                palette_.muted, 236 - text_x);
                } else {
                    r.draw_text(journal ? short_date(note.modified)
                                        : note.notebook + (note.section.empty() ? "" : " / " + note.section),
                                text_x, y + 36, 11, palette_.muted, 210);
                    std::string snippet = note.body.substr(0, 120);
                    std::replace(snippet.begin(), snippet.end(), '\n', ' ');
                    r.draw_text(snippet, text_x, y + 54, 11, palette_.muted, 210);
                }
                const auto select = [this, ptr, note] { select_note(*ptr, note); };
                v.buttons.emplace_back(hit, select);
                v.tooltips.emplace_back(hit, "Open page: " + note.title);
                rummage::core::AccessibleNode node;
                node.id = "page-" + note.id;
                node.name = note.title;
                node.role = rummage::core::AccessibleRole::button;
                node.selected = selected;
                node.perform = [this, ptr, select](const rummage::core::AccessibleEdit& event) {
                    if (!live(ptr) || event.kind != rummage::core::AccessibleEdit::Kind::activate)
                        return false;
                    select();
                    return true;
                };
                r.accessible(std::move(node), hit);
                v.page_context_rows.emplace_back(hit, note.id);
                button(v, r, {210, y + 4, 30, 30}, "Page actions: " + note.title,
                       [this, ptr, note, y] { open_page_menu(*ptr, note, 210, y + 34); },
                       false, Icon::more);
                v.buttons.back().first = v.buttons.back().first.intersect(v.page_list_rect);
                if (tree) {
                    // The disclosure remains a click target, not a drag handle.
                    v.page_rows.emplace_back(
                        ui::Rect{text_x - 2, y, 210 - (text_x - 2), row_height - 8}.intersect(v.page_list_rect), note.id);
                    if (row.children) {
                        const bool collapsed = v.collapsed_pages.contains(note.id);
                        button(v, r, {16 + indent, y + 6, 24, 24},
                               (collapsed ? "Expand subpages: " : "Collapse subpages: ") + note.title,
                               [this, ptr, id = note.id] {
                                   if (!ptr->collapsed_pages.erase(id))
                                       ptr->collapsed_pages.insert(id);
                                   redraw();
                               }, false, collapsed ? Icon::chevron_down : Icon::chevron_up);
                        v.buttons.back().first = v.buttons.back().first.intersect(v.page_list_rect);
                    }
                    if (v.page_dragging && v.pressed_page != note.id && hovered) {
                        if (v.pointer_y < card.y + 16 || v.pointer_y > card.bottom() - 16) {
                            const float line_y = v.pointer_y < card.y + 16 ? card.y : card.bottom();
                            r.fill_rect({card.x, line_y, card.width, 2}, palette_.accent);
                        } else
                            r.draw_box(card, {.fill = ui::Color::rgba(0), .radius = ui::Corners::all(8),
                                              .border_width = 2, .border = palette_.accent});
                    }
                }
            }
            y += row_height;
        }
        if (rows.empty()) {
            r.draw_text(library_loaded_ ? (tree ? "No pages in this section." : "A place for your thoughts.")
                                       : "Discovering notes…", 22, list_top + 19, 13, palette_.muted, 210);
            r.draw_text(library_loaded_ ? "Create a page with Ctrl+N."
                                       : "You can keep writing while notes load.",
                        22, list_top + 44, 12, palette_.muted, 210);
        }
        r.pop_clip();
    }

    std::string page_breadcrumb(const View& v) const {
        if (!v.session)
            return v.notebook;
        const auto& note = v.session->note;
        std::string path = note.notebook;
        if (!note.section.empty())
            path += " / " + note.section;
        std::vector<std::string> parents;
        auto id = note.parent_id;
        std::set<std::string> seen;
        while (!id.empty() && seen.insert(id).second) {
            const auto parent = std::find_if(notes_.begin(), notes_.end(),
                [&](const Note& candidate) { return candidate.id == id; });
            if (parent == notes_.end())
                break;
            parents.push_back(parent->title);
            id = parent->parent_id;
        }
        for (auto it = parents.rbegin(); it != parents.rend(); ++it)
            path += " / " + *it;
        return path;
    }

    void draw_tooltip(View& v, ui::Renderer& r, float width, float height) {
        std::string shown;
        if (v.tooltips_enabled && !v.help && !v.tab_dragging && !v.page_dragging && v.pointer_inside) {
            for (auto it = v.tooltips.rbegin(); it != v.tooltips.rend(); ++it) {
                const auto& [rect, label] = *it;
                if (!inside(rect, v.pointer_x, v.pointer_y))
                    continue;
                const float tw = std::min(width - 24,
                    r.fonts().layout(label, 12, r.scale()).width / r.scale() + 20);
                const float y = rect.bottom() + 36 <= height ? rect.bottom() + 6
                                                            : std::max(8.F, rect.y - 34);
                const ui::Rect tip{std::clamp(rect.x, 12.F, width - tw - 12), y, tw, 28};
                r.draw_shadow(tip, ui::Corners::all(5), 4, palette_.background);
                r.draw_box(tip, {.fill = palette_.raised, .radius = ui::Corners::all(5),
                                 .border_width = 1, .border = palette_.muted});
                r.draw_text(label, tip.x + 10, tip.y + 6, 12, palette_.text, tw - 20);
                shown = label;
                break;
            }
        }
        if (shown != v.shown_tooltip) {
            v.shown_tooltip = shown;
            if (!shown.empty())
                trace_event({{"event", "tooltip_shown"}, {"label", shown}, {"scratch", v.scratch}});
        }
    }

    void draw(View& v, ui::Renderer& r, ui::Rect bounds) {
        ui::AccessibleFrame accessible(accessibility_.active());
        v.buttons.clear();
        v.tooltips.clear();
        r.fill_background(bounds, palette_.background);
        float width = bounds.width, height = bounds.height;
        auto* ptr = &v;
        r.fill_background({0, 0, width, v.scratch ? 134.F : 116.F}, palette_.panel);
        auto note_title = [&](float x, float y, float size) {
            const ui::Rect title_rect{x, y, width - x - 64, 36};
            const bool hovered = v.pointer_inside && inside(title_rect, v.pointer_x, v.pointer_y);
            r.draw_text(v.session ? v.session->title() : "Untitled", x, y + 5, size,
                        hovered ? palette_.accent : palette_.text, title_rect.width);
            if (v.session) {
                v.buttons.emplace_back(title_rect, [this, ptr] { rename(*ptr); });
                v.tooltips.emplace_back(title_rect, action_label("rename", "Edit title"));
                button(
                    v, r, {width - 50, y + 2, 34, 30}, "Edit title", [this, ptr] { rename(*ptr); },
                    false, Icon::rename);
            }
        };
        r.draw_text(v.scratch ? "Scratch" : "NoTaker", 20, 17, v.scratch ? 14 : 18, palette_.text);
        const auto separator = mix_color(palette_.panel, palette_.muted, .16F);
        if (!v.scratch) {
            r.fill_rect({16, 55, width - 32, 1}, separator);
            r.fill_rect({0, 115, width, 1}, separator);
        }
        if (v.scratch) {
            button(
                v, r, {width - 160, 8, 32, 32}, "Settings", [this, ptr] { open_settings(*ptr); },
                v.settings_open, Icon::settings);
            button(
                v, r, {width - 122, 8, 32, 32}, "New capture", [this, ptr] { new_note(*ptr); },
                false, Icon::new_note);
            button(
                v, r, {width - 84, 8, 32, 32}, "Open in main window",
                [this, ptr] {
                    auto session = ptr->session;
                    open(false);
                    for (auto& main : views_)
                        if (!main->scratch) {
                            main->notebook = session->note.notebook;
                            attach(*main, session);
                            break;
                        }
                },
                false, Icon::open);
            button(v, r, {width - 46, 8, 28, 30}, "Close scratch window",
                   [ptr] { ptr->window->close(); }, false, Icon::close);
            if (!v.showing_tasks) {
                button(
                    v, r, {16, height < 280 ? 44.F : 50.F, width - 32, 32}, "Save to: " + v.notebook,
                    [this, ptr] { toggle_menu(*ptr, View::Menu::scratch_notebooks); },
                    v.menu == View::Menu::scratch_notebooks, {}, false, 28);
                v.tooltips.back().second = "Choose a notebook to start a new capture; the current note stays where it is";
                draw_icon(r, {width - 44, height < 280 ? 51.F : 57.F, 18, 18}, Icon::chevron_down, palette_.muted,
                          icon_style_);
                note_title(20, height < 280 ? 76.F : 94.F, 16);
            }
            const float mode_y = height < 280 ? 110.F : 136.F;
            float editor_top = height < 280 ? 112.F : 138.F;
            if (!v.showing_tasks && markdown_path(v.session->note.path)) {
                const float controls_x = mode_selector(v, r, 16, mode_y);
                editor_top = mode_y + 38;
                if (!v.preview || v.editing_formatted) {
                    if (height < 300)
                        formatting_controls(v, r, controls_x, mode_y, width - controls_x - 16);
                    else {
                        formatting_controls(v, r, 16, editor_top, width - 32);
                        editor_top += 38;
                    }
                }
            }
            v.editor_rect = {0, editor_top, width, std::max(1.F, height - editor_top - 34)};
        } else {
            button(
                v, r, {140, 8, 92, 40}, "Notes",
                [this, ptr] {
                    ptr->showing_tasks = false;
                    ptr->task_view.drag_id.clear();
                    ptr->panel_lines.clear();
                    ptr->status.clear();
                    seat_.update_text_input();
                },
                !v.showing_tasks, Icon::notebook, true, 0, {}, true, true);
            button(
                v, r, {240, 8, 88, 40}, "Tasks", [this, ptr] { show_tasks(*ptr, false); },
                v.showing_tasks && !v.task_view.calendar, Icon::tasks, true, 0, {}, true, true);
            button(
                v, r, {336, 8, 112, 40}, "Calendar", [this, ptr] { show_tasks(*ptr, true); },
                v.showing_tasks && v.task_view.calendar, Icon::calendar, true, 0, {}, true, true);
            button(
                v, r, {width - 136, 12, 34, 30}, "Scratch",
                [this, ptr] {
                    activation_.request(display_.seat(), seat_.input_serial(),
                                        ptr->window->surface(),
                                        [this](std::string token) { open(true, token); });
                },
                false, Icon::rename);
            button(
                v, r, {width - 92, 12, 34, 30}, "Settings", [this, ptr] { open_settings(*ptr); },
                v.settings_open, Icon::settings);
            button(
                v, r, {width - 50, 12, 30, 30}, "Close window", [ptr] { ptr->window->close(); },
                false, Icon::close);
            if (!v.showing_tasks) {
                button(
                    v, r, {16, 70, 36, 34}, "New notebook", [this, ptr] { new_book(*ptr); }, false,
                    Icon::new_notebook);
                notebook_tabs(v, r, width);
                button(
                    v, r, {width - 52, 70, 36, 34}, "New note in " + v.notebook,
                    [this, ptr] { new_note(*ptr); }, false, Icon::new_note);
            }
            if (!v.showing_tasks) {
                notebook_sidebar(v, r, height);
                note_title(284, 131, 23);
                if (v.session) {
                    auto stamp = v.session->note.created.empty()
                                     ? "New note"
                                     : short_date(v.session->note.created);
                    r.draw_text(page_breadcrumb(v) + "   /   " + stamp, 285, 168, 12, palette_.muted,
                                width - 330);
                }
                const bool markdown = markdown_path(v.session->note.path);
                float tx = markdown ? mode_selector(v, r, 282, 200) : 282;
                auto toolbutton = [&](const std::string& label, Icon icon, std::function<void()> action) {
                    button(v, r, {tx, 200, 30, 30}, label, std::move(action), false, icon);
                    tx += 38;
                };
                toolbutton(action_label("check", "Check code"), Icon::check,
                           [this, ptr] { tool(*ptr, false); });
                toolbutton(action_label("format", "Format all code blocks"), Icon::format,
                           [this, ptr] { tool(*ptr, true); });
                toolbutton(action_label("history", "Revision history"), Icon::history,
                           [this, ptr] { history(*ptr); });
                toolbutton("Move page to notebook", Icon::move, [this, ptr] { move_note(*ptr); });
                toolbutton("Move page to trash", Icon::trash, [this, ptr] { trash_note(*ptr); });
                const bool editing_markdown = markdown && (!v.preview || v.editing_formatted);
                if (editing_markdown)
                    formatting_controls(v, r, 282, 240, width - 300);
                const float editor_top = editing_markdown ? 284.F : 244.F;
                v.editor_rect = {268, editor_top, width - 280, height - editor_top - 38};
            }
        }
        if (v.showing_tasks) {
            index_tasks();
            const float y = v.scratch ? 50.F : 70.F;
            button(v, r, {16, y, 110, 30}, "New task", [this, ptr] { new_task(*ptr); });
            if (!v.scratch)
                r.draw_text("In: " + (v.session ? v.session->note.title : "Current note"), 138,
                            y + 8, 12, palette_.muted, width - 320);
            if (!task_errors_.empty())
                button(v, r, {width - 160, y, 144, 30},
                       std::to_string(task_errors_.size()) + " task issues", [this, ptr] {
                           index_tasks();
                           ptr->panel_title = "Task source issues";
                           ptr->panel_lines = task_errors_;
                           ptr->panel_actions.clear();
                           ptr->panel_scroll = 0;
                           ptr->apply_pending = {};
                       });
        }
        if (v.showing_tasks) {
            v.editor_rect = {16, v.scratch ? 98.F : 124.F, width - 32,
                             height - (v.scratch ? 136.F : 162.F)};
        }

        float panel_height = 0;
        if (!v.panel_lines.empty()) {
            panel_height = std::min({230.F, height * .35F, std::max(0.F, v.editor_rect.height)});
            v.editor_rect.height -= panel_height;
            float top = height - 32 - panel_height;
            r.fill_background({v.editor_rect.x, top, width - v.editor_rect.x, panel_height},
                              palette_.panel);
            r.draw_text(v.panel_title, v.editor_rect.x + 16, top + 12, 12, palette_.accent,
                        width - v.editor_rect.x - 180);
            button(v, r, {width - 54, top + 5, 34, 28}, "Close panel", [ptr] {
                ptr->tool_cancel.request_stop();
                ++ptr->tool_generation;
                ptr->panel_lines.clear();
                ptr->apply_pending = {};
            }, false, Icon::close);
            if (v.apply_pending)
                button(v, r, {width - 144, top + 5, 82, 28}, "Apply", [ptr] {
                    auto action = ptr->apply_pending;
                    if (action)
                        action();
                });
            r.push_clip({v.editor_rect.x, top + 42, width - v.editor_rect.x, panel_height - 45});
            for (std::size_t i = 0; i < v.panel_lines.size(); ++i) {
                float y = top + 44 + static_cast<float>(i) * 22 - v.panel_scroll;
                if (y < top + 40 || y + 22 > height - 32)
                    continue;
                auto& line = v.panel_lines[i];
                r.draw_text(line, v.editor_rect.x + 16, y, 12,
                            line.starts_with("−")
                                ? palette_.error
                                : (line.starts_with("+") ? palette_.accent : palette_.text),
                            width - v.editor_rect.x - 32, ui::Ellipsis::end,
                            ui::Typeface::monospace);
                if (i < v.panel_actions.size())
                    v.buttons.emplace_back(
                        ui::Rect{v.editor_rect.x, y, width - v.editor_rect.x, 22},
                        v.panel_actions[i]);
            }
            r.pop_clip();
        }
        if (v.showing_tasks) {
            index_tasks();
            draw_task_view(
                v.task_view, task_entries_, v.editor_rect, r, palette_,
                [this, &v, &r](ui::Rect rect, std::string text, std::function<void()> action,
                               bool selected) {
                    button(v, r, rect, text, std::move(action), selected);
                },
                [this, ptr](TaskViewAction action) { task_action(*ptr, std::move(action)); });
        } else if (v.editor) {
            v.editor->focused = seat_.keyboard_surface() == v.window->surface() && !v.prompt &&
                                !v.task_form && !v.theme_open && !v.settings_open && !v.table_picker &&
                                v.menu == View::Menu::none;
            if (v.preview && v.editing_formatted) {
                v.formatted->editor.focused = v.editor->focused;
                v.formatted->draw(r, v.editor_rect, palette_);
            } else if (v.preview)
                preview(v, r, v.editor_rect);
            else
                v.editor->draw(r, v.editor_rect, palette_);
        }
        r.fill_background({0, height - 30, width, 30}, palette_.panel);
        std::string status =
            v.status.empty() ? (v.session ? v.session->status : "Ready") : v.status;
        if (v.showing_tasks && v.task_undo_session &&
            (v.task_undo_session->dirty() || v.task_undo_session->saving ||
             v.task_undo_session->conflict))
            status = v.task_undo_session->note.title + ": " + v.task_undo_session->status;
        const bool offer_formatters =
            !formatter_offer_dismissed_ && !(v.session && v.session->importing);
        const bool compact_status = width < 480;
        r.draw_text(
            status, 16, height - 22, 11, palette_.muted,
            std::max(0.F, width - (offer_formatters ? (compact_status ? 104.F : 220.F) : 150.F)));
        if (v.session && v.session->importing)
            button(v, r, {width - 130, height - 29, 116, 27}, "Cancel import", [this, ptr] {
                ptr->session->import_cancel.request_stop();
                ptr->status = "Cancelling import…";
                redraw();
            });
        else if (offer_formatters) {
            const float action_width = compact_status ? 32.F : 144.F;
            button(
                v, r, {width - action_width - 54, height - 28, action_width, 26},
                "Find formatters…",
                [this, ptr] {
                    open_settings(*ptr, SettingsTab::code);
                    scan_formatter_settings(ptr->settings);
                    redraw();
                },
                false, compact_status ? std::optional{Icon::format} : std::nullopt);
            button(
                v, r, {width - 46, height - 28, 30, 26}, "Dismiss formatter suggestion",
                [this] {
                    formatter_offer_dismissed_ = true;
                    config();
                    redraw();
                },
                false, Icon::close);
        } else if (v.session)
            r.draw_text(std::to_string(v.session->document->line_count()) + " lines", width - 110,
                        height - 22, 11, palette_.muted, 100);
        menu_overlay(v, r, width, height);
        if (v.task_form)
            v.tooltips.clear();
        draw_task_form(v, r, width, height);
        if (v.settings_open) {
            v.tooltips.clear();
            v.settings_first_button = v.buttons.size();
            draw_settings_view(
                v.settings, r, palette_, width, height,
                [this, ptr, &r](ui::Rect rect, std::string label, std::function<void()> callback,
                                bool selected) {
                    button(
                        *ptr, r, rect, label,
                        [this, ptr, callback = std::move(callback)] {
                            if (live(ptr) && ptr->settings_open && !settings_saving_)
                                callback();
                        },
                        selected);
                },
                [this, ptr](SettingsAction action) { settings_action(*ptr, std::move(action)); });
        }
        if (v.theme_open) {
            v.tooltips.clear();
            const auto dialog_generation = v.theme_dialog_generation;
            v.theme_first_button = v.buttons.size();
            draw_theme_view(
                v.theme_view, v.theme_draft, r, palette_, width, height,
                [this, ptr, &r, dialog_generation](ui::Rect rect, std::string label,
                                                   std::function<void()> action, bool selected) {
                    button(
                        *ptr, r, rect, label,
                        [this, ptr, dialog_generation, action = std::move(action)] {
                            if (live(ptr) && ptr->theme_open &&
                                ptr->theme_dialog_generation == dialog_generation)
                                action();
                        },
                        selected);
                },
                [this, ptr, dialog_generation](ThemeViewAction action) {
                    if (live(ptr) && ptr->theme_open &&
                        ptr->theme_dialog_generation == dialog_generation)
                        theme_action(*ptr, std::move(action));
                });
        }
        if (v.prompt) {
            v.tooltips.clear();
            ui::Rect box{std::max(12.F, (width - 440) / 2), std::max(48.F, (height - 150) / 2),
                         std::min(440.F, width - 24), 150};
            if (auto* frame = ui::AccessibleFrame::current())
                frame->dialog(v.prompt_title, box);
            r.draw_box(box, {.fill = palette_.raised,
                             .radius = ui::Corners::all(10),
                             .border_width = 1,
                             .border = palette_.accent});
            r.draw_text(v.prompt_title, box.x + 20, box.y + 18, 16, palette_.text, box.width - 40);
            if (v.prompt_confirmation) {
                r.draw_text(v.session ? v.session->title() : "", box.x + 20, box.y + 52, 14,
                            palette_.muted, box.width - 40);
                v.prompt_first_button = v.buttons.size();
                button(
                    v, r, {box.right() - 186, box.bottom() - 44, 78, 28}, "No",
                    [this, ptr] { finish_confirmation(*ptr, false); }, !v.confirm_yes_focus);
                button(
                    v, r, {box.right() - 98, box.bottom() - 44, 78, 28}, "Yes",
                    [this, ptr] { finish_confirmation(*ptr, true); }, v.confirm_yes_focus);
            } else {
                v.prompt->draw(r, {box.x + 20, box.y + 55, box.width - 40, 40}, 16,
                               {palette_.background, palette_.muted, palette_.text,
                                palette_.selection, palette_.accent});
                r.draw_text("Enter to confirm  ·  Escape to cancel", box.x + 20, box.y + 112, 12,
                            palette_.muted);
            }
        }
        draw_table_picker(v, r, width, height);
        draw_tooltip(v, r, width, height);
        accessibility_.update_window(
            v.scratch ? "scratch" : "main", v.scratch ? "NoTaker Scratch" : "NoTaker",
            std::move(accessible.nodes), seat_.keyboard_surface() == v.window->surface());
    }
};

int run_application(const Options& options) {
    auto current = options;
    std::optional<Options> fallback;
    for (;;) {
        std::optional<LibraryChange> change;
        int result{};
        try {
            fs::create_directories(current.library);
            Instance instance(current.library);
            if (instance.forward(current)) {
                if (current.remember_library)
                    set_default_library(current.library);
                return 0;
            }
            // Destroy the complete app (including its workers and writer lock)
            // before switching. Failed saves leave the original app open.
            Application application(current, instance);
            if (current.remember_library)
                set_default_library(current.library);
            fallback.reset();
            result = application.run();
            change = application.requested_library();
        } catch (const std::exception& e) {
            if (!fallback)
                throw;
            current = *fallback;
            current.remember_library = false;
            current.startup_message = std::string("Could not open the chosen library: ") + e.what();
            fallback.reset();
            continue;
        }
        if (!change)
            return result;
        try {
            if (change->move) {
                Library source(current.library);
                source.copy_library(change->path);
            }
        } catch (const std::exception& e) {
            current.startup_message =
                std::string("Library transfer failed; original retained: ") + e.what();
            current.remember_library = false;
            continue;
        }
        fallback = current;
        current.library = change->path;
        current.startup_message.clear();
        current.remember_library = true;
    }
}
}  // namespace notaker
