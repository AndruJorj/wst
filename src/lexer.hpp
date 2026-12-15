// waste (wst) - lexer: turns source text into tokens.
#pragma once

#include <string>
#include <vector>

#include "value.hpp"

namespace wst {

enum class T {
    Number, String, Variable, Ident,
    Plus, Minus, Star, Slash, Percent, Caret,
    Assign, PlusEq, MinusEq, StarEq, SlashEq, PercentEq, CaretEq,
    EqEq, NotEq, Less, LessEq, Greater, GreaterEq,
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Comma, Dot, Colon, Semicolon,
    Unknown, End
};

struct Token {
    T type = T::End;
    std::string text;     // identifier name, variable name (with $), string contents, or the symbol
    double num = 0;       // value of a Number token
    int line = 1;
    size_t pos = 0;       // start offset in the source
    size_t end = 0;       // end offset in the source
};

std::vector<Token> tokenize(const std::string& src);

} // namespace wst
