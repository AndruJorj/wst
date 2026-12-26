// waste (wst) - text formatting library (v0.0.8).
//
// What is in here, in plain words:
//   * is_digit / is_letter / is_upper / is_lower / is_space   character-kind tests on a whole text
//   * format_size(bytes)              a byte count as "12 MB", "2 KB", "500 bytes" ...
//   * format_timestamp(seconds)       a number like timestamp() gives, as "YYYY-MM-DD HH:MM:SS"
//   * table_create(headings, rows)    lines up a list of records into one block of text to show
#include "interpreter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace wst {

namespace {

[[noreturn]] void err(const std::string& msg, int line) { throw WasteError(msg, line); }

const std::string& needText(const Value& v, const char* fn, int line) {
    if (v.type != VT::String)
        err(std::string("'") + fn + "' needs text, but got a " + v.typeName() + ".", line);
    return v.str();
}

double needNum(const Value& v, const char* fn, int line) {
    if (v.type != VT::Number)
        err(std::string("'") + fn + "' needs a number, but got a " + v.typeName() + ".", line);
    return v.num;
}

const std::vector<Value>& needList(const Value& v, const char* fn, int line) {
    if (v.type != VT::List)
        err(std::string("'") + fn + "' needs a list, but got a " + v.typeName() + ".", line);
    return v.items();
}

// Every character of "text" must satisfy "pred", and the text must not be empty.
bool everyCharIs(const std::string& s, int (*pred)(int)) {
    if (s.empty()) return false;
    for (unsigned char c : s) if (!pred(c)) return false;
    return true;
}

} // namespace

void Interpreter::registerFormatBuiltins() {
    auto def = [this](const char* name, int mn, int mx, BuiltinFn fn) { builtins[name] = Builtin{mn, mx, std::move(fn)}; };
    using Args = std::vector<Value>;

    // ------------------------------------------------ character tests
    // Each of these asks "is the WHOLE text made of this kind of character?" and needs at least
    // one character to say yes: is_digit("") is false, same as is_digit(" ").
    def("is_digit", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Bool(everyCharIs(needText(a[0], "is_digit", ln), std::isdigit)); });
    def("is_letter", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Bool(everyCharIs(needText(a[0], "is_letter", ln), std::isalpha)); });
    def("is_space", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Bool(everyCharIs(needText(a[0], "is_space", ln), std::isspace)); });
    // is_upper / is_lower: every LETTER in the text must have that case, and there must be at
    // least one letter. Digits, spaces and punctuation are allowed alongside the letters.
    def("is_upper", 1, 1, [](Interpreter&, Args& a, int ln) {
        const std::string& s = needText(a[0], "is_upper", ln);
        bool sawLetter = false;
        for (unsigned char c : s) {
            if (!std::isalpha(c)) continue;
            if (!std::isupper(c)) return Value::Bool(false);
            sawLetter = true;
        }
        return Value::Bool(sawLetter);
    });
    def("is_lower", 1, 1, [](Interpreter&, Args& a, int ln) {
        const std::string& s = needText(a[0], "is_lower", ln);
        bool sawLetter = false;
        for (unsigned char c : s) {
            if (!std::isalpha(c)) continue;
            if (!std::islower(c)) return Value::Bool(false);
            sawLetter = true;
        }
        return Value::Bool(sawLetter);
    });

    // ------------------------------------------------ human-readable size and time
    // format_size(2097152) -> "2 MB". Whole numbers of a unit are shown with no decimal point;
    // anything else gets one decimal place.
    def("format_size", 1, 1, [](Interpreter&, Args& a, int ln) {
        double bytes = needNum(a[0], "format_size", ln);
        if (bytes < 0) err("'format_size' needs a number that is not negative.", ln);
        static const char* units[] = {"bytes", "KB", "MB", "GB", "TB", "PB"};
        double v = bytes;
        int u = 0;
        while (v >= 1024.0 && u < 5) { v /= 1024.0; ++u; }
        if (u == 0 && v == 1.0) return Value::Str("1 byte");
        char buf[48];
        if (std::floor(v) == v) std::snprintf(buf, sizeof buf, "%.0f %s", v, units[u]);
        else std::snprintf(buf, sizeof buf, "%.1f %s", v, units[u]);
        return Value::Str(buf);
    });
    // format_timestamp(0) -> "1970-01-01 00:00:00" (in the computer's local time zone), matching
    // the text current_time() gives for right now. Pairs well with file_modified().
    def("format_timestamp", 1, 1, [](Interpreter&, Args& a, int ln) {
        double secs = needNum(a[0], "format_timestamp", ln);
        std::time_t t = static_cast<std::time_t>(secs);
        char buf[64];
        std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        return Value::Str(buf);
    });

    // ------------------------------------------------ tables
    // table_create(["Name", "Size"], [["kernel", "12 MB"], ["config", "2 KB"]]) gives back one
    // piece of text: a box-drawn table with every column lined up, ready for "show".
    def("table_create", 2, 2, [](Interpreter&, Args& a, int ln) {
        const auto& headingVals = needList(a[0], "table_create", ln);
        const auto& rowVals = needList(a[1], "table_create", ln);
        size_t cols = headingVals.size();
        if (cols == 0) err("'table_create' needs at least one column heading.", ln);

        std::vector<std::string> heading(cols);
        for (size_t c = 0; c < cols; ++c) heading[c] = headingVals[c].toString();

        std::vector<std::vector<std::string>> rows;
        for (const auto& row : rowVals) {
            if (row.type != VT::List)
                err("'table_create' needs every row to be a list, but found a " + std::string(row.typeName()) + ".", ln);
            if (row.items().size() != cols)
                err("'table_create' needs every row to have " + std::to_string(cols) +
                    " value(s), the same as the number of headings, but one row has " + std::to_string(row.items().size()) + ".", ln);
            std::vector<std::string> cells(cols);
            for (size_t c = 0; c < cols; ++c) cells[c] = row.items()[c].toString();
            rows.push_back(std::move(cells));
        }

        std::vector<size_t> width(cols);
        for (size_t c = 0; c < cols; ++c) {
            width[c] = heading[c].size();
            for (const auto& r : rows) width[c] = std::max(width[c], r[c].size());
        }

        auto ruleLine = [&]() {
            std::string s = "+";
            for (size_t c = 0; c < cols; ++c) s += std::string(width[c] + 2, '-') + "+";
            return s;
        };
        auto dataLine = [&](const std::vector<std::string>& cells) {
            std::string s = "|";
            for (size_t c = 0; c < cols; ++c) {
                std::string cell = cells[c];
                cell.resize(width[c], ' ');
                s += " " + cell + " |";
            }
            return s;
        };

        std::string out = ruleLine() + "\n" + dataLine(heading) + "\n" + ruleLine();
        for (const auto& r : rows) out += "\n" + dataLine(r);
        out += "\n" + ruleLine();
        return Value::Str(out);
    });
}

} // namespace wst
