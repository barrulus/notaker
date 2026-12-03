#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <notaker/tools.hpp>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace notaker {
namespace {
using Json = nlohmann::json;

std::string file_uri(const std::filesystem::path& path) {
    const auto absolute = std::filesystem::absolute(path).lexically_normal().string();
    const char* hex = "0123456789ABCDEF";
    std::string result = "file://";
    for (unsigned char c : absolute) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~')
            result += static_cast<char>(c);
        else {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
    }
    return result;
}

struct SocketSession {
    int socket{-1}, input{-1}, errors{-1};
    pid_t pid{-1};
    std::string buffer, stderr_text;
    std::deque<Json> notifications;
    std::size_t received{};
    std::size_t limit;
    std::chrono::steady_clock::time_point deadline;
    std::stop_token stop;
    bool reaped{};

    SocketSession(const LspOptions& options, std::stop_token token)
        : limit(options.output_limit),
          deadline(std::chrono::steady_clock::now() + options.timeout),
          stop(token) {
        if (options.argv.empty() || options.argv[0].empty())
            throw std::runtime_error("No language server configured");
        for (const auto& arg : options.argv)
            if (arg.find('\0') != arg.npos)
                throw std::runtime_error("Language server argument contains NUL");
        int sockets[2], inputs[2], errpipe[2];
        if (pipe2(sockets, O_CLOEXEC) < 0)
            throw std::runtime_error(std::strerror(errno));
        if (pipe2(inputs, O_CLOEXEC) < 0) {
            ::close(sockets[0]);
            ::close(sockets[1]);
            throw std::runtime_error(std::strerror(errno));
        }
        if (pipe2(errpipe, O_CLOEXEC) < 0) {
            ::close(sockets[0]);
            ::close(sockets[1]);
            ::close(inputs[0]);
            ::close(inputs[1]);
            throw std::runtime_error(std::strerror(errno));
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, inputs[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, sockets[1], STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, errpipe[1], STDERR_FILENO);
        for (int fd : {sockets[0], sockets[1], inputs[0], inputs[1], errpipe[0], errpipe[1]})
            if (fd > STDERR_FILENO)
                posix_spawn_file_actions_addclose(&actions, fd);
        const auto cwd = options.working_directory.string();
        if (!cwd.empty())
            posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
        posix_spawnattr_t attrs;
        posix_spawnattr_init(&attrs);
        posix_spawnattr_setflags(&attrs, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attrs, 0);
        std::vector<char*> argv;
        for (const auto& arg : options.argv)
            argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        const auto error = posix_spawnp(&pid, argv[0], &actions, &attrs, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attrs);
        ::close(sockets[1]);
        ::close(inputs[0]);
        ::close(errpipe[1]);
        if (error) {
            ::close(sockets[0]);
            ::close(inputs[1]);
            ::close(errpipe[0]);
            pid = -1;
            throw std::runtime_error(options.argv[0] + ": " + std::strerror(error));
        }
        socket = sockets[0];
        input = inputs[1];
        errors = errpipe[0];
        fcntl(socket, F_SETFL, fcntl(socket, F_GETFL) | O_NONBLOCK);
        fcntl(input, F_SETFL, fcntl(input, F_GETFL) | O_NONBLOCK);
        fcntl(errors, F_SETFL, fcntl(errors, F_GETFL) | O_NONBLOCK);
    }

    ~SocketSession() {
        if (socket >= 0)
            ::close(socket);
        if (input >= 0)
            ::close(input);
        if (errors >= 0)
            ::close(errors);
        if (pid > 0 && !reaped) {
            kill(-pid, SIGKILL);
            int status;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
        }
    }

    void alive() {
        if (stop.stop_requested())
            throw std::runtime_error("Language server request cancelled");
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("Language server timed out");
    }

    void send(const Json& message) {
        struct SignalGuard {
            sigset_t original{}, blocked{};
            bool pending_before{};

            SignalGuard() {
                sigemptyset(&blocked);
                sigaddset(&blocked, SIGPIPE);
                sigset_t pending{};
                sigpending(&pending);
                pending_before = sigismember(&pending, SIGPIPE) == 1;
                pthread_sigmask(SIG_BLOCK, &blocked, &original);
            }

            ~SignalGuard() {
                if (!pending_before && sigismember(&original, SIGPIPE) != 1) {
                    timespec zero{};
                    while (sigtimedwait(&blocked, nullptr, &zero) < 0 && errno == EINTR) {
                    }
                }
                pthread_sigmask(SIG_SETMASK, &original, nullptr);
            }
        } guard;

        const auto body = message.dump();
        const auto wire = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        for (std::size_t at = 0; at < wire.size();) {
            alive();
            const auto sent = write(input, wire.data() + at, wire.size() - at);
            if (sent > 0)
                at += static_cast<std::size_t>(sent);
            else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                std::array<pollfd, 3> fds{
                    {{input, POLLOUT, 0}, {socket, POLLIN, 0}, {errors, POLLIN, 0}}};
                poll(fds.data(), fds.size(), 20);
                drain_errors();
                // A server may write notifications while reading a large edit.
                // Drain both directions so full pipes cannot deadlock each other.
                if (fds[1].revents & (POLLIN | POLLHUP)) {
                    std::array<char, 8192> incoming{};
                    const auto count = read(socket, incoming.data(), incoming.size());
                    if (count > 0) {
                        received += static_cast<std::size_t>(count);
                        if (received > limit)
                            throw std::runtime_error(
                                "Language server output exceeded the configured limit");
                        buffer.append(incoming.data(), static_cast<std::size_t>(count));
                    } else if (count == 0) {
                        throw std::runtime_error("Language server closed its output");
                    }
                }
            } else {
                const int send_error = errno;
                drain_errors();
                throw std::runtime_error(
                    "Language server closed its input: " + std::string(std::strerror(send_error)) +
                    (stderr_text.empty() ? std::string{} : ": " + stderr_text));
            }
        }
    }

