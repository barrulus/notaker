#include "editor.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <notaker/markdown.hpp>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace notaker {
namespace {
bool space_at(std::string_view text, std::size_t at) {
    if (at >= text.size())
        return false;
    auto cp = static_cast<unsigned char>(text[at++]);
    std::uint32_t scalar = cp;
    unsigned remaining = 0;
    if (cp >= 0xf0) {
        scalar = cp & 7U;
        remaining = 3;
    } else if (cp >= 0xe0) {
        scalar = cp & 15U;
        remaining = 2;
    } else if (cp >= 0xc0) {
        scalar = cp & 31U;
        remaining = 1;
    }
    while (remaining > 0 && at < text.size()) {
        scalar = (scalar << 6U) | (static_cast<unsigned char>(text[at++]) & 63U);
        --remaining;
    }
    return (scalar >= 9 && scalar <= 13) || scalar == 0x20 || scalar == 0x85 || scalar == 0xa0 ||
           scalar == 0x1680 || (scalar >= 0x2000 && scalar <= 0x200a) || scalar == 0x2028 ||
           scalar == 0x2029 || scalar == 0x202f || scalar == 0x205f || scalar == 0x3000;
}
}  // namespace

std::string diagnostic_tooltip_text(const Diagnostic& diagnostic) {
    constexpr std::size_t maximum_bytes = 4096;
    constexpr std::string_view omission = "\n… additional diagnostic text omitted";
    const auto payload_limit = maximum_bytes - omission.size();
    std::string text;
    text.reserve(maximum_bytes);
    bool truncated = false;
    auto append = [&](std::string_view part) {
        if (truncated)
            return;
        const auto count = std::min(part.size(), payload_limit - text.size());
        text.append(part.substr(0, count));
        truncated = count < part.size();
    };
    append(diagnostic.severity == Diagnostic::Severity::error     ? "Error"
           : diagnostic.severity == Diagnostic::Severity::warning ? "Warning"
                                                                  : "Information");
    if (!diagnostic.code.empty()) {
        append(" [");
        append(diagnostic.code);
        append("]");
    }
    append(": ");
    append(diagnostic.message);
    // Clipping can end inside one UTF-8 scalar. Discard at most its partial bytes,
    // then drop the trailing grapheme so even an arbitrarily long combining/ZWJ
    // sequence is never displayed as a partial cluster. Index only this bounded text.
    if (truncated) {
        for (int i = 0; i < 3 && !Document::valid_utf8(text) && !text.empty(); ++i)
            text.pop_back();
    }
    if (!Document::valid_utf8(text))
        return "Diagnostic contains invalid UTF-8 text";
    if (truncated) {
        const Document bounded(text);
        text.resize(bounded.previous_grapheme(text.size()));
        text += omission;
    }
    return text;
}

Palette Palette::light() {
    return {.background = ui::Color::rgb(0xf9f7f2),
            .panel = ui::Color::rgb(0xeeece5),
            .raised = ui::Color::rgb(0xdce4e0),
            .text = ui::Color::rgb(0x28352f),
            .muted = ui::Color::rgb(0x69776f),
            .accent = ui::Color::rgb(0x167765),
            .selection = ui::Color::rgb(0xc0dfd5),
            .error = ui::Color::rgb(0xad3c39),
            .keyword = ui::Color::rgb(0x355b9a),
            .string = ui::Color::rgb(0x39763c),
            .number = ui::Color::rgb(0x946211),
            .type = ui::Color::rgb(0x794c9c)};
}

Editor::Editor(std::shared_ptr<Document> doc) : document(std::move(doc)) {}

float Editor::width(std::string_view s) const {
    if (!fonts_)
        return static_cast<float>(s.size()) * font_size * .6F;
    return fonts_
               ->layout_uncached(s, font_size, scale_,
                                 formatted ? ui::Typeface::proportional : ui::Typeface::monospace)
               .width /
           scale_;
}

void Editor::invalidate_layout() {
    version_ = ~std::uint64_t{0};
    wraps_.clear();
}

ui::TextLayout Editor::shape(std::size_t begin, std::size_t end) const {
    if (!fonts_)
        return {};
    const auto value = std::string_view(text_).substr(begin, end - begin);
    auto base = fonts_->layout_uncached(
        value, font_size, scale_, formatted ? ui::Typeface::proportional : ui::Typeface::monospace);
    const bool reserved = std::any_of(spacers.begin(), spacers.end(), [&](const auto& spacer) {
        return spacer.begin < end && spacer.end > begin;
    });
    if (!formatted || (formats.empty() && !reserved) ||
        (!reserved &&
         std::any_of(base.glyphs.begin(), base.glyphs.end(), [](const auto& g) { return g.rtl; })))
        return base;
    ui::TextLayout result;
    result.pixel_size = base.pixel_size;
    result.ascent = base.ascent;
    result.descent = base.descent;
    auto at = begin;
    while (at < end) {
        auto stop = end;
        unsigned flags = 0;
        float reserved_width = -1;
        for (const auto& format : formats) {
            if (format.begin > at)
                stop = std::min(stop, format.begin);
            if (format.begin <= at && format.end > at) {
                flags |= format.flags;
                stop = std::min(stop, format.end);
            }
        }
        for (const auto& spacer : spacers) {
            if (spacer.begin > at)
                stop = std::min(stop, spacer.begin);
            if (spacer.begin == at) {
                stop = std::min(stop, spacer.end);
                reserved_width = spacer.width;
            }
        }
        const auto face = flags & inline_code                      ? ui::Typeface::monospace
                          : (flags & strong) && (flags & emphasis) ? ui::Typeface::bold_italic
                          : flags & strong                         ? ui::Typeface::bold
                          : flags & emphasis                       ? ui::Typeface::italic
                                                                   : ui::Typeface::proportional;
        auto part = fonts_->layout_uncached(std::string_view(text_).substr(at, stop - at),
                                            font_size, scale_, face);
        if (reserved_width >= 0 && part.width > 0) {
            const auto ratio = reserved_width * scale_ / part.width;
            for (auto& glyph : part.glyphs) {
                glyph.x *= ratio;
                glyph.advance *= ratio;
            }
            part.width = reserved_width * scale_;
        }
        for (auto glyph : part.glyphs) {
            glyph.x += result.width;
            glyph.cluster += static_cast<std::uint32_t>(at - begin);
            result.glyphs.push_back(glyph);
        }
        result.width += part.width;
        result.ascent = std::max(result.ascent, part.ascent);
        result.descent = std::max(result.descent, part.descent);
        at = stop;
    }
    return result;
}

