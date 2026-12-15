#include "lexer.hpp"

#include <cctype>
#include <cstdlib>

namespace wst {

static bool isIdStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
static bool isIdChar(char c)  { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

std::vector<Token> tokenize(const std::string& src) {
    std::vector<Token> out;
    const size_t n = src.size();
    size_t i = 0;
    int line = 1;

    auto add = [&](T type, const std::string& text, size_t start, int ln, double num = 0) {
        Token t;
        t.type = type; t.text = text; t.num = num; t.line = ln; t.pos = start; t.end = i;
        out.push_back(t);
    };

    // 300px, 0xFFpx ... "px" is only a suffix when it is not itself the start of a longer name (300pixels).
    auto skipPxSuffix = [&]() {
        if (i + 1 < n && src[i] == 'p' && src[i + 1] == 'x' && !(i + 2 < n && isIdChar(src[i + 2]))) i += 2;
    };

    while (i < n) {
        char c = src[i];

        if (c == '\n') { ++line; ++i; continue; }
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        if (c == '#') {                       // comment to end of line
            while (i < n && src[i] != '\n') ++i;
            continue;
        }

        size_t start = i;
        int startLine = line;

        // ----- numbers (an optional "px" suffix is allowed: 300px) -----
        if (std::isdigit(static_cast<unsigned char>(c))) {
            // v0.0.7: hexadecimal integers, like 0xFF or 0X10. No decimal point or exponent here -- a hex
            // digit already covers 'e' (0x1e5 is one hex number, not "1" times an exponent), and anything
            // after the digits (such as '.') is simply left for the next token, same as "px" below.
            if (c == '0' && i + 1 < n && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                i += 2;
                size_t digitsStart = i;
                while (i < n && std::isxdigit(static_cast<unsigned char>(src[i]))) ++i;
                if (i == digitsStart)
                    throw WasteError("A hexadecimal number needs at least one digit after 0x.", line);
                std::string text = src.substr(start, i - start);
                double value = static_cast<double>(std::strtoull(text.c_str() + 2, nullptr, 16));
                skipPxSuffix();
                add(T::Number, text, start, startLine, value);
                continue;
            }
            while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
            if (i + 1 < n && src[i] == '.' && std::isdigit(static_cast<unsigned char>(src[i + 1]))) {
                ++i;
                while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
            }
            // v0.0.7: scientific notation, like 6.02e23 or 2e-3. Only consumed when a real exponent (an
            // optional sign and then a digit) follows -- otherwise the 'e' is left alone, so "2end" still
            // tokenizes as the number 2 followed by the name "end", exactly as before this change.
            if (i < n && (src[i] == 'e' || src[i] == 'E')) {
                size_t j = i + 1;
                if (j < n && (src[j] == '+' || src[j] == '-')) ++j;
                if (j < n && std::isdigit(static_cast<unsigned char>(src[j]))) {
                    while (j < n && std::isdigit(static_cast<unsigned char>(src[j]))) ++j;
                    i = j;
                }
            }
            std::string text = src.substr(start, i - start);
            double value = std::strtod(text.c_str(), nullptr);
            skipPxSuffix();
            add(T::Number, text, start, startLine, value);
            continue;
        }

        // ----- variables: $name -----
        if (c == '$') {
            ++i;
            if (i >= n || !isIdStart(src[i]))
                throw WasteError("A '$' must be followed by a variable name, like $count.", line);
            while (i < n && isIdChar(src[i])) ++i;
            add(T::Variable, src.substr(start, i - start), start, startLine);
            continue;
        }

        // ----- words -----
        if (isIdStart(c)) {
            while (i < n && isIdChar(src[i])) ++i;
            add(T::Ident, src.substr(start, i - start), start, startLine);
            continue;
        }

        // ----- strings -----
        if (c == '"') {
            ++i;
            std::string s;
            bool closed = false;
            while (i < n) {
                char d = src[i];
                if (d == '"') { ++i; closed = true; break; }
                if (d == '\\' && i + 1 < n) {
                    char e = src[i + 1];
                    i += 2;
                    if (e == 'n') s += '\n';
                    else if (e == 't') s += '\t';
                    else if (e == '"') s += '"';
                    else if (e == '\\') s += '\\';
                    else { s += '\\'; s += e; }
                    if (e == '\n') ++line;
                    continue;
                }
                if (d == '\n') ++line;
                s += d;
                ++i;
            }
            if (!closed)
                throw WasteError("This text is missing its closing double quote (\").", startLine);
            add(T::String, s, start, startLine);
            continue;
        }

        // ----- symbols -----
        auto two = [&](char a, char b) { return c == a && i + 1 < n && src[i + 1] == b; };
        if (two('=', '=')) { i += 2; add(T::EqEq, "==", start, line); continue; }
        if (two('!', '=')) { i += 2; add(T::NotEq, "!=", start, line); continue; }
        if (two('<', '=')) { i += 2; add(T::LessEq, "<=", start, line); continue; }
        if (two('>', '=')) { i += 2; add(T::GreaterEq, ">=", start, line); continue; }
        if (two('+', '=')) { i += 2; add(T::PlusEq, "+=", start, line); continue; }
        if (two('-', '=')) { i += 2; add(T::MinusEq, "-=", start, line); continue; }
        if (two('*', '=')) { i += 2; add(T::StarEq, "*=", start, line); continue; }
        if (two('/', '=')) { i += 2; add(T::SlashEq, "/=", start, line); continue; }
        if (two('%', '=')) { i += 2; add(T::PercentEq, "%=", start, line); continue; }   // v0.0.2
        if (two('^', '=')) { i += 2; add(T::CaretEq, "^=", start, line); continue; }     // v0.0.2

        ++i;
        switch (c) {
            case '+': add(T::Plus, "+", start, line); break;
            case '-': add(T::Minus, "-", start, line); break;
            case '*': add(T::Star, "*", start, line); break;
            case '/': add(T::Slash, "/", start, line); break;
            case '%': add(T::Percent, "%", start, line); break;
            case '^': add(T::Caret, "^", start, line); break;
            case '=': add(T::Assign, "=", start, line); break;
            case '<': add(T::Less, "<", start, line); break;
            case '>': add(T::Greater, ">", start, line); break;
            case '(': add(T::LParen, "(", start, line); break;
            case ')': add(T::RParen, ")", start, line); break;
            case '{': add(T::LBrace, "{", start, line); break;
            case '}': add(T::RBrace, "}", start, line); break;
            case '[': add(T::LBracket, "[", start, line); break;
            case ']': add(T::RBracket, "]", start, line); break;
            case ',': add(T::Comma, ",", start, line); break;
            case '.': add(T::Dot, ".", start, line); break;
            case ':': add(T::Colon, ":", start, line); break;
            case ';': add(T::Semicolon, ";", start, line); break;
            default:  add(T::Unknown, std::string(1, c), start, line); break;
        }
    }

    Token end;
    end.type = T::End; end.line = line; end.pos = n; end.end = n;
    out.push_back(end);
    return out;
}

} // namespace wst