    void drain_errors() {
        std::array<char, 4096> bytes{};
        for (int attempts = 0; attempts < 16; ++attempts) {
            const auto count = read(errors, bytes.data(), bytes.size());
            if (count <= 0)
                break;
            received += static_cast<std::size_t>(count);
            if (received > limit)
                throw std::runtime_error("Language server output exceeded the configured limit");
            stderr_text.append(bytes.data(), static_cast<std::size_t>(count));
        }
    }

    Json receive_wire() {
        for (;;) {
            alive();
            const auto header_end = buffer.find("\r\n\r\n");
            if (header_end != buffer.npos) {
                if (header_end > 8192)
                    throw std::runtime_error("Language server header too large");
                std::optional<std::size_t> length;
                std::size_t at = 0;
                while (at < header_end) {
                    auto end = buffer.find("\r\n", at);
                    if (end == buffer.npos)
                        end = header_end;
                    auto line = std::string_view(buffer).substr(at, end - at);
                    const auto colon = line.find(':');
                    if (colon != line.npos) {
                        std::string name(line.substr(0, colon));
                        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
                            return static_cast<char>(std::tolower(c));
                        });
                        if (name == "content-length") {
                            if (length)
                                throw std::runtime_error(
                                    "Duplicate language server Content-Length");
                            auto value = line.substr(colon + 1);
                            const auto start = value.find_first_not_of(" \t");
                            if (start == value.npos)
                                throw std::runtime_error("Empty language server Content-Length");
                            value.remove_prefix(start);
                            std::size_t parsed{};
                            const auto conversion =
                                std::from_chars(value.data(), value.data() + value.size(), parsed);
                            if (conversion.ec != std::errc{} ||
                                conversion.ptr != value.data() + value.size() || parsed > limit)
                                throw std::runtime_error("Invalid language server Content-Length");
                            length = parsed;
                        }
                    }
                    at = end + 2;
                }
                if (!length)
                    throw std::runtime_error("Missing language server Content-Length");
                const auto body_begin = header_end + 4;
                if (buffer.size() - body_begin >= *length) {
                    auto body = buffer.substr(body_begin, *length);
                    buffer.erase(0, body_begin + *length);
                    return Json::parse(body);
                }
            } else if (buffer.size() > 8192)
                throw std::runtime_error("Language server header too large");
            std::array<pollfd, 2> fds{{{socket, POLLIN, 0}, {errors, POLLIN, 0}}};
            if (poll(fds.data(), fds.size(), 20) < 0 && errno != EINTR)
                throw std::runtime_error(std::strerror(errno));
            drain_errors();
            std::array<char, 8192> bytes{};
            const auto count = read(socket, bytes.data(), bytes.size());
            if (count > 0) {
                received += static_cast<std::size_t>(count);
                if (received > limit)
                    throw std::runtime_error(
                        "Language server output exceeded the configured limit");
                buffer.append(bytes.data(), static_cast<std::size_t>(count));
            } else if (count == 0)
                throw std::runtime_error("Language server exited" + (stderr_text.empty()
                                                                         ? std::string{}
                                                                         : ": " + stderr_text));
            else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                throw std::runtime_error(std::strerror(errno));
        }
    }

    Json receive() {
        if (!notifications.empty()) {
            auto next = std::move(notifications.front());
            notifications.pop_front();
            return next;
        }
        return receive_wire();
    }

    void respond_to_server(const Json& message) {
        if (!message.contains("id") || !message.contains("method"))
            return;
        const auto method = message.value("method", "");
        Json result = nullptr;
        if (method == "workspace/configuration") {
            result = Json::array();
            for (const auto& item :
                 message.value("params", Json::object()).value("items", Json::array())) {
                (void)item;
                result.push_back(nullptr);
            }
        } else if (method == "workspace/workspaceFolders")
            result = Json::array();
        else if (method == "workspace/applyEdit")
            result = {{"applied", false}, {"failureReason", "Apply edits through the review UI"}};
        else if (method != "client/registerCapability" && method != "client/unregisterCapability" &&
                 method != "window/workDoneProgress/create") {
            send({{"jsonrpc", "2.0"},
                  {"id", message["id"]},
                  {"error", {{"code", -32601}, {"message", "Unsupported client request"}}}});
            return;
        }
        send({{"jsonrpc", "2.0"}, {"id", message["id"]}, {"result", result}});
    }

    Json wait_response(int id) {
        for (;;) {
            const auto message = receive_wire();
            if (message.contains("id") && message["id"] == id && !message.contains("method")) {
                if (message.contains("error"))
                    throw std::runtime_error("Language server: " +
                                             message["error"].value("message", "request failed"));
                return message.value("result", Json{});
            }
            respond_to_server(message);
            if (message.value("method", "") == "textDocument/publishDiagnostics") {
                if (notifications.size() >= 64)
                    notifications.pop_front();
                notifications.push_back(message);
            }
        }
    }

    void finish() {
        // Shutdown has a short separate budget and must not hide a successful result.
        deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        try {
            send({{"jsonrpc", "2.0"}, {"id", 99}, {"method", "shutdown"}, {"params", nullptr}});
            wait_response(99);
            send({{"jsonrpc", "2.0"}, {"method", "exit"}});
            int status{};
            for (;;) {
                if (waitpid(pid, &status, WNOHANG) == pid) {
                    reaped = true;
                    break;
                }
                if (std::chrono::steady_clock::now() >= deadline)
                    break;
                poll(nullptr, 0, 5);
            }
        } catch (...) {
        }
    }
};