std::size_t Editor::boundary(std::size_t at) const {
    at = std::min(at, document->size());
    if (at == 0 || at == document->size())
        return at;
    const auto before = document->previous_grapheme(at);
    return document->next_grapheme(before) == at ? at : before;
}

void Editor::layout(ui::Renderer& r) {
    fonts_ = &r.fonts();
    const auto available = std::max(40.F, bounds_.width - (formatted ? 60 : 76));
    if (width_ != available || cached_font_ != font_size || scale_ != r.scale()) {
        width_ = available;
        cached_font_ = font_size;
        scale_ = r.scale();
        version_ = ~std::uint64_t{0};
        wraps_.clear();
    }
    rebuild();
    if (reveal_caret_) {
        reveal_caret_ = false;
        ensure_visible();
    }
}

void Editor::rebuild() {
    if (version_ == document->version()) {
        if (highlighted_language_ != language) {
            syntax_ = highlight_document(text_, language);
            highlighted_language_ = language;
        }
        return;
    }
    text_ = document->text();
    version_ = document->version();
    rows_.clear();
    affinity_row_.reset();
    fences_ = formatted ? std::vector<CodeFence>{} : code_fences(text_);
    syntax_ = formatted ? std::vector<SyntaxSpan>{} : highlight_document(text_, language);
    highlighted_language_ = language;
    const auto available = width_ > 0 ? width_ : 1000.F;
    std::size_t start = 0;
    while (start <= text_.size()) {
        auto end = text_.find('\n', start);
        if (end == std::string::npos)
            end = text_.size();
        auto content_end = end;
        if (content_end > start && text_[content_end - 1] == '\r')
            --content_end;
        const auto unwrapped = std::find_if(unwrapped_lines.begin(), unwrapped_lines.end(),
                                            [&](const auto& line) {
                                                return line.begin == start && line.end == content_end;
                                            });
        if (formatted && unwrapped != unwrapped_lines.end())
            rows_.push_back({start, content_end, {}, {}, {}, unwrapped->offset, true});
        else if (start == content_end)
            rows_.push_back({start, content_end, {}, {}, {}});
        else if (const auto known = wraps_.find(
                     std::string(std::string_view(text_).substr(start, content_end - start)));
                 !formatted && known != wraps_.end()) {
            auto at = start;
            for (const auto cut : known->second) {
                rows_.push_back({at, start + cut, {}, {}, {}});
                at = start + cut;
            }
        } else {
            const auto first_row = rows_.size();
            float wrap_indent = 0;
            if (formatted) {
                auto prefix = start;
                while (prefix < content_end && text_[prefix] == ' ')
                    ++prefix;
                const auto rest = std::string_view(text_).substr(prefix, content_end - prefix);
                if (rest.starts_with("• ") || rest.starts_with("☐ ") || rest.starts_with("☑ "))
                    prefix += 4;
                else {
                    auto number = prefix;
                    while (number < content_end &&
                           std::isdigit(static_cast<unsigned char>(text_[number])))
                        ++number;
                    if (number > prefix && number + 1 < content_end &&
                        (text_[number] == '.' || text_[number] == ')') && text_[number + 1] == ' ')
                        prefix = number + 2;
                }
                if (prefix > start)
                    wrap_indent = std::min(available / 2, shape(start, prefix).width / scale_);
            }
            // Shape each logical line once for wrap measurements, rather than repeatedly
            // shaping progressively longer prefixes. Keep every wrap on a grapheme boundary.
            std::map<std::size_t, float> advances;
            if (fonts_) {
                const auto shaped = shape(start, content_end);
                for (const auto& glyph : shaped.glyphs)
                    advances[start + glyph.cluster] += glyph.advance / scale_;
            }
            std::size_t row_start = start;
            float used = 0;
            for (auto at = start; at < content_end;) {
                auto next = std::min(content_end, document->next_grapheme(at));
                float advance = fonts_ ? 0 : font_size * .6F;
                for (auto g = advances.lower_bound(at); g != advances.end() && g->first < next; ++g)
                    advance += g->second;
                if (at > row_start && used + advance > available) {
                    rows_.push_back(
                        {row_start, at, {}, {}, {}, row_start == start ? 0 : wrap_indent});
                    row_start = at;
                    used = wrap_indent;
                }
                used += advance;
                at = next;
            }
            rows_.push_back(
                {row_start, content_end, {}, {}, {}, row_start == start ? 0 : wrap_indent});
            if (wraps_.size() >= 4096)
                wraps_.clear();
            std::vector<std::size_t> cuts;
            for (auto i = first_row; i < rows_.size(); ++i)
                cuts.push_back(rows_[i].end - start);
            wraps_.emplace(text_.substr(start, content_end - start), std::move(cuts));
        }
        if (end == text_.size())
            break;
        start = end + 1;
    }
    if (rows_.empty())
        rows_.push_back({0, 0, {}, {}, {}});
    cursor = boundary(cursor);
    anchor = boundary(anchor);
    scroll = std::clamp(
        scroll, 0.F,
        std::max(0.F, static_cast<float>(rows_.size()) * line_height() - bounds_.height + 16));
}

