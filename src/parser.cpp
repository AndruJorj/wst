#include "parser.hpp"

#include <fstream>
#include <iterator>
#include <memory>

namespace wst {

// Collects the names of the functions a program defines. Helper files loaded with  use "file.wst";  are read
// too (best effort, a few levels deep), so a statement word such as swap or assert never takes over a call to
// a function that a helper file really defines.
static void collectFunctionNames(const std::vector<Token>& tk, std::unordered_set<std::string>& names,
                                 std::unordered_set<std::string>& seenFiles, int depth) {
    for (size_t i = 0; i + 1 < tk.size(); ++i) {
        if (tk[i].type != T::Ident) continue;
        if (tk[i].text == "function" && tk[i + 1].type == T::Ident) names.insert(tk[i + 1].text);
        if (tk[i].text == "use" && tk[i + 1].type == T::String && depth < 8 && seenFiles.insert(tk[i + 1].text).second) {
            std::ifstream in(tk[i + 1].text, std::ios::binary);
            if (!in) continue;
            std::string code((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (code.size() >= 3 && code.compare(0, 3, "\xEF\xBB\xBF") == 0) code.erase(0, 3);
            try { collectFunctionNames(tokenize(code), names, seenFiles, depth + 1); }
            catch (const WasteError&) {}   // a broken helper file is reported when it is really loaded
        }
    }
}

Parser::Parser(std::vector<Token> tokens, const std::string& source)
    : toks(std::move(tokens)), src(source) {
    std::unordered_set<std::string> seenFiles;
    collectFunctionNames(toks, userFns, seenFiles, 0);
}

// ------------------------------------------------------------ helpers

const Token& Parser::peek(size_t n) const {
    size_t i = pos + n;
    if (i >= toks.size()) i = toks.size() - 1;
    return toks[i];
}

const Token& Parser::advance() {
    const Token& t = toks[pos];
    if (pos < toks.size() - 1) ++pos;
    return t;
}

bool Parser::is(T t, size_t n) const { return peek(n).type == t; }

bool Parser::isWord(const char* w, size_t n) const {
    return peek(n).type == T::Ident && peek(n).text == w;
}

void Parser::fail(const std::string& msg, int line) const { throw WasteError(msg, line); }

void Parser::failHere(const std::string& msg) const { throw WasteError(msg, peek().line); }

std::string Parser::describe(const Token& t) const {
    switch (t.type) {
        case T::End:     return "the end of the file";
        case T::String:  return "the text \"" + t.text + "\"";
        case T::Number:  return "the number " + t.text;
        default:         return "'" + t.text + "'";
    }
}

void Parser::expect(T t, const std::string& msg) {
    if (!is(t)) {
        if (is(T::End)) failHere(msg + " (reached the end of the file)");
        failHere(msg + " (found " + describe(peek()) + ")");
    }
    advance();
}

void Parser::expectSemi(const std::string& what) {
    if (!is(T::Semicolon)) {
        int ln = pos > 0 ? toks[pos - 1].line : peek().line;
        fail("Missing ';' at the end of this " + what +
             " (every statement must end with a semicolon).", ln);
    }
    advance();
}

void Parser::expectWord(const char* w, const std::string& msg) {
    if (!isWord(w)) failHere(msg + " (found " + describe(peek()) + ")");
    advance();
}

// ------------------------------------------------------------ statements

std::vector<StmtP> Parser::parseProgram() {
    std::vector<StmtP> prog;
    while (!is(T::End)) prog.push_back(parseStatement());
    return prog;
}

std::vector<StmtP> Parser::parseBlock(const std::string& what) {
    int openLine = peek().line;
    expect(T::LBrace, "Expected '{' to start the " + what + " block");
    std::vector<StmtP> body;
    while (!is(T::RBrace)) {
        if (is(T::End))
            fail("The '{' on line " + std::to_string(openLine) + " is never closed. Did you forget a '}'?", openLine);
        body.push_back(parseStatement());
    }
    advance();  // }
    return body;
}

StmtP Parser::parseStatement() {
    const Token& t = peek();
    int line = t.line;

    if (t.type == T::Variable) return parseAssignment();
    if (t.type == T::Less) return parseWindow();

    if (t.type == T::Ident) {
        const std::string& w = t.text;

        if (w == "show") {
            advance();
            auto s = std::make_shared<Stmt>(SK::Show, line);
            if (!is(T::Semicolon)) {
                s->args.push_back(parseExpression());
                while (is(T::Comma)) { advance(); s->args.push_back(parseExpression()); }
            }
            expectSemi("show statement");
            return s;
        }
        if (w == "if") {
            advance();
            auto s = std::make_shared<Stmt>(SK::If, line);
            s->cond = parseExpression();
            s->body = parseBlock("if");
            if (isWord("else")) {
                advance();
                if (isWord("if")) s->elseBody.push_back(parseStatement());
                else s->elseBody = parseBlock("else");
            }
            return s;
        }
        if (w == "else") fail("'else' must come right after the '}' of an 'if' block.", line);
        if (w == "repeat") {
            advance();
            auto s = std::make_shared<Stmt>(SK::Repeat, line);
            s->cond = parseExpression();
            expectWord("times", "Expected the word 'times' after the repeat count, like: repeat 3 times { ... }");
            s->body = parseBlock("repeat");
            return s;
        }
        if (w == "while") {
            advance();
            auto s = std::make_shared<Stmt>(SK::While, line);
            s->cond = parseExpression();
            s->body = parseBlock("while");
            return s;
        }
        if (w == "for") {
            advance();
            expectWord("each", "Expected 'each' after 'for', like: for each $item in $list { ... }");
            if (!is(T::Variable)) failHere("Expected a variable name after 'for each', like $item");
            auto s = std::make_shared<Stmt>(SK::ForEach, line);
            s->name = advance().text;
            if (isWord("from")) {
                // counting loop:  for each $i from 1 to 10 [by 2] { ... }
                // v0.0.4: no list is built; the numbers are produced one at a time.
                advance();
                s->flag = true;
                s->args.push_back(parseExpression());
                expectWord("to", "Expected 'to' in the counting loop, like: for each $i from 1 to 10 { ... }");
                s->args.push_back(parseExpression());
                if (isWord("by")) { advance(); s->args.push_back(parseExpression()); }
            } else {
                expectWord("in", "Expected 'in' after the loop variable");
                s->value = parseExpression();
            }
            // v0.0.4: only run the block for items that pass a test:  for each $n in $list where $n > 2 { ... }
            if (isWord("where")) { advance(); s->cond = parseExpression(); }
            s->body = parseBlock("for each");
            return s;
        }
        if (w == "stop" && isWord("watching", 1)) return parseStopWatching();
        if (w == "stop" || w == "skip") {
            advance();
            auto s = std::make_shared<Stmt>(w == "stop" ? SK::Stop : SK::Skip, line);
            expectSemi(w + " statement");
            return s;
        }
        if (w == "function") return parseFunction();
        if (w == "return") {
            advance();
            auto s = std::make_shared<Stmt>(SK::Return, line);
            if (!is(T::Semicolon)) s->value = parseExpression();
            expectSemi("return statement");
            return s;
        }
        if (w == "try") return parseTry();
        if (w == "catch") fail("'catch' must come right after the '}' of a 'try' block.", line);
        if (w == "throw") {
            advance();
            auto s = std::make_shared<Stmt>(SK::Throw, line);
            s->value = parseExpression();
            expectSemi("throw statement");
            return s;
        }
        if (w == "write") return parseWriteFile(false);
        if (w == "append") return parseWriteFile(true);
        if (w == "add") return parseAddRemove(true);
        if (w == "remove") return parseAddRemove(false);
        if (w == "global") {
            advance();
            auto s = std::make_shared<Stmt>(SK::Global, line);
            do {
                if (!is(T::Variable)) failHere("Expected a variable name after 'global', like: global $total;");
                s->params.push_back(advance().text);
            } while (is(T::Comma) && (advance(), true));
            expectSemi("global statement");
            return s;
        }
        if (w == "open") return parseWindowCommand(true);
        if (w == "close") return parseWindowCommand(false);

        // v0.0.2 statement words (skipped if the program defines a function with the same name)
        if (!userFns.count(w)) {
            if (w == "unless")   return parseUnlessUntil(true);
            if (w == "until")    return parseUnlessUntil(false);
            if (w == "choose")   return parseChoose();
            if (w == "increase") return parseStep(true);
            if (w == "decrease") return parseStep(false);
            if (w == "insert")   return parseInsert();
            if (w == "use")      return parseUse();
            // v0.0.6 (second batch)
            if (w == "swap")     return parseSwap();
            if (w == "assert")   return parseAssert();
            if (w == "retry")    return parseRetry();
            if (w == "when")     return parseWhen();   // v0.0.6 (observable values)
            if (w == "transaction") return parseTransaction();   // v0.0.6 (transactions)
            if (w == "abort")    return parseAbort();
            if (w == "undo")     return parseUndo();
        }

        return parseCommandCall();
    }

    if (t.type == T::RBrace) failHere("Found a '}' with no matching '{'.");
    failHere("I did not expect " + describe(t) + " here. A statement should start with a $variable or a word like show, if, repeat, while, for, function.");
}

StmtP Parser::parseAssignment() {
    int line = peek().line;
    ExprP target = parseTarget();
    std::string op;
    switch (peek().type) {
        case T::Assign:   op = "="; break;
        case T::PlusEq:   op = "+="; break;
        case T::MinusEq:  op = "-="; break;
        case T::StarEq:   op = "*="; break;
        case T::SlashEq:  op = "/="; break;
        case T::PercentEq: op = "%="; break;   // v0.0.2
        case T::CaretEq:  op = "^="; break;     // v0.0.2
        default:
            fail("Expected '=' after the variable. Assignments look like:  $name = value;", line);
    }
    advance();
    auto s = std::make_shared<Stmt>(SK::Assign, line);
    s->target = target;
    s->op = op;
    s->value = parseExpression();
    // The spec's dictionary example ends with a bare '}', so a ';' is optional there.
    if (!is(T::Semicolon) && pos > 0 && toks[pos - 1].type == T::RBrace) return s;
    expectSemi("assignment");
    return s;
}

StmtP Parser::parseFunction() {
    int line = peek().line;
    advance();  // function
    if (!is(T::Ident)) failHere("Expected a function name after 'function', like: function greet $name { ... }");
    auto s = std::make_shared<Stmt>(SK::FuncDecl, line);
    s->name = advance().text;
    bool parens = false;
    if (is(T::LParen)) { parens = true; advance(); }
    bool sawDefault = false;
    while (is(T::Variable)) {
        s->params.push_back(advance().text);
        if (is(T::Assign)) {                       // v0.0.2 default value:  function f $a, $b = 10 { ... }
            advance();
            s->defaults.push_back(parseExpression());
            sawDefault = true;
        } else {
            if (sawDefault) failHere("A parameter without a default value cannot come after one that has a default value.");
            s->defaults.push_back(nullptr);
        }
        if (is(T::Comma)) advance(); else break;
    }
    if (parens) expect(T::RParen, "Expected ')' after the parameter list");
    s->body = parseBlock("function");
    return s;
}

StmtP Parser::parseTry() {
    int line = peek().line;
    advance();  // try
    auto s = std::make_shared<Stmt>(SK::Try, line);
    s->body = parseBlock("try");
    if (!isWord("catch")) failHere("A 'try' block must be followed by 'catch { ... }'");
    advance();
    s->name = "$error";
    if (is(T::Variable)) s->name = advance().text;
    s->elseBody = parseBlock("catch");
    return s;
}

StmtP Parser::parseWriteFile(bool append) {
    int line = peek().line;
    advance();  // write / append
    auto s = std::make_shared<Stmt>(SK::WriteFile, line);
    s->flag = append;
    s->value = parseExpression();
    expectWord("to", std::string("Expected 'to file' after the text to ") + (append ? "append" : "write") +
                         ", like: write \"hi\" to file \"a.txt\";");
    expectWord("file", "Expected the word 'file' after 'to'");
    s->target = parseExpression();
    expectSemi(append ? "append statement" : "write statement");
    return s;
}

StmtP Parser::parseAddRemove(bool add) {
    int line = peek().line;
    advance();
    auto s = std::make_shared<Stmt>(add ? SK::AddTo : SK::RemoveFrom, line);
    s->value = parseExpression();
    if (add) expectWord("to", "Expected 'to' like: add 5 to $list;");
    else     expectWord("from", "Expected 'from' like: remove 2 from $list;");
    if (!is(T::Variable)) failHere("Expected a variable after '" + std::string(add ? "to" : "from") + "'");
    s->target = parseTarget();
    expectSemi(add ? "add statement" : "remove statement");
    return s;
}

StmtP Parser::parseWindowCommand(bool open) {
    int line = peek().line;
    advance();  // open / close
    expectWord("window", std::string("Expected the word 'window' after '") + (open ? "open" : "close") +
                             "', like: " + (open ? "open" : "close") + " window \"main\";");
    auto s = std::make_shared<Stmt>(open ? SK::OpenWindow : SK::CloseWindow, line);
    if (is(T::Ident) && is(T::Semicolon, 1) && !isWord("true") && !isWord("false")) {
        auto lit = std::make_shared<Expr>(EK::Lit, line);
        lit->lit = Value::Str(advance().text);
        s->value = lit;
    } else {
        s->value = parseExpression();
    }
    expectSemi(open ? "open window statement" : "close window statement");
    return s;
}

// greet "Alex", 5;     (a function call written without parentheses)
// greet("Alex", 5);    (normal call)
StmtP Parser::parseCommandCall() {
    int line = peek().line;
    auto s = std::make_shared<Stmt>(SK::ExprStmt, line);
    if (is(T::LParen, 1)) {
        s->value = parseExpression();
    } else {
        auto call = std::make_shared<Expr>(EK::Call, line);
        call->name = advance().text;
        if (!is(T::Semicolon)) {
            call->items.push_back(parseExpression());
            while (is(T::Comma)) { advance(); call->items.push_back(parseExpression()); }
        }
        s->value = call;
    }
    expectSemi("statement");
    return s;
}

// ------------------------------------------------------------ v0.0.4 list-building loops

// A "for each" that is used as a VALUE builds a new list:
//   $squares = for each $n in range(1, 5) give $n ^ 2;
//   $big     = for each $n in $nums where $n > 10;                   (keeps the items that pass the test)
//   $names   = for each $p in $people where $p.age >= 18 give $p.name;
//   $odds    = for each $i from 1 to 9 by 2 give $i;
ExprP Parser::parseComprehension() {
    int line = peek().line;
    advance(); advance();  // for each
    if (!is(T::Variable)) failHere("Expected a variable name after 'for each', like $item");
    auto e = std::make_shared<Expr>(EK::Comprehension, line);
    e->name = advance().text;
    e->items.push_back(nullptr);          // slot 0 = the 'give' value, filled in below
    if (isWord("from")) {
        advance();
        e->op = "count";
        e->items.push_back(parseExpression());
        expectWord("to", "Expected 'to' in the counting loop, like: for each $i from 1 to 10 give $i");
        e->items.push_back(parseExpression());
        if (isWord("by")) { advance(); e->items.push_back(parseExpression()); }
    } else {
        expectWord("in", "Expected 'in' after the loop variable");
        e->a = parseExpression();
    }
    if (isWord("where")) { advance(); e->b = parseExpression(); }
    if (isWord("give")) {
        advance();
        e->items[0] = parseExpression();
    } else if (e->b) {                    // "where" alone keeps the items themselves
        auto v = std::make_shared<Expr>(EK::Var, line);
        v->name = e->name;
        e->items[0] = v;
    } else {
        failHere("Expected 'where' or 'give' after the list, like: for each $n in $list give $n * 2");
    }
    return e;
}

// ------------------------------------------------------------ v0.0.3 text interpolation

// Parses the text between { and } as one ordinary expression. Errors and runtime errors inside it
// are reported on the line of the text itself.
ExprP Parser::parseEmbedded(const std::string& text, int line) {
    try {
        std::vector<Token> tk = tokenize(text);
        for (auto& t : tk) t.line = line;
        Parser inner(std::move(tk), text);
        ExprP e = inner.parseExpression();
        if (!inner.is(T::End))
            inner.failHere("Only one value can go inside { } (found " + inner.describe(inner.peek()) + ")");
        return e;
    } catch (const WasteError& err) {
        throw WasteError(std::string("Inside the { } of this text: ") + err.what(), line);
    }
}

// Turns  Hello, {$name}! You have { length($items) } items.  into  "" + "Hello, " + $name + ...
// Inside the text:  { expression }  is replaced by its value;  \{  and  \}  give a literal brace.
// (Because the text is an ordinary "..." string, a quote inside { } is written \" .)
ExprP Parser::buildTemplate(const std::string& raw, int line) {
    auto lit = [&](const std::string& s) {
        auto e = std::make_shared<Expr>(EK::Lit, line);
        e->lit = Value::Str(s);
        return e;
    };
    auto join = [&](ExprP a, ExprP b) {
        auto e = std::make_shared<Expr>(EK::Binary, line);
        e->op = "+"; e->a = a; e->b = b;      // text + anything joins as text, so the result is always text
        return e;
    };
    ExprP acc = lit("");
    std::string text;
    const size_t n = raw.size();
    size_t i = 0;
    while (i < n) {
        char c = raw[i];
        if (c == '\\' && i + 1 < n && (raw[i + 1] == '{' || raw[i + 1] == '}')) { text += raw[i + 1]; i += 2; continue; }
        if (c == '}')
            fail("A '}' in this text has no matching '{'. To show a brace itself, write \\} (and \\{ for the opening one).", line);
        if (c == '{') {
            size_t j = i + 1;
            int depth = 1;
            bool inText = false;                       // skip over "..." inside the braces
            for (; j < n; ++j) {
                char d = raw[j];
                if (inText) { if (d == '\\' && j + 1 < n) ++j; else if (d == '"') inText = false; continue; }
                if (d == '"') inText = true;
                else if (d == '{') ++depth;
                else if (d == '}' && --depth == 0) break;
            }
            if (j >= n)
                fail("This '{' in the text is never closed with a '}'. To show a brace itself, write \\{ .", line);
            std::string inner = raw.substr(i + 1, j - i - 1);
            if (inner.find_first_not_of(" \t\r\n") == std::string::npos)
                fail("There is nothing between '{' and '}' in this text. Put a value there, like {$name}.", line);
            if (!text.empty()) { acc = join(acc, lit(text)); text.clear(); }
            acc = join(acc, parseEmbedded(inner, line));
            i = j + 1;
            continue;
        }
        text += c;
        ++i;
    }
    if (!text.empty()) acc = join(acc, lit(text));
    return acc;
}

// ------------------------------------------------------------ v0.0.2 statements

// unless $x > 5 { ... } else { ... }      (an "if" that runs the block when the condition is false)
// until  $x > 5 { ... }                   (a "while" that repeats while the condition is false)
StmtP Parser::parseUnlessUntil(bool unless) {
    int line = peek().line;
    advance();  // unless / until
    auto s = std::make_shared<Stmt>(unless ? SK::If : SK::While, line);
    s->flag = true;                         // flag = inverted condition
    s->cond = parseExpression();
    s->body = parseBlock(unless ? "unless" : "until");
    if (unless && isWord("else")) {
        advance();
        if (isWord("if")) s->elseBody.push_back(parseStatement());
        else s->elseBody = parseBlock("else");
    }
    return s;
}

// choose $day {
//     when "sat", "sun" { show "weekend"; }
//     otherwise         { show "weekday"; }
// }
StmtP Parser::parseChoose() {
    int line = peek().line;
    advance();  // choose
    auto s = std::make_shared<Stmt>(SK::Choose, line);
    s->value = parseExpression();
    int openLine = peek().line;
    expect(T::LBrace, "Expected '{' after the value to choose from, like: choose $x { when 1 { ... } otherwise { ... } }");
    bool haveOtherwise = false;
    while (!is(T::RBrace)) {
        if (is(T::End))
            fail("The '{' on line " + std::to_string(openLine) + " is never closed. Did you forget a '}'?", openLine);
        if (isWord("when")) {
            advance();
            std::vector<ExprP> matches;
            matches.push_back(parseExpression());
            while (is(T::Comma)) { advance(); matches.push_back(parseExpression()); }
            std::vector<StmtP> body = parseBlock("when");
            s->cases.emplace_back(std::move(matches), std::move(body));
        } else if (isWord("otherwise")) {
            if (haveOtherwise) failHere("A 'choose' block can only have one 'otherwise'.");
            advance();
            s->elseBody = parseBlock("otherwise");
            haveOtherwise = true;
        } else {
            failHere("Inside 'choose' you can use  when <value> { ... }  and  otherwise { ... }  (found " + describe(peek()) + ")");
        }
    }
    advance();  // }
    return s;
}

// increase $count;          increase $score by 10;
// decrease $lives;          decrease $lives by 2;
StmtP Parser::parseStep(bool increase) {
    int line = peek().line;
    advance();  // increase / decrease
    auto s = std::make_shared<Stmt>(SK::Assign, line);
    s->op = increase ? "+=" : "-=";
    s->target = parseTarget();
    if (isWord("by")) {
        advance();
        s->value = parseExpression();
    } else {
        auto one = std::make_shared<Expr>(EK::Lit, line);
        one->lit = Value::Num(1);
        s->value = one;
    }
    expectSemi(increase ? "increase statement" : "decrease statement");
    return s;
}

// insert "x" into $list at 2;       (without "at N" it goes on the end, like add)
StmtP Parser::parseInsert() {
    int line = peek().line;
    advance();  // insert
    auto s = std::make_shared<Stmt>(SK::Insert, line);
    s->value = parseExpression();
    expectWord("into", "Expected 'into' like: insert \"x\" into $list at 2;");
    if (!is(T::Variable)) failHere("Expected a list variable after 'into'");
    s->target = parseTarget();
    if (isWord("at")) { advance(); s->args.push_back(parseExpression()); }
    expectSemi("insert statement");
    return s;
}

// use "helpers.wst";     (runs another file once: its functions and windows become available)
StmtP Parser::parseUse() {
    int line = peek().line;
    advance();  // use
    auto s = std::make_shared<Stmt>(SK::Use, line);
    s->value = parseExpression();
    expectSemi("use statement");
    return s;
}

// ------------------------------------------------------------ v0.0.6 (second batch)

// swap $a, $b;        swap $list[1], $list[2];       (both places must already hold a value)
StmtP Parser::parseSwap() {
    int line = peek().line;
    advance();  // swap
    auto s = std::make_shared<Stmt>(SK::Swap, line);
    s->target = parseTarget();
    expect(T::Comma, "Expected ',' between the two things to swap, like: swap $a, $b;");
    s->value = parseTarget();
    expectSemi("swap statement");
    return s;
}

// assert $health >= 0;      assert $health >= 0, "Health went below zero";
// assert($health >= 0);     assert($health >= 0, "Health went below zero");
// When the test is false the program stops with an error (which try / catch can catch) that quotes the test.
StmtP Parser::parseAssert() {
    int line = peek().line;
    advance();  // assert
    auto s = std::make_shared<Stmt>(SK::Assert, line);

    // "call style" means the whole statement is  assert( ... );  -- the ')' that closes the first '(' must be
    // the last thing before the ';'. Otherwise  assert ($a + 1) > 2;  is read as an ordinary test.
    bool callStyle = false;
    if (is(T::LParen)) {
        int d = 0;
        size_t k = 0;
        for (;; ++k) {
            const Token& t = peek(k);
            if (t.type == T::End) break;
            if (t.type == T::LParen) ++d;
            else if (t.type == T::RParen && --d == 0) break;
        }
        callStyle = peek(k).type == T::RParen && peek(k + 1).type == T::Semicolon;
    }
    if (callStyle) advance();   // (

    size_t from = peek().pos;
    s->cond = parseExpression();
    size_t to = toks[pos - 1].end;
    // remember the test as it was written (line breaks and runs of spaces become one space)
    std::string written;
    bool space = false;
    for (char c : src.substr(from, to > from ? to - from : 0)) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { space = true; continue; }
        if (space && !written.empty()) written += ' ';
        space = false;
        written += c;
    }
    s->name = written;

    if (is(T::Comma)) { advance(); s->value = parseExpression(); }
    if (callStyle) expect(T::RParen, "Expected ')' to close assert(");
    expectSemi("assert statement");
    return s;
}

// retry 3 times { ... }     (runs the block again when it fails; after the last attempt the error is raised as usual)
StmtP Parser::parseRetry() {
    int line = peek().line;
    advance();  // retry
    auto s = std::make_shared<Stmt>(SK::Retry, line);
    s->cond = parseExpression();
    expectWord("times", "Expected the word 'times' after the number of attempts, like: retry 3 times { ... }");
    s->body = parseBlock("retry");
    return s;
}

// ------------------------------------------------------------ v0.0.6 observable values

// $health     $player.health     $settings.window.width      (a variable, or a path of keys inside it)
ExprP Parser::parseWatchPath() {
    int line = peek().line;
    if (!is(T::Variable)) failHere("Expected a variable, like: when $health changes { ... }");
    auto v = std::make_shared<Expr>(EK::Var, line);
    v->name = advance().text;
    ExprP cur = v;
    while (is(T::Dot) && is(T::Ident, 1)) {
        advance();
        auto m = std::make_shared<Expr>(EK::Member, line);
        m->a = cur;
        m->name = advance().text;
        cur = m;
    }
    if (is(T::LBracket))
        failHere("A variable can be watched with its keys, like $player.health, but not by list position like [1]. Watch the whole list instead.");
    return cur;
}

// when $health changes {
//     show "health went from", $old, "to", $new;
// }
// The block runs after any statement that changes the value. Like the handlers of a window, it runs at the top
// level of the program (so $x = 1; changes the global $x), and $old and $new hold the value before and after.
StmtP Parser::parseWhen() {
    int line = peek().line;
    advance();  // when
    auto s = std::make_shared<Stmt>(SK::When, line);
    s->target = parseWatchPath();
    expectWord("changes", "Expected the word 'changes' after the variable, like: when $health changes { ... }");
    s->body = parseBlock("when");
    return s;
}

// stop watching $health;
StmtP Parser::parseStopWatching() {
    int line = peek().line;
    advance();  // stop
    advance();  // watching
    auto s = std::make_shared<Stmt>(SK::StopWatching, line);
    s->target = parseWatchPath();
    expectSemi("stop watching statement");
    return s;
}

// ------------------------------------------------------------ v0.0.6 transactions

// transaction { ... }
// Everything the block changes (variables, files, folders) is kept if it finishes, and put back if it fails.
StmtP Parser::parseTransaction() {
    int line = peek().line;
    advance();  // transaction
    auto s = std::make_shared<Stmt>(SK::Transaction, line);
    s->body = parseBlock("transaction");
    return s;
}

// abort transaction;      (puts back everything the innermost transaction changed, and carries on after it)
StmtP Parser::parseAbort() {
    int line = peek().line;
    advance();  // abort
    expectWord("transaction", "Expected the word 'transaction' after 'abort', like: abort transaction;");
    auto s = std::make_shared<Stmt>(SK::AbortTx, line);
    expectSemi("abort statement");
    return s;
}

// undo last transaction;
StmtP Parser::parseUndo() {
    int line = peek().line;
    advance();  // undo
    expectWord("last", "Expected 'last transaction' after 'undo', like: undo last transaction;");
    expectWord("transaction", "Expected the word 'transaction' after 'undo last', like: undo last transaction;");
    auto s = std::make_shared<Stmt>(SK::Undo, line);
    expectSemi("undo statement");
    return s;
}

// ------------------------------------------------------------ GUI

static std::string collapseSpaces(const std::string& s) {
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { space = true; continue; }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

std::vector<std::pair<std::string, ExprP>> Parser::parsePropBlock() {
    std::vector<std::pair<std::string, ExprP>> props;
    advance();  // word (size / title)
    expect(T::LBrace, "Expected '{'");
    while (!is(T::RBrace)) {
        if (is(T::End)) failHere("This property block is missing its closing '}'");
        if (!is(T::Ident)) failHere("Expected a property name like 'width' (found " + describe(peek()) + ")");
        std::string key = advance().text;
        expect(T::Colon, "Expected ':' after the property name '" + key + "'");
        ExprP e = parseExpression();
        expectSemi("property");
        props.emplace_back(key, e);
    }
    advance();  // }
    return props;
}

StmtP Parser::parseWindow() {
    int line = peek().line;
    advance();  // <
    if (!isWord("window"))
        fail("A line that starts with '<' must be a window, like <window main> ... </window>.", line);
    advance();
    auto w = std::make_shared<WindowDef>();
    w->line = line;
    if (is(T::Ident) && is(T::Assign, 1)) {
        if (peek().text != "name") failHere("Only name=\"...\" is allowed in the <window> tag");
        advance(); advance();
        if (!is(T::String) && !is(T::Ident)) failHere("Expected the window name");
        w->name = advance().text;
    } else if (is(T::Ident) || is(T::String)) {
        w->name = advance().text;
    } else {
        failHere("Give the window a name, like <window main>");
    }
    expect(T::Greater, "Expected '>' to finish the <window> tag");

    while (!(is(T::Less) && is(T::Slash, 1))) {
        if (is(T::End)) fail("This <window> is missing its closing </window> tag.", line);
        if (isWord("size") && is(T::LBrace, 1))       w->sizeProps = parsePropBlock();
        else if (isWord("title") && is(T::LBrace, 1)) w->titleProps = parsePropBlock();
        else if (isWord("body") && is(T::LBrace, 1))  parseBody(*w);
        else failHere("Inside a window you can use  size { }  title { }  and  body { }  (found " + describe(peek()) + ")");
    }
    advance(); advance();  // </
    expectWord("window", "Expected </window>");
    expect(T::Greater, "Expected '>' to finish </window>");

    auto s = std::make_shared<Stmt>(SK::Window, line);
    s->window = w;
    return s;
}

void Parser::parseBody(WindowDef& w) {
    advance();  // body
    expect(T::LBrace, "Expected '{' after body");
    while (!is(T::RBrace)) {
        if (is(T::End)) failHere("The body { ... } block is missing its closing '}'");
        parseElement(w);
    }
    advance();  // }
}

void Parser::parseElement(WindowDef& w) {
    int line = peek().line;
    expect(T::Less, "Expected a tag such as <button>, <input> or <text>");
    if (!is(T::Ident)) failHere("Expected a tag name after '<'");
    std::string tag = advance().text;
    if (tag == "label") tag = "text";
    if (tag != "button" && tag != "input" && tag != "text")
        fail("Unknown tag <" + tag + ">. Supported tags: <button>, <input>, <text>.", line);

    ElementDef el;
    el.tag = tag;
    el.line = line;

    // attributes: name="yes"   placeholder="..."
    while (!is(T::Greater) && !is(T::Slash) && !is(T::End)) {
        if (!is(T::Ident)) failHere("Expected an attribute like name=\"x\" inside <" + tag + ">");
        std::string key = advance().text;
        expect(T::Assign, "Expected '=' after the attribute '" + key + "'");
        if (key == "name") {
            if (!is(T::String) && !is(T::Ident)) failHere("Expected a name like name=\"yes\"");
            el.name = advance().text;
        } else {
            el.props.emplace_back(key, parsePostfix());
        }
    }
    if (is(T::Slash)) {                      // <input name="x" />
        advance();
        expect(T::Greater, "Expected '>' after '/'");
        w.elements.push_back(std::move(el));
        return;
    }
    expect(T::Greater, "Expected '>' to finish the <" + tag + "> tag");

    // contents: properties (key: value;) or free text
    while (!(is(T::Less) && is(T::Slash, 1))) {
        if (is(T::End)) fail("This <" + tag + "> is missing its closing </" + tag + "> tag.", line);
        if (is(T::Ident) && is(T::Colon, 1)) {
            std::string key = advance().text;
            advance();  // :
            if (key.rfind("on_", 0) == 0) {
                StmtP h;
                if (is(T::LBrace)) {
                    h = std::make_shared<Stmt>(SK::Block, peek().line);
                    h->body = parseBlock(key);
                } else {
                    h = parseStatement();
                }
                el.handlers.emplace_back(key, h);
            } else {
                ExprP e = parseExpression();
                expectSemi("property");
                el.props.emplace_back(key, e);
            }
        } else if (is(T::Less)) {
            failHere("Tags cannot be placed inside <" + tag + "> (found a nested tag)");
        } else if (is(T::String) || is(T::Variable)) {
            el.props.emplace_back("text", parseAdditive());
        } else {
            size_t startPos = peek().pos;
            while (!(is(T::Less) && is(T::Slash, 1)) && !is(T::End)) advance();
            std::string raw = collapseSpaces(src.substr(startPos, peek().pos - startPos));
            auto lit = std::make_shared<Expr>(EK::Lit, line);
            lit->lit = Value::Str(raw);
            el.props.emplace_back("text", lit);
        }
    }
    advance(); advance();  // </
    std::string closing = is(T::Ident) ? peek().text : "";
    if (closing == "label") closing = "text";
    if (closing != tag) failHere("Expected </" + tag + "> to close this tag");
    advance();
    expect(T::Greater, "Expected '>' to finish the closing tag");
    w.elements.push_back(std::move(el));
}

// ------------------------------------------------------------ expressions

ExprP Parser::parseTarget() {
    int line = peek().line;
    if (!is(T::Variable)) failHere("Expected a variable (starting with $)");
    auto v = std::make_shared<Expr>(EK::Var, line);
    v->name = advance().text;
    ExprP cur = v;
    while (true) {
        if (is(T::LBracket)) {
            advance();
            auto ix = std::make_shared<Expr>(EK::Index, line);
            ix->a = cur;
            ix->b = parseExpression();
            expect(T::RBracket, "Expected ']' to close the index");
            cur = ix;
        } else if (is(T::Dot) && is(T::Ident, 1)) {
            advance();
            auto m = std::make_shared<Expr>(EK::Member, line);
            m->a = cur;
            m->name = advance().text;
            cur = m;
        } else {
            break;
        }
    }
    return cur;
}

ExprP Parser::parseExpression() { return parseOr(); }

ExprP Parser::parseOr() {
    ExprP left = parseAnd();
    while (isWord("or")) {
        int line = advance().line;
        auto e = std::make_shared<Expr>(EK::Binary, line);
        e->op = "or"; e->a = left; e->b = parseAnd();
        left = e;
    }
    return left;
}

ExprP Parser::parseAnd() {
    ExprP left = parseNot();
    while (isWord("and")) {
        int line = advance().line;
        auto e = std::make_shared<Expr>(EK::Binary, line);
        e->op = "and"; e->a = left; e->b = parseNot();
        left = e;
    }
    return left;
}

ExprP Parser::parseNot() {
    if (isWord("not")) {
        int line = advance().line;
        auto e = std::make_shared<Expr>(EK::Unary, line);
        e->op = "not"; e->a = parseNot();
        return e;
    }
    return parseComparison();
}

ExprP Parser::parseComparison() {
    ExprP left = parseAdditive();
    while (is(T::EqEq) || is(T::NotEq) || is(T::Less) || is(T::LessEq) || is(T::Greater) || is(T::GreaterEq)) {
        const Token& op = advance();
        auto e = std::make_shared<Expr>(EK::Binary, op.line);
        e->op = op.text; e->a = left; e->b = parseAdditive();
        left = e;
    }
    return left;
}

ExprP Parser::parseAdditive() {
    ExprP left = parseMultiplicative();
    while (is(T::Plus) || is(T::Minus)) {
        const Token& op = advance();
        auto e = std::make_shared<Expr>(EK::Binary, op.line);
        e->op = op.text; e->a = left; e->b = parseMultiplicative();
        left = e;
    }
    return left;
}

ExprP Parser::parseMultiplicative() {
    ExprP left = parseUnary();
    while (is(T::Star) || is(T::Slash) || is(T::Percent)) {
        const Token& op = advance();
        auto e = std::make_shared<Expr>(EK::Binary, op.line);
        e->op = op.text; e->a = left; e->b = parseUnary();
        left = e;
    }
    return left;
}

ExprP Parser::parseUnary() {
    if (is(T::Minus)) {
        int line = advance().line;
        auto e = std::make_shared<Expr>(EK::Unary, line);
        e->op = "-"; e->a = parseUnary();
        return e;
    }
    return parsePower();
}

ExprP Parser::parsePower() {
    ExprP base = parsePostfix();
    if (is(T::Caret)) {
        int line = advance().line;
        auto e = std::make_shared<Expr>(EK::Binary, line);
        e->op = "^"; e->a = base; e->b = parseUnary();   // right-associative
        return e;
    }
    return base;
}

ExprP Parser::parsePostfix() {
    ExprP cur = parsePrimary();
    while (true) {
        if (is(T::LBracket)) {
            int line = advance().line;
            auto ix = std::make_shared<Expr>(EK::Index, line);
            ix->a = cur;
            ix->b = parseExpression();
            expect(T::RBracket, "Expected ']' to close the index");
            cur = ix;
        } else if (is(T::Dot)) {
            int line = advance().line;
            if (!is(T::Ident)) failHere("Expected a property name after '.'");
            auto m = std::make_shared<Expr>(EK::Member, line);
            m->a = cur;
            m->name = advance().text;
            cur = m;
        } else {
            break;
        }
    }
    return cur;
}

ExprP Parser::parsePrimary() {
    const Token& t = peek();
    int line = t.line;

    switch (t.type) {
        case T::Number: {
            auto e = std::make_shared<Expr>(EK::Lit, line);
            e->lit = Value::Num(t.num);
            advance();
            return e;
        }
        case T::String: {
            auto e = std::make_shared<Expr>(EK::Lit, line);
            e->lit = Value::Str(t.text);
            advance();
            return e;
        }
        case T::Variable: {
            auto e = std::make_shared<Expr>(EK::Var, line);
            e->name = t.text;
            advance();
            return e;
        }
        case T::LParen: {
            advance();
            ExprP e = parseExpression();
            expect(T::RParen, "Expected ')' to close the bracket that was opened earlier");
            return e;
        }
        case T::LBracket: {
            advance();
            auto e = std::make_shared<Expr>(EK::ListLit, line);
            while (!is(T::RBracket)) {
                if (is(T::End)) fail("This list is missing its closing ']'", line);
                e->items.push_back(parseExpression());
                if (is(T::Comma)) advance();
                else if (!is(T::RBracket)) failHere("Expected ',' or ']' in the list (found " + describe(peek()) + ")");
            }
            advance();
            return e;
        }
        case T::LBrace: {
            advance();
            auto e = std::make_shared<Expr>(EK::DictLit, line);
            while (!is(T::RBrace)) {
                if (is(T::End)) fail("This dictionary is missing its closing '}'", line);
                if (!is(T::Ident) && !is(T::String))
                    failHere("Expected a key name like  name: \"Alex\";  (found " + describe(peek()) + ")");
                std::string key = advance().text;
                expect(T::Colon, "Expected ':' after the key '" + key + "'");
                e->keys.push_back(key);
                e->items.push_back(parseExpression());
                if (is(T::Semicolon) || is(T::Comma)) advance();
                else if (!is(T::RBrace)) failHere("Expected ';' after the value of '" + key + "' (found " + describe(peek()) + ")");
            }
            advance();
            return e;
        }
        case T::Ident: {
            const std::string& w = t.text;
            if (w == "true" || w == "false") {
                auto e = std::make_shared<Expr>(EK::Lit, line);
                e->lit = Value::Bool(w == "true");
                advance();
                return e;
            }
            if (w == "nothing") {
                auto e = std::make_shared<Expr>(EK::Lit, line);
                advance();
                return e;
            }
            if (w == "read" && isWord("file", 1)) {
                advance(); advance();
                auto e = std::make_shared<Expr>(EK::ReadFile, line);
                e->a = parseAdditive();
                return e;
            }
            if (w == "for" && isWord("each", 1)) return parseComprehension();   // v0.0.4
            if (w == "fill" && is(T::String, 1)) {
                // v0.0.3: fill "Hello, {$name}!"  -- plain "..." text is never touched; only text
                // marked with the word 'fill' has its { } parts replaced by their values.
                advance();
                const Token& str = advance();
                return buildTemplate(str.text, str.line);
            }
            if (w == "if") {
                // v0.0.2 conditional expression:  if $age >= 18 then "adult" else "minor"
                advance();
                auto e = std::make_shared<Expr>(EK::Pick, line);
                e->items.push_back(parseExpression());
                expectWord("then", "Expected 'then' in the conditional value, like: if $x > 0 then \"yes\" else \"no\"");
                e->items.push_back(parseExpression());
                expectWord("else", "Expected 'else' in the conditional value, like: if $x > 0 then \"yes\" else \"no\"");
                e->items.push_back(parseExpression());
                return e;
            }
            if (w == "yield" && !is(T::LParen, 1)) {
                // v0.0.4: inside an expression, "yield" needs no parentheses:   $got = yield $value;
                // (yield with nothing after it, like  $got = yield;  is fine too)
                advance();
                auto e = std::make_shared<Expr>(EK::Call, line);
                e->name = "yield";
                if (!is(T::Semicolon) && !is(T::RParen) && !is(T::Comma) && !is(T::RBrace) && !is(T::RBracket) && !is(T::End))
                    e->items.push_back(parseExpression());
                return e;
            }
            if (is(T::LParen, 1)) {
                auto e = std::make_shared<Expr>(EK::Call, line);
                e->name = w;
                advance(); advance();
                while (!is(T::RParen)) {
                    if (is(T::End)) fail("This function call is missing its closing ')'", line);
                    e->items.push_back(parseExpression());
                    if (is(T::Comma)) advance();
                    else if (!is(T::RParen)) failHere("Expected ',' or ')' in the function call (found " + describe(peek()) + ")");
                }
                advance();
                return e;
            }
            failHere("I do not know the word '" + w + "' here. Variables must start with $ (like $" + w +
                     "), and text must be in \"double quotes\".");
        }
        case T::Unknown:
            failHere("I do not understand the character '" + t.text + "'.");
        case T::End:
            failHere("The program ended while I was still expecting a value.");
        default:
            failHere("Expected a value (a number, text, variable, list...) but found " + describe(t) + ".");
    }
}

} // namespace wst