PositionEncoding encoding_from(const Json& initialized) {
    std::string encoding =
        initialized.value("capabilities", Json::object()).value("positionEncoding", "");
    if (encoding.empty())
        encoding = initialized.value("offsetEncoding", "utf-16");
    if (encoding == "utf-8")
        return PositionEncoding::utf8;
    if (encoding == "utf-16")
        return PositionEncoding::utf16;
    if (encoding == "utf-32")
        return PositionEncoding::unicode_scalar;
    throw std::runtime_error("Unsupported language server position encoding: " + encoding);
}

std::size_t position(std::string_view source, const Json& value, PositionEncoding encoding) {
    return source_offset(source, value.at("line").get<std::size_t>(),
                         value.at("character").get<std::size_t>(), encoding);
}

Json position_at(std::string_view source, std::size_t offset, PositionEncoding encoding) {
    offset = std::min(offset, source.size());
    std::size_t line = 0, start = 0;
    for (std::size_t i = 0; i < offset; ++i)
        if (source[i] == '\n') {
            ++line;
            start = i + 1;
        }
    std::size_t column = 0;
    for (auto i = start; i < offset;) {
        const auto c = static_cast<unsigned char>(source[i]);
        std::size_t bytes = c < 0x80             ? 1
                            : (c & 0xe0) == 0xc0 ? 2
                            : (c & 0xf0) == 0xe0 ? 3
                            : (c & 0xf8) == 0xf0 ? 4
                                                 : 1;
        if (bytes > offset - i)
            bytes = 1;
        column += encoding == PositionEncoding::utf8                  ? bytes
                  : encoding == PositionEncoding::utf16 && bytes == 4 ? 2
                                                                      : 1;
        i += bytes;
    }
    return {{"line", line}, {"character", column}};
}
}  // namespace