Editor::Row& Editor::shape_row(std::size_t i) {
    auto& row = rows_.at(i);
    if (row.shape)
        return row;
    row.shape = shape(row.begin, row.end);
    if (row.indent) {
        for (auto& glyph : row.shape->glyphs)
            glyph.x += row.indent * scale_;
        row.shape->width += row.indent * scale_;
    }

    struct Cluster {
        float left = std::numeric_limits<float>::max(), right = -std::numeric_limits<float>::max();
        bool rtl = false;
    };

    std::map<std::size_t, Cluster> clusters;
    for (const auto& glyph : row.shape->glyphs) {
        auto& c = clusters[boundary(row.begin + glyph.cluster)];
        c.left = std::min(c.left, glyph.x / scale_);
        c.right = std::max(c.right, (glyph.x + glyph.advance) / scale_);
        c.rtl = glyph.rtl;
    }
    if (clusters.empty())
        row.stops.push_back({row.begin, 0});
    for (auto it = clusters.begin(); it != clusters.end(); ++it) {
        const auto begin = it->first,
                   end = std::next(it) == clusters.end() ? row.end : std::next(it)->first;
        const auto& c = it->second;
        std::vector<std::size_t> edges{begin};
        for (auto at = document->next_grapheme(begin); at < end; at = document->next_grapheme(at))
            edges.push_back(at);
        edges.push_back(end);
        const auto steps = edges.size() - 1;
        for (std::size_t j = 0; j < edges.size(); ++j) {
            const float fraction = static_cast<float>(j) / static_cast<float>(steps);
            const float x =
                c.rtl ? std::lerp(c.right, c.left, fraction) : std::lerp(c.left, c.right, fraction);
            row.stops.push_back({edges[j], x});
            if (j > 0) {
                const float last = row.stops[row.stops.size() - 2].x;
                row.segments.push_back(
                    {edges[j - 1], edges[j], std::min(last, x), std::max(last, x)});
            }
        }
    }
    std::ranges::sort(row.stops, [](const Stop& a, const Stop& b) {
        return a.x < b.x || (a.x == b.x && a.byte < b.byte);
    });
    row.stops.erase(std::unique(row.stops.begin(), row.stops.end(),
                                [](const Stop& a, const Stop& b) {
                                    return a.byte == b.byte && std::abs(a.x - b.x) < .01F;
                                }),
                    row.stops.end());
    return row;
}

std::size_t Editor::row_at(std::size_t at) const {
    if (rows_.empty())
        return 0;
    if (at == cursor && affinity_row_ && *affinity_row_ < rows_.size()) {
        const auto& row = rows_[*affinity_row_];
        if (at >= row.begin && at <= row.end)
            return *affinity_row_;
    }
    auto it =
        std::upper_bound(rows_.begin(), rows_.end(), at,
                         [](std::size_t offset, const Row& row) { return offset < row.begin; });
    return it == rows_.begin() ? 0 : static_cast<std::size_t>(it - rows_.begin() - 1);
}

float Editor::caret_x(std::size_t row_index) {
    auto& row = shape_row(row_index);
    float result = 0;
    float distance = std::numeric_limits<float>::max();
    for (const auto& stop : row.stops)
        if (stop.byte == cursor) {
            const auto d = affinity_x_ ? std::abs(stop.x - *affinity_x_) : 0;
            if (d < distance) {
                result = stop.x;
                distance = d;
            }
        }
    return result;
}

