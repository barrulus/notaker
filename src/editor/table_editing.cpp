#include "table_editing.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <md4c.h>
#include <optional>
#include <regex>
#include <vector>

namespace notaker {
namespace {
struct ParsedRow {
    std::optional<std::size_t> begin;
    std::size_t end{}, columns{};
};

struct ParsedTable {
    std::size_t search_begin{};
    bool unsupported{};
    std::vector<ParsedRow> rows;
};

struct Parser {
    std::string_view source;
    std::vector<ParsedTable> tables;
    std::size_t last_end{};
    unsigned containers{};
    bool in_table{}, in_row{};
};

int enter_block(MD_BLOCKTYPE type, void*, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (type == MD_BLOCK_QUOTE || type == MD_BLOCK_LI)
        ++p.containers;
    if (type == MD_BLOCK_TABLE) {
        p.tables.push_back({p.last_end, p.containers != 0, {}});
        p.in_table = true;
    } else if (type == MD_BLOCK_TR) {
        p.tables.back().rows.emplace_back();
        p.in_row = true;
    } else if ((type == MD_BLOCK_TH || type == MD_BLOCK_TD) && p.in_row)
        ++p.tables.back().rows.back().columns;
    return 0;
}

int leave_block(MD_BLOCKTYPE type, void*, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (type == MD_BLOCK_QUOTE || type == MD_BLOCK_LI)
        --p.containers;
    if (type == MD_BLOCK_TABLE)
        p.in_table = false;
    else if (type == MD_BLOCK_TR)
        p.in_row = false;
    return 0;
}

int enter_span(MD_SPANTYPE type, void*, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (p.in_table && type == MD_SPAN_IMG)
        p.tables.back().unsupported = true;
    return 0;
}

int text(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size, void* user) {
    auto& p = *static_cast<Parser*>(user);
    if (p.in_table && type == MD_TEXT_CODE &&
        std::string_view(text, size).find('|') != std::string_view::npos)
        p.tables.back().unsupported = true;
    const auto address = reinterpret_cast<std::uintptr_t>(text);
    const auto start = reinterpret_cast<std::uintptr_t>(p.source.data());
    if (address >= start && address - start <= p.source.size() &&
        size <= p.source.size() - (address - start)) {
        const auto begin = address - start, end = begin + size;
        p.last_end = std::max(p.last_end, end);
        if (p.in_row && size) {
            auto& row = p.tables.back().rows.back();
            row.begin = row.begin ? std::min(*row.begin, begin) : begin;
            row.end = std::max(row.end, end);
        }
    }
    return 0;
}

struct Line {
    std::size_t begin{}, end{}, next{};
    std::string newline;
};

Line line_at(std::string_view source, std::size_t begin) {
    const auto newline = source.find('\n', begin);
    const auto next = newline == source.npos ? source.size() : newline + 1;
    auto end = newline == source.npos ? source.size() : newline;
    if (end > begin && source[end - 1] == '\r')
        --end;
    return {begin, end, next, std::string(source.substr(end, next - end))};
}

struct Cells {
    std::string prefix, suffix;
    std::vector<std::string> values;
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
};

std::optional<Cells> split(std::string_view source, const Line& line) {
    const auto first = source.find_first_not_of(" \t", line.begin);
    if (first == source.npos || first >= line.end || first - line.begin > 3 || source[first] == '>')
        return {};
    static const std::regex list_prefix(R"(^ {0,3}([-+*]|[0-9]{1,9}[.)])[ \t]+)");
    if (std::regex_search(std::string(source.substr(line.begin, line.end - line.begin)),
                          list_prefix))
        return {};
    std::vector<std::size_t> pipes;
    for (auto at = first; at < line.end; ++at) {
        if (source[at] == '\\' && at + 1 < line.end)
            ++at;
        else if (source[at] == '|')
            pipes.push_back(at);
    }
    if (pipes.empty())
        return {};
    Cells cells;
    auto begin = first, end = line.end;
    const bool leading = pipes.front() == first;
    if (leading) {
        begin = pipes.front() + 1;
        cells.prefix = std::string(source.substr(line.begin, begin - line.begin));
        pipes.erase(pipes.begin());
    } else
        cells.prefix = std::string(source.substr(line.begin, first - line.begin)) + "|";
    if (!pipes.empty() &&
        source.substr(pipes.back() + 1, line.end - pipes.back() - 1).find_first_not_of(" \t") ==
            source.npos) {
        end = pipes.back();
        cells.suffix = std::string(source.substr(end, line.end - end));
        pipes.pop_back();
    } else
        cells.suffix = "|";
    auto append = [&](std::size_t a, std::size_t b) {
        cells.values.emplace_back(source.substr(a, b - a));
        while (a < b && (source[a] == ' ' || source[a] == '\t'))
            ++a;
        while (b > a && (source[b - 1] == ' ' || source[b - 1] == '\t'))
            --b;
        cells.ranges.emplace_back(a, b);
    };
    for (const auto pipe : pipes) {
        append(begin, pipe);
        begin = pipe + 1;
    }
    append(begin, end);
    return cells;
}

bool delimiter(const Cells& cells) {
    return std::all_of(cells.values.begin(), cells.values.end(), [](std::string_view value) {
        const auto first = value.find_first_not_of(" \t");
        if (first == value.npos)
            return false;
        value = value.substr(first, value.find_last_not_of(" \t") - first + 1);
        if (value.starts_with(':'))
            value.remove_prefix(1);
        if (value.ends_with(':'))
            value.remove_suffix(1);
        return !value.empty() && value.find_first_not_of('-') == value.npos;
    });
}

struct Table {
    std::vector<Line> lines;  // Header, delimiter, then body rows.
    std::vector<Cells> cells;
    std::size_t columns{};
};

std::vector<ParsedTable> parse_tables(std::string_view source) {
    Parser context{source, {}};
    MD_PARSER parser{};
    parser.flags = MD_FLAG_TABLES | MD_FLAG_TASKLISTS | MD_FLAG_STRIKETHROUGH |
                   MD_FLAG_PERMISSIVEAUTOLINKS | MD_FLAG_NOHTML;
    parser.enter_block = enter_block;
    parser.leave_block = leave_block;
    parser.enter_span = enter_span;
    parser.leave_span = [](MD_SPANTYPE, void*, void*) { return 0; };
    parser.text = text;
    if (source.size() > std::numeric_limits<MD_SIZE>::max() ||
        md_parse(source.data(), static_cast<MD_SIZE>(source.size()), &parser, &context) != 0)
        return {};
    return context.tables;
}

std::vector<Table> tables(std::string_view source) {
    const auto parsed_tables = parse_tables(source);
    std::vector<Table> result;
    std::size_t located_end = 0;
    for (std::size_t table_index = 0; table_index < parsed_tables.size(); ++table_index) {
        const auto& parsed = parsed_tables[table_index];
        if (parsed.unsupported || parsed.rows.empty())
            continue;
        const auto known = std::find_if(parsed.rows.begin(), parsed.rows.end(),
                                        [](const auto& row) { return row.begin.has_value(); });
        const auto search_begin = std::max(parsed.search_begin, located_end);
        auto begin = search_begin ? source.rfind('\n', search_begin - 1) : source.npos;
        begin = begin == source.npos ? 0 : begin + 1;
        for (; begin < source.size();) {
            const auto header = line_at(source, begin);
            // A table cannot begin after any source text its parser callbacks saw.
            if (known != parsed.rows.end() && begin > *known->begin)
                break;
            if (header.next == source.size())
                break;
            const auto rule = line_at(source, header.next);
            const auto heading_cells = split(source, header), rule_cells = split(source, rule);
            if (heading_cells && rule_cells && delimiter(*rule_cells) &&
                heading_cells->values.size() == parsed.rows.front().columns &&
                rule_cells->values.size() == parsed.rows.front().columns) {
                Table table{
                    {header, rule}, {*heading_cells, *rule_cells}, parsed.rows.front().columns};
                auto next = rule.next;
                bool valid =
                    !parsed.rows.front().begin || (*parsed.rows.front().begin >= header.begin &&
                                                   parsed.rows.front().end <= header.end);
                for (std::size_t i = 1; valid && i < parsed.rows.size(); ++i) {
                    const auto row = line_at(source, next);
                    const auto row_cells = split(source, row);
                    valid = row_cells && row_cells->values.size() == table.columns &&
                            parsed.rows[i].columns == table.columns &&
                            (!parsed.rows[i].begin ||
                             (*parsed.rows[i].begin >= row.begin && parsed.rows[i].end <= row.end));
                    if (valid) {
                        table.lines.push_back(row);
                        table.cells.push_back(*row_cells);
                    }
                    next = row.next;
                }
                if (valid && known == parsed.rows.end()) {
                    // Empty cells have no text source callbacks. Confirm the
                    // candidate's parser ordinal rather than mistaking an
                    // earlier nested/irregular table or fenced example for it.
                    const auto prefix = parse_tables(source.substr(0, table.lines.back().next));
                    valid = prefix.size() == table_index + 1 && !prefix.back().unsupported &&
                            prefix.back().rows.size() == parsed.rows.size();
                }
                if (valid) {
                    located_end = table.lines.back().next;
                    result.push_back(std::move(table));
                    break;
                }
            }
            if (header.next <= begin)
                break;
            begin = header.next;
        }
    }
    return result;
}

std::string render(const Cells& cells) {
    auto result = cells.prefix;
    for (std::size_t i = 0; i < cells.values.size(); ++i) {
        if (i)
            result += '|';
        result += cells.values[i];
    }
    return result + cells.suffix;
}
}  // namespace

TableEditResult edit_markdown_table(std::string_view source, std::size_t cursor,
                                    TableOperation operation) {
    TableEditResult result{std::string(source), {}};
    auto fail = [&](std::string message) {
        result.error = std::move(message);
        return result;
    };
    const auto parsed = tables(source);
    const auto found = std::find_if(parsed.begin(), parsed.end(), [&](const Table& table) {
        return cursor >= table.lines.front().begin && cursor <= table.lines.back().end;
    });
    if (found == parsed.end())
        return fail("Select a cell in a regular table. Complex tables need Source mode.");
    auto table = *found;
    std::size_t row = 0, column = 0;
    for (std::size_t i = 0; i < table.lines.size(); ++i)
        if (cursor >= table.lines[i].begin && cursor <= table.lines[i].end) {
            row = i == 1 ? 0 : i;
            break;
        }
    const auto& selected_cells = table.cells[row].ranges;
    for (std::size_t i = 0; i < selected_cells.size(); ++i) {
        column = i;
        if (cursor <= selected_cells[i].second)
            break;
    }
    std::vector<std::string> contents, endings;
    for (const auto& line : table.lines) {
        contents.emplace_back(source.substr(line.begin, line.end - line.begin));
        endings.push_back(line.newline);
    }
    const auto newline = table.lines.front().newline;
    const auto begin = table.lines.front().begin, end = table.lines.back().next;
    switch (operation) {
        case TableOperation::insert_row_above:
        case TableOperation::insert_row_below: {
            const auto index = row == 0 ? 2 : row + (operation == TableOperation::insert_row_below);
            std::string added = "|";
            for (std::size_t i = 0; i < table.columns; ++i)
                added += "  |";
            contents.insert(contents.begin() + index, added);
            endings.insert(endings.begin() + index, newline);
            if (index == contents.size() - 1) {
                endings.back() = endings[index - 1];
                endings[index - 1] = newline;
            }
            row = index;
            break;
        }
        case TableOperation::delete_row:
            if (row == 0)
                return fail("Keep the header row. Select a body row to delete.");
            if (row == contents.size() - 1)
                endings[row - 1] = endings[row];
            contents.erase(contents.begin() + row);
            endings.erase(endings.begin() + row);
            row = std::min(row, contents.size() - 1);
            if (row == 1)
                row = 0;
            break;
        case TableOperation::move_row_up:
        case TableOperation::move_row_down: {
            if (row == 0)
                return fail("Keep the header row. Select a body row to move.");
            if (operation == TableOperation::move_row_up && row == 2)
                return fail("This is already the first body row.");
            if (operation == TableOperation::move_row_down && row + 1 == contents.size())
                return fail("This is already the last body row.");
            const auto next = operation == TableOperation::move_row_up ? row - 1 : row + 1;
            std::swap(contents[row], contents[next]);
            row = next;
            break;
        }
        case TableOperation::insert_column_left:
        case TableOperation::insert_column_right: {
            const auto index = column + (operation == TableOperation::insert_column_right);
            for (std::size_t i = 0; i < table.cells.size(); ++i) {
                auto& cells = table.cells[i];
                cells.values.insert(cells.values.begin() + index, i == 1 ? " --- " : "  ");
                contents[i] = render(cells);
            }
            ++table.columns;
            column = index;
            break;
        }
        case TableOperation::delete_column:
            if (table.columns == 1)
                return fail("Keep at least one column in the table.");
            for (std::size_t i = 0; i < table.cells.size(); ++i) {
                auto& cells = table.cells[i];
                cells.values.erase(cells.values.begin() + column);
                contents[i] = render(cells);
            }
            --table.columns;
            column = std::min(column, table.columns - 1);
            break;
        case TableOperation::move_column_left:
        case TableOperation::move_column_right: {
            if (operation == TableOperation::move_column_left && column == 0)
                return fail("This is already the first column.");
            if (operation == TableOperation::move_column_right && column + 1 == table.columns)
                return fail("This is already the last column.");
            const auto next =
                operation == TableOperation::move_column_left ? column - 1 : column + 1;
            for (std::size_t i = 0; i < table.cells.size(); ++i) {
                auto& cells = table.cells[i];
                std::swap(cells.values[column], cells.values[next]);
                contents[i] = render(cells);
            }
            column = next;
            break;
        }
    }
    std::string replacement;
    for (std::size_t i = 0; i < contents.size(); ++i)
        replacement += contents[i] + endings[i];
    auto updated = std::string(source);
    updated.replace(begin, end - begin, replacement);
    const auto verified = tables(updated);
    const auto target = std::find_if(verified.begin(), verified.end(), [&](const Table& item) {
        return item.lines.front().begin == begin;
    });
    if (target == verified.end() || target->columns != table.columns ||
        target->lines.size() != contents.size())
        return fail("This edit would change the table structure. Use Source mode instead.");
    result.source = std::move(updated);
    result.selection_begin = target->cells[row].ranges[column].first;
    result.selection_end = target->cells[row].ranges[column].second;
    return result;
}
}  // namespace notaker