struct LanguageServerSession::Impl {
    std::string language;
    LspOptions options;
    std::unique_ptr<SocketSession> session;
    Json capabilities;
    PositionEncoding encoding{PositionEncoding::utf16};
    std::string uri, source;
    std::uint64_t document_version{};
    int protocol_version{}, request_id{2};
    bool opened{}, has_diagnostics{};
    ToolResult cached_diagnostics;

    Impl(std::string lang, LspOptions config)
        : language(std::move(lang)), options(std::move(config)) {}

    ~Impl() { close(); }

    void close() {
        if (session) {
            try {
                if (opened)
                    session->send({{"jsonrpc", "2.0"},
                                   {"method", "textDocument/didClose"},
                                   {"params", {{"textDocument", {{"uri", uri}}}}}});
            } catch (...) {
            }
            session->finish();
            session.reset();
        }
        opened = false;
        has_diagnostics = false;
        protocol_version = 0;
        request_id = 2;
    }

    void initialize(std::stop_token stop) {
        session = std::make_unique<SocketSession>(options, stop);
        auto cwd = options.working_directory.empty()
                       ? std::filesystem::current_path()
                       : std::filesystem::absolute(options.working_directory);
        auto path = options.document_path;
        if (path.empty())
            path = cwd / ("notaker-snippet-" + std::to_string(getpid()) +
                          (language == "python" ? ".py"
                           : language == "c"    ? ".c"
                                                : ".cpp"));
        if (path.is_relative())
            path = cwd / path;
        uri = file_uri(path);
        session->send(
            {{"jsonrpc", "2.0"},
             {"id", 1},
             {"method", "initialize"},
             {"params",
              {{"processId", getpid()},
               {"rootUri", file_uri(cwd)},
               {"clientInfo", {{"name", "NoTaker"}}},
               {"capabilities",
                {{"general", {{"positionEncodings", {"utf-8", "utf-16", "utf-32"}}}},
                 {"offsetEncoding", {"utf-8", "utf-16"}},
                 {"textDocument", {{"publishDiagnostics", {{"versionSupport", true}}}}}}}}}});
        const auto initialized = session->wait_response(1);
        encoding = encoding_from(initialized);
        capabilities = initialized.value("capabilities", Json::object());
        session->send({{"jsonrpc", "2.0"}, {"method", "initialized"}, {"params", Json::object()}});
    }