void Editor::draw(ui::Renderer& r, ui::Rect rect, const Palette& p,
                  const std::function<void()>& before_text) {
    bounds_ = rect;
    layout(r);
    r.push_clip(rect);
    if (before_text)
        before_text();
    const auto first = static_cast<std::size_t>(std::max(0.F, std::floor(scroll / line_height())));
    const auto last =
        std::min(rows_.size(), first + static_cast<std::size_t>(rect.height / line_height()) + 3);
    const auto [sel0, sel1] = std::minmax(cursor, anchor);
    for (auto i = first; i < last; ++i) {
        auto& row = shape_row(i);
        if (row.unwrapped)
            r.push_clip({rect.x + 30, rect.y, std::max(1.F, rect.width - 60), rect.height});
        const float y = rect.y + 8 + static_cast<float>(i) * line_height() - scroll;
        const auto value = std::string_view(text_).substr(row.begin, row.end - row.begin);
        bool code = false;
        for (const auto& f : fences_)
            if (row.begin >= f.open_begin && row.begin < f.close_end) {
                code = true;
                break;
            }
        if (code)
            r.fill_background({text_x() - 8, y - 1, rect.width - 66, line_height()}, p.panel);
        const auto line = document->line_at(row.begin);
        if (!formatted && row.begin == document->line_start(line))
            r.draw_text(std::to_string(line + 1), rect.x + 10, y + 1, font_size * .72F, p.muted,
                        40);
        for (const auto& segment : row.segments)
            if (segment.begin < sel1 && segment.end > sel0)
                r.fill_rect({text_x() + segment.left, y,
                             std::max(1.F, segment.right - segment.left), line_height()},
                            p.selection);
        if (sel0 <= row.end && sel1 > row.end && row.end < text_.size() &&
            (text_[row.end] == '\n' || text_[row.end] == '\r'))
            r.fill_rect({text_x() + row.shape->width / scale_, y, font_size * .6F, line_height()},
                        p.selection);
        auto color = code ? p.accent : p.text;
        if (!value.empty() && value[0] == '#')
            color = p.accent;
        std::vector<ui::ColorRun> runs;
        if (formatted)
            for (const auto& format : formats)
                if (format.begin < row.end && format.end > row.begin) {
                    if (format.flags & inline_code)
                        for (const auto& segment : row.segments)
                            if (segment.begin < format.end && segment.end > format.begin)
                                r.fill_background({text_x() + segment.left, y,
                                                   segment.right - segment.left, line_height()},
                                                  p.panel);
                    if (format.flags & strike)
                        for (const auto& segment : row.segments)
                            if (segment.begin < format.end && segment.end > format.begin)
                                r.fill_rect({text_x() + segment.left, y + font_size * .6F,
                                             segment.right - segment.left, 1},
                                            p.muted);
                    if (format.flags & link)
                        runs.push_back(
                            {static_cast<std::uint32_t>(std::max(format.begin, row.begin) -
                                                        row.begin),
                             static_cast<std::uint32_t>(std::min(format.end, row.end) - row.begin),
                             p.accent});
                }
        auto token = std::lower_bound(
            syntax_.begin(), syntax_.end(), row.begin,
            [](const SyntaxSpan& span, std::size_t byte) { return span.end <= byte; });
        for (; token != syntax_.end() && token->begin < row.end; ++token) {
            ui::Color shade = p.text;
            switch (token->kind) {
                case SyntaxKind::keyword:
                    shade = p.keyword;
                    break;
                case SyntaxKind::string:
                    shade = p.string;
                    break;
                case SyntaxKind::comment:
                    shade = p.muted;
                    break;
                case SyntaxKind::number:
                    shade = p.number;
                    break;
                case SyntaxKind::type:
                    shade = p.type;
                    break;
                default:
                    break;
            }
            runs.push_back(
                {static_cast<std::uint32_t>(std::max(token->begin, row.begin) - row.begin),
                 static_cast<std::uint32_t>(std::min(token->end, row.end) - row.begin), shade});
        }
        r.draw_layout(*row.shape, text_x(), y, color, runs);
        for (const auto& d : diagnostics)
            for (const auto& segment : row.segments)
                if (segment.begin < d.end && segment.end > d.begin)
                    r.fill_rect({text_x() + segment.left, y + font_size + 3,
                                 std::max(2.F, segment.right - segment.left), 2},
                                p.error);
        for (const auto& d : diagnostics)
            if (d.begin == d.end)
                for (const auto& stop : row.stops)
                    if (stop.byte == d.begin)
                        r.fill_rect({text_x() + stop.x - 2, y + font_size + 3, 5, 2}, p.error);
        if (i == row_at(cursor)) {
            const float x = text_x() + caret_x(i);
            caret_bounds_ = {x, y, 2, line_height()};
            if (focused) {
                if (preedit_.empty() || preedit_begin_ >= 0)
                    r.fill_rect(caret_bounds_, p.accent);
                if (!preedit_.empty()) {
                    const auto extent = width(preedit_);
                    r.fill_rect({x, y, extent, line_height()}, p.panel);
                    r.draw_text(preedit_, x, y, font_size, p.accent, 0, ui::Ellipsis::end,
                                ui::Typeface::monospace);
                    r.fill_rect({x, y + font_size + 4, extent, 1}, p.accent);
                    if (preedit_begin_ >= 0) {
                        const auto pos =
                            std::min(static_cast<std::size_t>(preedit_begin_), preedit_.size());
                        r.fill_rect({x + width(std::string_view(preedit_).substr(0, pos)), y, 2,
                                     line_height()},
                                    p.accent);
                    }
                }
            }
        }
        if (row.unwrapped)
            r.pop_clip();
    }
    if (static_cast<float>(rows_.size()) * line_height() > rect.height) {
        const float total = static_cast<float>(rows_.size()) * line_height();
        r.fill_rect({rect.right() - 5, rect.y + scroll / total * rect.height, 3,
                     std::max(20.F, rect.height * rect.height / total)},
                    p.muted);
    }
    r.accessible(accessible_node(), rect);
    r.pop_clip();
    if (pointer_position_ && !dragging_) {
        const auto [x, y] = *pointer_position_;
        const auto matches = diagnostics_at(x, y);
        if (!matches.empty()) {
            const float box_width = std::min(520.F, rect.width - 16);
            const float size = 12, step = 18;
            std::vector<std::string> lines;
            const auto max_lines =
                static_cast<std::size_t>(std::max(1.F, (rect.height - 32) / step));
            bool truncated = false;
            for (const auto& d : matches) {
                if (lines.size() >= max_lines) {
                    truncated = true;
                    break;
                }
                const auto message = diagnostic_tooltip_text(d);
                Document wrapped(message);
                std::size_t begin = 0;
                for (std::size_t end = 0; end < message.size();) {
                    const auto next = wrapped.next_grapheme(end);
                    const auto candidate = std::string_view(message).substr(begin, next - begin);
                    if (message[end] == '\n' ||
                        (end > begin &&
                         r.fonts().layout_uncached(candidate, size, r.scale()).width / r.scale() >
                             box_width - 20)) {
                        lines.push_back(message.substr(begin, end - begin));
                        begin = message[end] == '\n' ? next : end;
                        if (lines.size() >= max_lines) {
                            truncated = true;
                            break;
                        }
                    }
                    end = next;
                }
                if (truncated)
                    break;
                if (begin < message.size())
                    lines.push_back(message.substr(begin));
            }
            if (truncated && !lines.empty())
                lines.back() = "… additional diagnostic text omitted";
            if (!lines.empty() && box_width > 24) {
                const float box_height = static_cast<float>(lines.size()) * step + 16;
                const float left = std::clamp(x, rect.x + 8, rect.right() - box_width - 8);
                float top = y + line_height();
                if (top + box_height > rect.bottom() - 8)
                    top = std::max(rect.y + 8, y - box_height - 8);
                r.draw_box({left, top, box_width, box_height}, {.fill = p.raised,
                                                                .radius = ui::Corners::all(5),
                                                                .border_width = 1,
                                                                .border = p.muted});
                for (const auto& line : lines) {
                    r.draw_text(line, left + 10, top + 8, size, p.text, box_width - 20);
                    top += step;
                }
            }
        }
    }
}

