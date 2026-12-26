// waste (wst) - parser: tokens -> syntax tree.
#pragma once

#include <string>
#include <unordered_set>
#include <vector>

#include "ast.hpp"
#include "lexer.hpp"

namespace wst {

class Parser {
public:
    Parser(std::vector<Token> tokens, const std::string& source);
    std::vector<StmtP> parseProgram();

private:
    std::vector<Token> toks;
    const std::string& src;
    size_t pos = 0;
    // Names of functions the program declares itself. A v0.0.2 statement word (unless, use, ...)
    // is NOT treated as a keyword when the program already uses that word as a function name,
    // so programs written before those words existed keep working.
    std::unordered_set<std::string> userFns;

    // token helpers
    const Token& peek(size_t n = 0) const;
    const Token& advance();
    bool is(T t, size_t n = 0) const;
    bool isWord(const char* w, size_t n = 0) const;
    [[noreturn]] void fail(const std::string& msg, int line) const;
    [[noreturn]] void failHere(const std::string& msg) const;
    std::string describe(const Token& t) const;
    void expect(T t, const std::string& msg);
    void expectSemi(const std::string& what);
    void expectWord(const char* w, const std::string& msg);

    // statements
    StmtP parseStatement();
    std::vector<StmtP> parseBlock(const std::string& what);
    StmtP parseAssignment();
    StmtP parseFunction();
    StmtP parseTry();
    StmtP parseWriteFile(bool append);
    StmtP parseAddRemove(bool add);
    StmtP parseWindowCommand(bool open);
    StmtP parseCommandCall();
    // v0.0.2
    StmtP parseUnlessUntil(bool unless);
    StmtP parseChoose();
    StmtP parseStep(bool increase);
    StmtP parseInsert();
    StmtP parseUse();
    // v0.0.6 (second batch)
    StmtP parseSwap();
    StmtP parseAssert();
    StmtP parseRetry();
    StmtP parseWhen();
    StmtP parseStopWatching();
    StmtP parseTransaction();
    StmtP parseAbort();
    StmtP parseUndo();
    ExprP parseWatchPath();
    // v0.0.3 text interpolation:  fill "Hello, {$name}!"
    ExprP buildTemplate(const std::string& raw, int line);
    ExprP parseEmbedded(const std::string& text, int line);
    // v0.0.4 list-building loop:  for each $n in $list where $n > 1 give $n * 2
    ExprP parseComprehension();

    // GUI
    StmtP parseWindow();
    std::vector<std::pair<std::string, ExprP>> parsePropBlock();
    void parseBody(WindowDef& w);
    void parseElement(WindowDef& w);

    // expressions
    ExprP parseTarget();
    ExprP parseExpression();
    ExprP parseOr();
    ExprP parseAnd();
    ExprP parseNot();
    ExprP parseComparison();
    ExprP parseAdditive();
    ExprP parseMultiplicative();
    ExprP parseUnary();
    ExprP parsePower();
    ExprP parsePostfix();
    ExprP parsePrimary();
};

} // namespace wst