    void synchronize(std::string_view text, std::uint64_t version, std::stop_token stop) {
        if (!session)
            initialize(stop);
        else {
            session->deadline = std::chrono::steady_clock::now() + options.timeout;
            session->stop = stop;
            session->received = 0;
            session->stderr_text.clear();
        }
        if (!opened) {
            protocol_version = 1;
            source = text;
            document_version = version;
            session->send({{"jsonrpc", "2.0"},
                           {"method", "textDocument/didOpen"},
                           {"params",
                            {{"textDocument",
                              {{"uri", uri},
                               {"languageId", language},
                               {"version", protocol_version},
                               {"text", source}}}}}});
            opened = true;
            has_diagnostics = false;
            return;
        }
        if (text == source) {
            document_version = version;
            return;
        }
        if (protocol_version == std::numeric_limits<int>::max() ||
            request_id >= std::numeric_limits<int>::max() - 4) {
            close();
            synchronize(text, version, stop);
            return;
        }
        ++protocol_version;
        has_diagnostics = false;
        const auto sync = capabilities.value("textDocumentSync", Json(0));
        const int change = sync.is_number_integer() ? sync.get<int>()
                           : sync.is_object()       ? sync.value("change", 0)
                                                    : 0;
        if (change == 0) {
            session->send({{"jsonrpc", "2.0"},
                           {"method", "textDocument/didClose"},
                           {"params", {{"textDocument", {{"uri", uri}}}}}});
            session->send({{"jsonrpc", "2.0"},
                           {"method", "textDocument/didOpen"},
                           {"params",
                            {{"textDocument",
                              {{"uri", uri},
                               {"languageId", language},
                               {"version", protocol_version},
                               {"text", std::string(text)}}}}}});
        } else {
            Json edit;
            if (change == 2) {
                std::size_t begin = 0;
                while (begin < source.size() && begin < text.size() && source[begin] == text[begin])
                    ++begin;
                while (begin > 0 && begin < source.size() &&
                       (static_cast<unsigned char>(source[begin]) & 0xc0) == 0x80)
                    --begin;
                std::size_t old_end = source.size(), new_end = text.size();
                while (old_end > begin && new_end > begin &&
                       source[old_end - 1] == text[new_end - 1]) {
                    --old_end;
                    --new_end;
                }
                while (old_end < source.size() &&
                       (static_cast<unsigned char>(source[old_end]) & 0xc0) == 0x80) {
                    ++old_end;
                    ++new_end;
                }
                edit = {{"range",
                         {{"start", position_at(source, begin, encoding)},
                          {"end", position_at(source, old_end, encoding)}}},
                        {"text", std::string(text.substr(begin, new_end - begin))}};
            } else
                edit = {{"text", std::string(text)}};
            session->send({{"jsonrpc", "2.0"},
                           {"method", "textDocument/didChange"},
                           {"params",
                            {{"textDocument", {{"uri", uri}, {"version", protocol_version}}},
                             {"contentChanges", Json::array({edit})}}}});
        }
        source = text;
        document_version = version;
    }