rummage::core::AccessibleNode Editor::accessible_node() {
    rummage::core::AccessibleNode node;
    node.id = "document";
    node.name = "Note editor";
    node.role = rummage::core::AccessibleRole::entry;
    const auto text = document->text();
    normalize_selection();
    node.text = text;
    node.editable = !can_edit || can_edit();
    node.focused = focused;
    node.enabled = true;
    // AT-SPI offsets are Unicode scalar offsets, not UTF-8 byte offsets.
    auto scalar = [&](std::size_t byte) {
        int n = 0;
        for (std::size_t j = 0; j < std::min(byte, text.size()); ++j)
            if ((static_cast<unsigned char>(text[j]) & 0xc0) != 0x80)
                ++n;
        return n;
    };
    node.caret = scalar(cursor);
    node.anchor = scalar(anchor);
    node.perform =
        [this, alive = std::weak_ptr<int>(lifetime_)](const rummage::core::AccessibleEdit& action) {
            if (alive.expired())
                return false;
            using Kind = rummage::core::AccessibleEdit::Kind;
            if ((action.kind == Kind::set_text || action.kind == Kind::cut ||
                 action.kind == Kind::paste) &&
                can_edit && !can_edit())
                return false;
            const auto value = document->text();
            const auto first = rummage::core::text_byte_offset(value, action.first);
            const auto last = rummage::core::text_byte_offset(value, action.last);
            switch (action.kind) {
                case Kind::focus:
                    focused = true;
                    return true;
                case Kind::set_selection:
                    select(first, last);
                    return true;
                case Kind::set_text:
                    if (!Document::valid_utf8(action.text) ||
                        action.text.find('\0') != std::string::npos || last < first)
                        return false;
                    edit(first, last - first, action.text);
                    return true;
                case Kind::copy:
                    if (!copy_text)
                        return false;
                    select(first, last);
                    copy_text(selected());
                    return true;
                case Kind::cut:
                    if (!copy_text)
                        return false;
                    select(first, last);
                    copy_text(selected());
                    insert("");
                    return true;
                case Kind::paste:
                    if (!paste_text)
                        return false;
                    select(first, first);
                    paste_text();
                    return true;
                default:
                    return false;
            }
        };
    return node;
}

void Editor::ensure_visible() {
    rebuild();
    const auto y = static_cast<float>(row_at(cursor)) * line_height();
    if (y < scroll)
        scroll = y;
    if (y + line_height() > scroll + bounds_.height - 16)
        scroll = std::max(0.F, y + line_height() - bounds_.height + 16);
}

std::vector<ui::Rect> Editor::range_rects(std::size_t begin, std::size_t end) {
    rebuild();
    std::vector<ui::Rect> result;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& row = shape_row(i);
        if (row.begin >= end || row.end <= begin)
            continue;
        float left = std::numeric_limits<float>::max(), right = -std::numeric_limits<float>::max();
        for (const auto& segment : row.segments)
            if (segment.begin < end && segment.end > begin) {
                left = std::min(left, segment.left);
                right = std::max(right, segment.right);
            }
        if (left <= right)
            result.push_back({text_x() + left,
                              bounds_.y + 8 + static_cast<float>(i) * line_height() - scroll,
                              right - left, line_height()});
    }
    return result;
}

