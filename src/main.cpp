// waste (wst) - command line program and interactive prompt.
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

#include "interpreter.hpp"
#include "lexer.hpp"
#include "parser.hpp"

#define WST_VERSION "0.0.7"

using namespace wst;

static std::string sourceLine(const std::string& src, int line) {
    int cur = 1;
    size_t start = 0;
    for (size_t i = 0; i < src.size() && cur < line; ++i)
        if (src[i] == '\n') { ++cur; start = i + 1; }
    if (cur != line) return "";
    size_t end = src.find('\n', start);
    std::string s = src.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

static void printError(const WasteError& e, const std::string& src) {
    std::cout << std::flush;
    if (e.line > 0) {
        std::cerr << "Error on line " << e.line << ": " << e.what() << "\n";
        std::string text = sourceLine(src, e.line);
        if (!text.empty()) std::cerr << "    " << e.line << " | " << text << "\n";
    } else {
        std::cerr << "Error: " << e.what() << "\n";
    }
}

static std::vector<StmtP> parseSource(const std::string& src) {
    Parser parser(tokenize(src), src);
    return parser.parseProgram();
}

// Runs a complete program. Returns the process exit code.
// "name" and "args" are what arguments() and program_name() give back inside the program.
static int runSource(const std::string& src, bool checkOnly, const std::string& name, const std::vector<std::string>& args) {
    std::vector<StmtP> program;
    try {
        program = parseSource(src);
    } catch (const WasteError& e) {
        printError(e, src);
        return 1;
    }
    if (checkOnly) {
        std::cout << "OK: no syntax errors found.\n";
        return 0;
    }

    Interpreter interp;
    interp.programName = name;
    interp.programArgs = args;
    int code = 0;
    try {
        interp.run(program);
        interp.runGui(true);
        code = interp.exitStatus;   // 0 unless the program called set_exit_status()
    } catch (const WasteError& e) {
        printError(e, src);
        code = 1;
    } catch (const ExitSignal& x) {
        code = x.code;
    }
    std::cout << std::flush;
    return code;
}

// ---------------------------------------------------------------- interactive prompt

static const char* REPL_HELP =
    "Type waste code and press Enter. A bare expression shows its value.\n"
    "  $x = 5;            make a variable\n"
    "  show $x * 2;       print something\n"
    "  2 + 3              quick calculation\n"
    "Blocks such as  if ... {  can span several lines; the prompt changes to ...>\n"
    "Type 'quit' to leave.\n";

static bool looksComplete(const std::string& text) {
    try {
        int depth = 0;
        for (const Token& t : tokenize(text)) {
            if (t.type == T::LBrace || t.type == T::LBracket || t.type == T::LParen) ++depth;
            if (t.type == T::RBrace || t.type == T::RBracket || t.type == T::RParen) --depth;
        }
        return depth <= 0;
    } catch (const WasteError&) {
        return true;   // let the real error show up
    }
}

static std::string trimmed(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static int runRepl() {
    Interpreter interp;
    std::cout << "waste " WST_VERSION " - the waste programming language (.wst)\n"
                 "Type 'help' for help, 'quit' to leave.\n";
    std::string buffer;
    while (true) {
        std::cout << (buffer.empty() ? "wst> " : "...> ") << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) break;

        if (buffer.empty()) {
            std::string t = trimmed(line);
            if (t == "quit" || t == "exit") break;
            if (t == "help") { std::cout << REPL_HELP; continue; }
            if (t.empty()) continue;
        }
        buffer += line + "\n";
        if (!looksComplete(buffer)) continue;

        std::string code = trimmed(buffer);
        buffer.clear();
        char last = code.back();
        if (last != ';' && last != '}' && last != '>') code += ";";

        std::vector<StmtP> program;
        try {
            program = parseSource(code);
        } catch (const WasteError& first) {
            // maybe it was just an expression: try it as "show <expression>;"
            try {
                std::string asShow = "show " + code;
                program = parseSource(asShow);
            } catch (const WasteError&) {
                printError(first, code);
                continue;
            }
        }
        try {
            interp.run(program);
            if (interp.hasOpenWindows()) interp.runGui(false);
        } catch (const WasteError& e) {
            printError(e, code);
        } catch (const ExitSignal& x) {
            std::cout << std::flush;
            return x.code;
        }
    }
    std::cout << "\nGoodbye!\n";
    return 0;
}

// ---------------------------------------------------------------- main

static void usage() {
    std::cout <<
        "waste " WST_VERSION " - the waste programming language\n"
        "\n"
        "Usage:\n"
        "  wst                    start the interactive prompt\n"
        "  wst program.wst [words]  run a program (it can read the words with arguments())\n"
        "  wst --check file.wst   check a program for syntax errors without running it\n"
        "  wst -e \"show 1 + 2;\"   run a snippet of code\n"
        "  wst --version          show the version\n"
        "  wst --help             show this help\n";
}

int main(int argc, char* argv[]) {
    std::ios::sync_with_stdio(false);
    std::cin.tie(&std::cout);

    if (argc < 2) return runRepl();

    std::string arg = argv[1];
    if (arg == "--help" || arg == "-h") { usage(); return 0; }
    if (arg == "--version" || arg == "-v") { std::cout << "waste " WST_VERSION "\n"; return 0; }

    if (arg == "-e") {
        if (argc < 3) { std::cerr << "Usage: wst -e \"code\"\n"; return 1; }
        return runSource(argv[2], false, "", std::vector<std::string>(argv + 3, argv + argc));
    }

    bool checkOnly = false;
    std::string path = arg;
    int firstWord = 2;   // the words after the program file are its arguments
    if (arg == "--check") {
        if (argc < 3) { std::cerr << "Usage: wst --check file.wst\n"; return 1; }
        checkOnly = true;
        path = argv[2];
        firstWord = 3;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << "Error: could not open the file \"" << path << "\".\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string src = buffer.str();
    if (src.size() >= 3 && src.compare(0, 3, "\xEF\xBB\xBF") == 0) src.erase(0, 3);  // skip a UTF-8 BOM

    return runSource(src, checkOnly, path, std::vector<std::string>(argv + firstWord, argv + argc));
}