    ToolResult request(std::string_view text, std::uint64_t version, std::stop_token stop,
                       bool formatting) {
        ToolResult result;
        result.tool = options.argv.empty() ? "Language server" : options.argv.front();
        try {
            if (stop.stop_requested())
                throw std::runtime_error("Language server request cancelled");
            synchronize(text, version, stop);
            if (!formatting && has_diagnostics)
                return cached_diagnostics;
            if (formatting) {
                const auto support = capabilities.value("documentFormattingProvider", Json(false));
                if (!support.is_object() && support != true)
                    throw std::runtime_error(
                        "Language server does not support document formatting");
                const auto id = request_id++;
                session->send({{"jsonrpc", "2.0"},
                               {"id", id},
                               {"method", "textDocument/formatting"},
                               {"params",
                                {{"textDocument", {{"uri", uri}}},
                                 {"options", {{"tabSize", 4}, {"insertSpaces", true}}}}}});
                const auto edits = session->wait_response(id);

                struct Edit {
                    std::size_t begin, end;
                    std::string text;
                    std::size_t order;
                };

                std::vector<Edit> replacements;
                if (!edits.is_null() && !edits.is_array())
                    throw std::runtime_error("Invalid language server formatting edits");
                for (const auto& edit : edits) {
                    auto begin = position(source, edit.at("range").at("start"), encoding),
                         end = position(source, edit.at("range").at("end"), encoding);
                    if (end < begin ||
                        position_at(source, begin, encoding) != edit.at("range").at("start") ||
                        position_at(source, end, encoding) != edit.at("range").at("end"))
                        throw std::runtime_error("Invalid language server edit range");
                    replacements.push_back(
                        {begin, end, edit.at("newText").get<std::string>(), replacements.size()});
                }
                std::stable_sort(
                    replacements.begin(), replacements.end(), [](const auto& a, const auto& b) {
                        return a.begin != b.begin ? a.begin > b.begin : a.order > b.order;
                    });
                result.formatted = source;
                std::size_t boundary = source.size();
                for (const auto& edit : replacements) {
                    if (edit.end > boundary)
                        throw std::runtime_error("Overlapping language server formatting edits");
                    result.formatted.replace(edit.begin, edit.end - edit.begin, edit.text);
                    boundary = edit.begin;
                }
                result.message =
                    result.formatted == source ? "Already formatted" : "Formatting ready to review";
            } else {
                const auto provider = capabilities.value("diagnosticProvider", Json(false));
                const bool pull = provider.is_object() || provider == true;
                const auto id = request_id++;
                if (pull)
                    session->send({{"jsonrpc", "2.0"},
                                   {"id", id},
                                   {"method", "textDocument/diagnostic"},
                                   {"params", {{"textDocument", {{"uri", uri}}}}}});
                Json diagnostics;
                for (;;) {
                    const auto message = session->receive();
                    session->respond_to_server(message);
                    if (message.value("method", "") == "textDocument/publishDiagnostics") {
                        const auto& params = message.at("params");
                        if (params.value("uri", "") != uri)
                            continue;
                        const bool versioned =
                            params.contains("version") && !params["version"].is_null();
                        if (versioned && params["version"] != protocol_version)
                            continue;
                        if (!versioned && protocol_version > 1) {
                            if (pull)
                                continue;
                            throw std::runtime_error(
                                "Server diagnostics omit document versions; use an isolated check "
                                "for this server");
                        }
                        diagnostics = params.at("diagnostics");
                        break;
                    }
                    if (pull && message.contains("id") && message["id"] == id &&
                        !message.contains("method")) {
                        if (message.contains("error"))
                            throw std::runtime_error(message["error"].value(
                                "message", "Language server diagnostic request failed"));
                        diagnostics = message.at("result").value("items", Json::array());
                        break;
                    }
                }
                if (!diagnostics.is_array())
                    throw std::runtime_error("Invalid language server diagnostic list");
                for (const auto& item : diagnostics) {
                    Diagnostic diagnostic;
                    diagnostic.begin = position(source, item.at("range").at("start"), encoding);
                    diagnostic.end = std::max(
                        diagnostic.begin, position(source, item.at("range").at("end"), encoding));
                    diagnostic.message = item.at("message").get<std::string>();
                    if (item.contains("code"))
                        diagnostic.code = item["code"].is_string() ? item["code"].get<std::string>()
                                                                   : item["code"].dump();
                    const auto severity = item.value("severity", 2);
                    diagnostic.severity = severity == 1   ? Diagnostic::Severity::error
                                          : severity == 2 ? Diagnostic::Severity::warning
                                                          : Diagnostic::Severity::information;
                    result.diagnostics.push_back(std::move(diagnostic));
                }
                result.message =
                    result.diagnostics.empty()
                        ? "No issues reported"
                        : std::to_string(result.diagnostics.size()) + " issue(s) reported";
            }
            result.success = true;
            if (!formatting) {
                cached_diagnostics = result;
                has_diagnostics = true;
            }
        } catch (const std::exception& error) {
            result.message = error.what();
            result.diagnostics.clear();
            result.formatted.clear();
            session.reset();
            opened = false;
            has_diagnostics = false;
            protocol_version = 0;
            request_id = 2;
        }
        return result;
    }
};

LanguageServerSession::LanguageServerSession(std::string language, LspOptions options)
    : impl_(std::make_unique<Impl>(std::move(language), std::move(options))) {}

LanguageServerSession::~LanguageServerSession() = default;

ToolResult LanguageServerSession::check(std::string_view source, std::uint64_t version,
                                        std::stop_token stop) {
    return impl_->request(source, version, stop, false);
}

ToolResult LanguageServerSession::format(std::string_view source, std::uint64_t version,
                                         std::stop_token stop) {
    return impl_->request(source, version, stop, true);
}

void LanguageServerSession::close() { impl_->close(); }

ToolResult lsp_check(std::string_view language, std::string_view source, const LspOptions& options,
                     std::stop_token stop) {
    LanguageServerSession session(std::string(language), options);
    return session.check(source, 1, stop);
}

ToolResult lsp_format(std::string_view language, std::string_view source, const LspOptions& options,
                      std::stop_token stop) {
    LanguageServerSession session(std::string(language), options);
    return session.format(source, 1, stop);
}
}  // namespace notaker