void Editor::move(std::size_t at, bool extend, bool vertical) {
    document->break_undo_group();
    cursor = boundary(at);
    if (!extend)
        anchor = cursor;
    preedit_.clear();
    if (!vertical)
        preferred_x_.reset();
    reveal_caret_ = true;
    ensure_visible();
}

void Editor::edit(std::size_t at, std::size_t count, const std::string& value, bool group) {
    if ((can_edit && !can_edit()) || !Document::valid_utf8(value) ||
        value.find('\0') != std::string::npos)
        return;
    if (replace_text) {
        const auto caret = replace_text(at, count, value, group);
        if (!caret)
            return;
        cursor = anchor = *caret;
    } else {
        document->replace(at, count, value, group);
        cursor = anchor = at + value.size();
    }
    preedit_.clear();
    diagnostics.clear();
    preferred_x_.reset();
    affinity_x_.reset();
    reveal_caret_ = true;
    if (changed)
        changed();
    ensure_visible();
}

void Editor::insert(std::string text) {
    if (!Document::valid_utf8(text) || text.find('\0') != std::string::npos)
        return;
    normalize_selection();
    const auto [a, b] = selection();
    edit(a, b - a, text);
}

std::pair<std::size_t, std::size_t> Editor::selection() const {
    const auto first = boundary(cursor), last = boundary(anchor);
    return {std::min(first, last), std::max(first, last)};
}

void Editor::normalize_selection() {
    cursor = boundary(cursor);
    anchor = boundary(anchor);
}

std::string Editor::selected() const {
    const auto [a, b] = selection();
    return document->text().substr(a, b - a);
}

void Editor::select(std::size_t begin, std::size_t end) {
    document->break_undo_group();
    anchor = boundary(begin);
    cursor = boundary(end);
    preferred_x_.reset();
    affinity_x_.reset();
    affinity_row_.reset();
    reveal_caret_ = true;
    ensure_visible();
}

void Editor::find(const std::string& query) {
    if (query.empty())
        return;
    const auto s = document->text();
    auto found = s.find(query, std::min(cursor + 1, s.size()));
    if (found == std::string::npos)
        found = s.find(query);
    if (found != std::string::npos)
        select(found, found + query.size());
}

std::size_t Editor::hit(float x, float y) {
    rebuild();
    auto i = static_cast<std::size_t>(
        std::max(0.F, std::floor((y - bounds_.y - 8 + scroll) / line_height())));
    i = std::min(i, rows_.size() - 1);
    auto& row = shape_row(i);
    const Stop* best = &row.stops.front();
    for (const auto& stop : row.stops)
        if (std::abs(stop.x - (x - text_x())) < std::abs(best->x - (x - text_x())))
            best = &stop;
    affinity_x_ = best->x;
    affinity_row_ = i;
    return best->byte;
}

bool Editor::pointer(const ui::PointerEvent& e) {
    if (e.kind == ui::PointerEvent::Kind::leave) {
        pointer_position_.reset();
        return true;
    }
    pointer_position_ = {{e.x, e.y}};
    rebuild();
    if (e.kind == ui::PointerEvent::Kind::scroll) {
        scroll = std::clamp(
            scroll + e.scroll_y, 0.F,
            std::max(0.F, static_cast<float>(rows_.size()) * line_height() - bounds_.height + 16));
        return true;
    }
    if (e.kind == ui::PointerEvent::Kind::press && e.button == ui::PointerButton::left) {
        move(hit(e.x, e.y), e.modifiers.shift);
        dragging_ = true;
        if (e.click_count >= 3) {
            auto line = document->line_at(cursor);
            select(document->line_start(line), line + 1 < document->line_count()
                                                   ? document->line_start(line + 1)
                                                   : document->size());
        } else if (e.click_count == 2) {
            const auto s = document->text();
            auto clicked = cursor;
            // hit() returns a caret edge. Word selection needs the character under
            // the pointer, including the right half of a word's final glyph.
            for (const auto& segment : shape_row(row_at(cursor)).segments)
                if (e.x >= text_x() + segment.left && e.x < text_x() + segment.right) {
                    clicked = segment.begin;
                    break;
                }
            if (clicked == s.size() && clicked > 0)
                clicked = document->previous_grapheme(clicked);
            auto a = clicked, b = clicked;
            const bool whitespace = space_at(s, clicked);
            while (a > 0 && space_at(s, document->previous_grapheme(a)) == whitespace)
                a = document->previous_grapheme(a);
            while (b < s.size() && space_at(s, b) == whitespace)
                b = document->next_grapheme(b);
            select(a, b);
        }
        return true;
    }
    if (e.kind == ui::PointerEvent::Kind::motion && dragging_) {
        if (needs_autoscroll())
            autoscroll(.016F);
        else
            move(hit(e.x, e.y), true);
        return true;
    }
    if (e.kind == ui::PointerEvent::Kind::release) {
        dragging_ = false;
        return true;
    }
    return false;
}

bool Editor::needs_autoscroll() const {
    return dragging_ && pointer_position_ && bounds_.height > 16 &&
           (pointer_position_->second < bounds_.y || pointer_position_->second > bounds_.bottom());
}

bool Editor::autoscroll(float elapsed_seconds) {
    if (!needs_autoscroll() || !std::isfinite(elapsed_seconds) || elapsed_seconds <= 0)
        return false;
    rebuild();
    const auto [x, y] = *pointer_position_;
    const float outside = y < bounds_.y ? y - bounds_.y : y - bounds_.bottom();
    const float speed = std::copysign(std::clamp(std::abs(outside) * 8, 80.F, 1200.F), outside);
    const auto previous = scroll;
    scroll = std::clamp(
        scroll + speed * std::min(elapsed_seconds, .1F), 0.F,
        std::max(0.F, static_cast<float>(rows_.size()) * line_height() - bounds_.height + 16));
    const auto old_cursor = cursor;
    cursor = boundary(hit(x, std::clamp(y, bounds_.y + 8, bounds_.bottom() - 8)));
    document->break_undo_group();
    preedit_.clear();
    preferred_x_.reset();
    reveal_caret_ = false;
    return scroll != previous || cursor != old_cursor;
}

std::vector<Diagnostic> Editor::diagnostics_at(float x, float y) {
    std::vector<Diagnostic> result;
    if (x < text_x() - 3 || x > bounds_.right() || y < bounds_.y || y >= bounds_.bottom())
        return result;
    rebuild();
    const float row_y = y - bounds_.y - 8 + scroll;
    if (row_y < 0)
        return result;
    const auto row_index = static_cast<std::size_t>(row_y / line_height());
    if (row_index >= rows_.size())
        return result;
    auto& row = shape_row(row_index);
    for (const auto& diagnostic : diagnostics) {
        bool matched = false;
        for (const auto& segment : row.segments)
            if (segment.begin < diagnostic.end && segment.end > diagnostic.begin &&
                x >= text_x() + segment.left && x <= text_x() + segment.right)
                matched = true;
        if (diagnostic.begin == diagnostic.end && diagnostic.begin <= document->size())
            for (const auto& stop : row.stops)
                if (stop.byte == diagnostic.begin && std::abs(x - text_x() - stop.x) <= 4)
                    matched = true;
        if (matched)
            result.push_back(diagnostic);
    }
    return result;
}

ui::TextInputState Editor::input_state() const {
    const auto s = document->text();
    const auto caret = boundary(cursor), other = boundary(anchor);
    const auto low = std::min(caret, other), high = std::max(caret, other);
    if (high - low > 3600)
        return {
            .identity = this, .text = "", .cursor = 0, .anchor = 0, .cursor_rect = caret_bounds_};
    auto start = low > 150 ? low - 150 : 0;
    while (start > 0 && (static_cast<unsigned char>(s[start]) & 0xc0) == 0x80)
        --start;
    auto end = std::min(s.size(), start + 3900);
    while (end < s.size() && (static_cast<unsigned char>(s[end]) & 0xc0) == 0x80)
        --end;
    return {.identity = this,
            .text = s.substr(start, end - start),
            .cursor = static_cast<std::int32_t>(caret - start),
            .anchor = static_cast<std::int32_t>(other - start),
            .cursor_rect = caret_bounds_};
}

void Editor::indent(bool remove) {
    const auto s = document->text();
    const auto [a, b] = std::minmax(cursor, anchor);
    const auto first = document->line_start(document->line_at(a));
    const auto last_line = document->line_at(b > a ? b - 1 : b);
    auto end =
        last_line + 1 < document->line_count() ? document->line_start(last_line + 1) : s.size();
    std::string result;
    std::size_t at = first;
    do {
        auto next = s.find('\n', at);
        next = next == std::string::npos ? end : std::min(end, next + 1);
        auto start = at;
        if (remove) {
            if (start < next && s[start] == '\t')
                ++start;
            else
                for (int n = 0; n < 4 && start < next && s[start] == ' '; ++n)
                    ++start;
        } else
            result += "    ";
        result.append(s, start, next - start);
        at = next;
    } while (at < end);
    edit(first, end - first, result);
    select(first, first + result.size());
}

bool Editor::key(const ui::KeyEvent& e) {
    if (can_edit && !can_edit())
        return false;
    normalize_selection();
    rebuild();
    if (e.input_edit) {
        const auto& in = *e.input_edit;
        if ((in.commit && !Document::valid_utf8(*in.commit)) || !Document::valid_utf8(in.preedit))
            return true;
        const auto [a, b] = std::minmax(cursor, anchor);
        if (in.commit || in.before || in.after) {
            const auto s = document->text();
            auto begin = a > in.before ? a - in.before : 0,
                 end = std::min(s.size(), b + static_cast<std::size_t>(in.after));
            while (begin > 0 && (static_cast<unsigned char>(s[begin]) & 0xc0) == 0x80)
                --begin;
            while (end < s.size() && (static_cast<unsigned char>(s[end]) & 0xc0) == 0x80)
                ++end;
            edit(begin, end - begin, in.commit.value_or(""));
        }
        preedit_ = in.preedit;
        preedit_begin_ = in.begin;
        preedit_end_ = in.end;
        return true;
    }
    const auto sym = e.keysym;
    const bool ctrl = e.modifiers.ctrl, shift = e.modifiers.shift;
    if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) {
        select(0, document->size());
        return true;
    }
    if (ctrl && (sym == XKB_KEY_z || sym == XKB_KEY_Z || sym == XKB_KEY_y || sym == XKB_KEY_Y)) {
        const bool redo = shift || sym == XKB_KEY_y || sym == XKB_KEY_Y;
        const auto external = undo_text ? undo_text(redo) : std::optional<std::size_t>{};
        const bool ok =
            undo_text ? external.has_value() : (redo ? document->redo() : document->undo());
        if (ok) {
            cursor = anchor = external.value_or(document->edit_caret());
            diagnostics.clear();
            preedit_.clear();
            affinity_x_.reset();
            reveal_caret_ = true;
            if (changed)
                changed();
            ensure_visible();
        }
        return true;
    }
    const auto s = document->text();
    auto word = [&](bool forward) {
        auto at = cursor;
        if (forward) {
            while (at < s.size() && !space_at(s, at))
                at = document->next_grapheme(at);
            while (at < s.size() && space_at(s, at))
                at = document->next_grapheme(at);
        } else {
            while (at > 0 && space_at(s, document->previous_grapheme(at)))
                at = document->previous_grapheme(at);
            while (at > 0 && !space_at(s, document->previous_grapheme(at)))
                at = document->previous_grapheme(at);
        }
        return at;
    };
    if (sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
        const bool right = sym == XKB_KEY_Right;
        if (ctrl) {
            affinity_x_.reset();
            move(word(right), shift);
            return true;
        }
        if (!shift && cursor != anchor) {
            if (fonts_ && row_at(cursor) == row_at(anchor)) {
                auto& row = shape_row(row_at(cursor));
                const Stop* edge = nullptr;
                for (const auto& stop : row.stops)
                    if (stop.byte == cursor || stop.byte == anchor)
                        if (!edge || (right ? stop.x > edge->x : stop.x < edge->x))
                            edge = &stop;
                if (edge) {
                    const auto destination = edge->byte;
                    affinity_x_ = edge->x;
                    move(destination, false);
                    return true;
                }
            }
            affinity_x_.reset();
            move(right ? std::max(cursor, anchor) : std::min(cursor, anchor), false);
            return true;
        }
        if (fonts_) {
            auto row_index = row_at(cursor);
            auto& row = shape_row(row_index);
            const float x = caret_x(row_index);
            const Stop* next = nullptr;
            for (const auto& stop : row.stops)
                if (right ? (stop.x > x + .01F) : (stop.x < x - .01F))
                    if (!next || (right ? stop.x < next->x : stop.x > next->x))
                        next = &stop;
            if (next) {
                const auto destination = next->byte;
                affinity_x_ = next->x;
                move(destination, shift);
                return true;
            }
            const bool forward = right != row.shape->rtl;
            if ((forward && row_index + 1 < rows_.size()) || (!forward && row_index > 0)) {
                const auto dest = forward ? row_index + 1 : row_index - 1;
                auto& adjacent = shape_row(dest);
                const auto edge = right ? adjacent.stops.front() : adjacent.stops.back();
                affinity_x_ = edge.x;
                affinity_row_ = dest;
                move(edge.byte, shift);
            }
            return true;
        }
        affinity_x_.reset();
        move(right ? document->next_grapheme(cursor) : document->previous_grapheme(cursor), shift);
        return true;
    }
    if (sym == XKB_KEY_Home || sym == XKB_KEY_End) {
        const auto& row = rows_[row_at(cursor)];
        affinity_x_.reset();
        move(ctrl ? (sym == XKB_KEY_Home ? 0 : s.size())
                  : (sym == XKB_KEY_Home ? row.begin : row.end),
             shift);
        return true;
    }
    if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Page_Up ||
        sym == XKB_KEY_Page_Down) {
        const auto row = row_at(cursor);
        if (!preferred_x_)
            preferred_x_ = caret_x(row);
        const auto x = *preferred_x_;
        int delta = (sym == XKB_KEY_Up || sym == XKB_KEY_Page_Up) ? -1 : 1;
        if (sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down)
            delta *= std::max(1, static_cast<int>(bounds_.height / line_height()) - 1);
        const auto dest =
            std::clamp(static_cast<long>(row) + delta, 0L, static_cast<long>(rows_.size() - 1));
        move(hit(text_x() + x,
                 bounds_.y + 8 + static_cast<float>(dest) * line_height() - scroll + 1),
             shift, true);
        preferred_x_ = x;
        return true;
    }
    if (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete) {
        auto a = std::min(cursor, anchor), b = std::max(cursor, anchor);
        const bool group = a == b;
        if (a == b) {
            if (sym == XKB_KEY_BackSpace)
                a = ctrl ? word(false) : document->previous_grapheme(a);
            else
                b = ctrl ? word(true) : document->next_grapheme(b);
        }
        if (a != b)
            edit(a, b - a, "", group);
        return true;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        insert(s.find("\r\n") != std::string::npos ? "\r\n" : "\n");
        return true;
    }
    if ((sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) && !ctrl) {
        if (shift || sym == XKB_KEY_ISO_Left_Tab || cursor != anchor)
            indent(shift || sym == XKB_KEY_ISO_Left_Tab);
        else
            insert("    ");
        return true;
    }
    if (!ctrl && !e.modifiers.alt && !e.modifiers.super && !e.text.empty()) {
        const auto [a, b] = std::minmax(cursor, anchor);
        if (Document::valid_utf8(e.text))
            edit(a, b - a, e.text, a == b);
        return true;
    }
    return false;
}
}  // namespace notaker
