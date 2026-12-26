// waste (wst) - terminal and game-screen library (v0.0.5).  Linux / Unix / macOS.
//
// What is in here, in plain words:
//   * instant_keys(true)   keys arrive the moment they are pressed (no Enter needed, nothing is echoed)
//   * get_key(seconds)     wait up to that long for a key and give back its name ("left", "a", "space" ...);
//                          gives back "" if no key was pressed in time. This is also the game-loop timer.
//   * styles as plain words, like CSS:   "bold red on black",  "bright_yellow",  "orange on blue"
//   * a screen you draw on:  clear_screen(), put(x, y, "@", "green"), fill_box(), box(), then draw_screen()
//     draws everything in ONE write and only repaints the cells that changed, so there is no flicker.
//   * fullscreen(true)     own screen + hidden cursor + instant keys; everything is put back when the
//                          program ends, even after an error, quit() or Ctrl+C.
// The ANSI escape codes the terminal really needs are hidden inside this file on purpose.
#include "interpreter.hpp"

#ifndef _WIN32

#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <unordered_map>

namespace wst {

namespace {

[[noreturn]] void err(const std::string& msg, int line) { throw WasteError(msg, line); }

double needNum(const Value& v, const char* fn, int line) {
    if (v.type != VT::Number) err(std::string("'") + fn + "' needs a number, but got a " + v.typeName() + ".", line);
    return v.num;
}

long long needInt(const Value& v, const char* fn, int line) {
    double d = needNum(v, fn, line);
    if (std::floor(d) != d) err(std::string("'") + fn + "' needs a whole number, but got " + numberToString(d) + ".", line);
    return static_cast<long long>(d);
}

bool needBool(const Value& v, const char* fn, int line) {
    if (v.type != VT::Bool) err(std::string("'") + fn + "' needs true or false, but got a " + v.typeName() + ".", line);
    return v.b;
}

// An optional style argument: missing or "nothing" means "no style".
std::string optionalText(const std::vector<Value>& a, size_t i, const char* fn, int line) {
    if (a.size() <= i || a[i].type == VT::Null) return "";
    if (a[i].type != VT::String) err(std::string("'") + fn + "' needs text for the style, like \"bold red on black\", but got a " + a[i].typeName() + ".", line);
    return a[i].str();
}

// ---------------------------------------------------------------- putting the terminal back

// Everything we change about the terminal is remembered here so it can be undone at the end.
struct TermState {
    bool rawOn = false, altOn = false, cursorHidden = false, drew = false, armed = false;
    termios saved;
} ts;

void rawWrite(const char* s, size_t n) {   // plain write(), safe to use from a signal handler
    while (n > 0) {
        ssize_t k = ::write(1, s, n);
        if (k <= 0) break;
        s += k;
        n -= static_cast<size_t>(k);
    }
}
void rawWrite(const char* s) { rawWrite(s, std::char_traits<char>::length(s)); }

void restoreTerminal() {
    if (ts.cursorHidden) rawWrite("\033[?25h");
    if (ts.altOn) rawWrite("\033[0m\033[?1049l");
    else if (ts.drew) rawWrite("\033[0m\033[999;1H\r\n");   // leave the shell prompt below the picture
    if (ts.rawOn) tcsetattr(0, TCSANOW, &ts.saved);
    ts.rawOn = ts.altOn = ts.cursorHidden = ts.drew = false;
}

void onSignal(int sig) {   // Ctrl+C and friends: tidy up first, then die as usual
    restoreTerminal();
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void atExitRestore() {
    std::cout.flush();
    restoreTerminal();
}

void armCleanup() {
    if (ts.armed) return;
    ts.armed = true;
    std::atexit(atExitRestore);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGHUP, onSignal);
}

void setInstantKeys(bool on) {
    if (!isatty(0)) return;   // keys coming from a file or pipe need no switching
    if (on && !ts.rawOn) {
        tcgetattr(0, &ts.saved);
        termios t = ts.saved;
        t.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO);   // Ctrl+C still works (ISIG stays on)
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &t);
        ts.rawOn = true;
        armCleanup();
    } else if (!on && ts.rawOn) {
        tcsetattr(0, TCSANOW, &ts.saved);
        ts.rawOn = false;
    }
}

void emit(const std::string& s) {
    std::cout.write(s.data(), static_cast<std::streamsize>(s.size()));
    std::cout.flush();
}

void getSize(int& w, int& h) {
    w = 80; h = 24;
    winsize ws;
    for (int fd : {1, 0, 2}) {
        if (ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) { w = ws.ws_col; h = ws.ws_row; return; }
    }
    if (const char* c = std::getenv("COLUMNS")) if (std::atoi(c) > 0) w = std::atoi(c);
    if (const char* r = std::getenv("LINES")) if (std::atoi(r) > 0) h = std::atoi(r);
}

// ---------------------------------------------------------------- keys

// Waits for one byte. Gives 0..255, or -1 if nothing arrived in time, or -2 if the input has ended.
int readByte(double seconds) {
    pollfd p{0, POLLIN, 0};
    int ms = seconds < 0 ? -1 : static_cast<int>(std::ceil(seconds * 1000.0));
    while (true) {
        int r = poll(&p, 1, ms);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        if (r == 0) return -1;
        unsigned char c;
        ssize_t n = read(0, &c, 1);
        if (n == 0) return -2;
        if (n < 0) { if (errno == EINTR || errno == EAGAIN) continue; return -2; }
        return c;
    }
}

std::string decodeKey(int b) {
    if (b == 27) {                                   // escape, or the start of an arrow-key sequence
        int n = readByte(0.03);
        if (n < 0) return "escape";
        if (n == '[' || n == 'O') {
            std::string seq;
            while (true) {
                int c = readByte(0.03);
                if (c < 0) return "escape";
                seq += static_cast<char>(c);
                if (c >= 0x40 && c <= 0x7E) break;   // the final character of the sequence
                if (seq.size() > 8) break;
            }
            static const std::unordered_map<std::string, std::string> keys = {
                {"A", "up"}, {"B", "down"}, {"C", "right"}, {"D", "left"}, {"H", "home"}, {"F", "end"},
                {"1~", "home"}, {"4~", "end"}, {"3~", "delete"}, {"2~", "insert"}, {"5~", "page_up"}, {"6~", "page_down"},
                {"P", "f1"}, {"Q", "f2"}, {"R", "f3"}, {"S", "f4"},
                {"11~", "f1"}, {"12~", "f2"}, {"13~", "f3"}, {"14~", "f4"}, {"15~", "f5"}, {"17~", "f6"},
                {"18~", "f7"}, {"19~", "f8"}, {"20~", "f9"}, {"21~", "f10"}, {"23~", "f11"}, {"24~", "f12"}};
            auto it = keys.find(seq);
            return it == keys.end() ? "unknown" : it->second;
        }
        return "alt+" + std::string(1, static_cast<char>(n));
    }
    if (b == 13 || b == 10) return "enter";
    if (b == 32) return "space";
    if (b == 9) return "tab";
    if (b == 127 || b == 8) return "backspace";
    if (b < 32) return std::string("ctrl+") + static_cast<char>('a' + b - 1);
    std::string s(1, static_cast<char>(b));
    if (b >= 0xC0) {                                 // a multi-byte (UTF-8) character
        int more = b >= 0xF0 ? 3 : (b >= 0xE0 ? 2 : 1);
        for (int i = 0; i < more; ++i) {
            int c = readByte(0.03);
            if (c < 0x80 || c >= 0xC0) break;
            s += static_cast<char>(c);
        }
    }
    return s;
}

// ---------------------------------------------------------------- styles written as plain words

// Finds what a color word means. Basic colors set n (0..15); orange / 0-255 / #rrggbb fill in "extra".
bool colorWord(const std::string& w, int& n, std::string& extra) {
    static const char* names[8] = {"black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
    n = -1;
    for (int i = 0; i < 8; ++i) {
        if (w == names[i]) { n = i; return true; }
        if (w == std::string("bright_") + names[i]) { n = 8 + i; return true; }
    }
    if (w == "gray" || w == "grey") { n = 8; return true; }
    static const std::unordered_map<std::string, int> extras = {{"orange", 208}, {"pink", 213}, {"brown", 94}, {"purple", 93}};
    auto it = extras.find(w);
    if (it != extras.end()) { extra = std::to_string(it->second); return true; }
    if (!w.empty() && w.size() <= 3 && w.find_first_not_of("0123456789") == std::string::npos && std::atoi(w.c_str()) <= 255) {
        extra = w;
        return true;
    }
    if (w.size() == 7 && w[0] == '#' && w.find_first_not_of("0123456789abcdef", 1) == std::string::npos) {
        extra = "#" + std::to_string(std::strtol(w.substr(1, 2).c_str(), nullptr, 16)) + ";" +
                std::to_string(std::strtol(w.substr(3, 2).c_str(), nullptr, 16)) + ";" +
                std::to_string(std::strtol(w.substr(5, 2).c_str(), nullptr, 16));
        return true;
    }
    return false;
}

// "bold red on blue"  ->  "1;31;44"   (the numbers a terminal understands)
std::string styleCodes(const std::string& spec, int line) {
    static std::unordered_map<std::string, std::string> cache;
    auto hit = cache.find(spec);
    if (hit != cache.end()) return hit->second;

    static const std::unordered_map<std::string, int> attrs = {{"bold", 1}, {"dim", 2}, {"italic", 3}, {"underline", 4},
                                                                {"blink", 5}, {"reverse", 7}, {"strike", 9}};
    std::vector<std::string> words;
    std::string cur;
    for (char ch : spec + " ") {
        if (std::isspace(static_cast<unsigned char>(ch))) { if (!cur.empty()) { words.push_back(cur); cur.clear(); } }
        else cur += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    std::string out;
    auto add = [&](const std::string& code) { if (!out.empty()) out += ";"; out += code; };
    auto colorCode = [&](const std::string& w, bool bg) -> std::string {
        if (w == "default") return bg ? "49" : "39";
        int n; std::string extra;
        if (!colorWord(w, n, extra))
            err("I do not know the style word '" + w + "'. Use colors (red, bright_blue, orange, #ff8800, 0-255), 'on' before a "
                "background color, and bold / dim / italic / underline / blink / reverse / strike.", line);
        if (n >= 0) return std::to_string(n < 8 ? (bg ? 40 : 30) + n : (bg ? 100 : 90) + (n - 8));
        if (extra[0] == '#') return std::string(bg ? "48;2;" : "38;2;") + extra.substr(1);
        return std::string(bg ? "48;5;" : "38;5;") + extra;
    };
    for (size_t i = 0; i < words.size(); ++i) {
        const std::string& w = words[i];
        if (w == "plain" || w == "normal" || w == "none") continue;
        if (w == "on") {
            if (i + 1 >= words.size()) err("'on' must be followed by a background color, like \"white on blue\".", line);
            add(colorCode(words[++i], true));
        } else if (attrs.count(w)) add(std::to_string(attrs.at(w)));
        else add(colorCode(w, false));
    }
    cache[spec] = out;
    return out;
}

// ---------------------------------------------------------------- the screen you draw on

struct Cell {
    std::string ch = " ";    // one character (may be several bytes of UTF-8)
    std::string sgr;         // style numbers, "" = plain
    bool operator==(const Cell& o) const { return ch == o.ch && sgr == o.sgr; }
};

struct Screen {
    int w = 0, h = 0;
    std::vector<Cell> cells, shown;   // what we want / what the terminal currently shows
    bool full = true;                 // repaint everything on the next draw
} scr;

void ensureScreen() {
    int w, h;
    getSize(w, h);
    if (w != scr.w || h != scr.h) {
        scr.w = w; scr.h = h;
        scr.cells.assign(static_cast<size_t>(w) * static_cast<size_t>(h), Cell());
        scr.shown = scr.cells;
        scr.full = true;
    }
}

Cell* cellAt(long long x, long long y) {   // 1-based; null if off the screen (drawing off-screen is allowed and ignored)
    if (x < 1 || y < 1 || x > scr.w || y > scr.h) return nullptr;
    return &scr.cells[static_cast<size_t>((y - 1) * scr.w + (x - 1))];
}

size_t glyphLength(unsigned char c) { return c < 0x80 ? 1 : (c >= 0xF0 ? 4 : (c >= 0xE0 ? 3 : (c >= 0xC0 ? 2 : 1))); }

void putText(long long x0, long long y, const std::string& text, const std::string& sgr) {
    long long x = x0;
    for (size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        size_t len = std::min(glyphLength(c), text.size() - i);
        if (c == '\n') { ++y; x = x0; ++i; continue; }
        if (c == '\r') { ++i; continue; }
        if (Cell* cell = cellAt(x, y)) {
            cell->ch = c < 32 ? " " : text.substr(i, len);
            cell->sgr = sgr;
        }
        ++x;
        i += len;
    }
}

void drawScreen() {
    ensureScreen();
    std::string out;
    std::string current = "?";   // the style the terminal is in right now ("?" = unknown)
    long long lastX = -10, lastY = -10;
    for (int y = 1; y <= scr.h; ++y) {
        for (int x = 1; x <= scr.w; ++x) {
            size_t idx = static_cast<size_t>((y - 1) * scr.w + (x - 1));
            if (!scr.full && scr.cells[idx] == scr.shown[idx]) continue;
            const Cell& c = scr.cells[idx];
            if (y != lastY || x != lastX + 1) out += "\033[" + std::to_string(y) + ";" + std::to_string(x) + "H";
            if (c.sgr != current) { out += c.sgr.empty() ? "\033[0m" : "\033[0;" + c.sgr + "m"; current = c.sgr; }
            out += c.ch;
            lastX = x; lastY = y;
            scr.shown[idx] = c;
        }
    }
    scr.full = false;
    ts.drew = true;
    armCleanup();
    if (!out.empty()) emit(out + "\033[0m");
}

std::string firstGlyph(const std::string& s) { return s.empty() ? " " : s.substr(0, std::min(glyphLength(static_cast<unsigned char>(s[0])), s.size())); }

} // namespace

void Interpreter::registerTerminalBuiltins() {
    auto def = [this](const char* name, int mn, int mx, BuiltinFn fn) { builtins[name] = Builtin{mn, mx, std::move(fn)}; };
    using Args = std::vector<Value>;

    // ------------------------------------------------ keys and timing
    // instant_keys(true): keys arrive at once, without Enter and without being printed. instant_keys(false) undoes it.
    def("instant_keys", 1, 1, [](Interpreter&, Args& a, int ln) {
        setInstantKeys(needBool(a[0], "instant_keys", ln));
        return Value();
    });
    // get_key()        waits until a key is pressed
    // get_key(0.1)     waits at most 0.1 seconds; gives "" if nothing was pressed (use it as the game's clock tick)
    // Names: "a" "A" "7" "space" "enter" "tab" "escape" "backspace" "up" "down" "left" "right" "home" "end"
    //        "page_up" "page_down" "delete" "f1".."f12" "ctrl+a" "alt+x"
    def("get_key", 0, 1, [](Interpreter&, Args& a, int ln) {
        double secs = a.empty() ? -1 : needNum(a[0], "get_key", ln);
        std::cout << std::flush;
        int b = readByte(secs);
        if (b == -1) return Value::Str("");
        if (b == -2) {
            std::cerr << "\n(The input ended, so the program stopped.)\n";
            throw ExitSignal{1};
        }
        return Value::Str(decodeKey(b));
    });

    // ------------------------------------------------ the terminal itself
    def("is_terminal", 0, 0, [](Interpreter&, Args&, int) { return Value::Bool(isatty(0) && isatty(1)); });
    def("terminal_size", 0, 0, [](Interpreter&, Args&, int) {
        int w, h;
        getSize(w, h);
        Value d = Value::Dict();
        d.dictSet("width", Value::Num(w));
        d.dictSet("height", Value::Num(h));
        return d;
    });
    // fullscreen(true): your own clean screen, hidden cursor, instant keys. fullscreen(false): everything back as it was.
    def("fullscreen", 1, 1, [](Interpreter&, Args& a, int ln) {
        bool on = needBool(a[0], "fullscreen", ln);
        if (on && !ts.altOn) {
            armCleanup();
            ts.altOn = ts.cursorHidden = true;
            emit("\033[?1049h\033[?25l\033[2J\033[H");
            setInstantKeys(true);
            scr.full = true;
        } else if (!on && ts.altOn) {
            std::cout << std::flush;
            setInstantKeys(false);
            restoreTerminal();
        }
        return Value();
    });
    def("hide_cursor", 0, 0, [](Interpreter&, Args&, int) { armCleanup(); ts.cursorHidden = true; emit("\033[?25l"); return Value(); });
    def("show_cursor", 0, 0, [](Interpreter&, Args&, int) { ts.cursorHidden = false; emit("\033[?25h"); return Value(); });
    def("bell", 0, 0, [](Interpreter&, Args&, int) { emit("\a"); return Value(); });

    // ------------------------------------------------ text with style (for printing directly)
    // paint("Danger", "bold red on black") gives the text wrapped in style codes; cursor_to(x, y) gives the codes
    // that move the cursor (1,1 is the top-left). Print them with show_inline.
    def("paint", 2, 2, [](Interpreter&, Args& a, int ln) {
        std::string codes = styleCodes(optionalText(a, 1, "paint", ln), ln);
        if (codes.empty()) return Value::Str(a[0].toString());
        return Value::Str("\033[" + codes + "m" + a[0].toString() + "\033[0m");
    });
    def("cursor_to", 2, 2, [](Interpreter&, Args& a, int ln) {
        long long x = needInt(a[0], "cursor_to", ln), y = needInt(a[1], "cursor_to", ln);
        if (x < 1 || y < 1) err("'cursor_to' needs positions of 1 or more (1, 1 is the top-left corner).", ln);
        return Value::Str("\033[" + std::to_string(y) + ";" + std::to_string(x) + "H");
    });
    // text_width("█▀") counts characters, not bytes (length() counts bytes).
    def("text_width", 1, 1, [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::String) err(std::string("'text_width' needs text, but got a ") + a[0].typeName() + ".", ln);
        long long n = 0;
        for (size_t i = 0; i < a[0].str().size(); i += glyphLength(static_cast<unsigned char>(a[0].str()[i]))) ++n;
        return Value::Num(static_cast<double>(n));
    });

    // ------------------------------------------------ the screen you draw on
    // x is the column and y is the row; (1, 1) is the top-left corner. Nothing appears until draw_screen().
    def("clear_screen", 0, 1, [](Interpreter&, Args& a, int ln) {   // clear_screen("on blue") fills the background
        ensureScreen();
        std::string codes = styleCodes(optionalText(a, 0, "clear_screen", ln), ln);
        for (auto& c : scr.cells) { c.ch = " "; c.sgr = codes; }
        return Value();
    });
    def("put", 3, 4, [](Interpreter&, Args& a, int ln) {   // put(10, 5, "@", "bold green")
        ensureScreen();
        long long x = needInt(a[0], "put", ln), y = needInt(a[1], "put", ln);
        putText(x, y, a[2].toString(), styleCodes(optionalText(a, 3, "put", ln), ln));
        return Value();
    });
    def("fill_box", 4, 6, [](Interpreter&, Args& a, int ln) {   // fill_box(x, y, width, height, "#", "red")
        ensureScreen();
        long long x = needInt(a[0], "fill_box", ln), y = needInt(a[1], "fill_box", ln);
        long long w = needInt(a[2], "fill_box", ln), h = needInt(a[3], "fill_box", ln);
        std::string ch = firstGlyph(a.size() > 4 ? a[4].toString() : " ");
        std::string codes = styleCodes(optionalText(a, 5, "fill_box", ln), ln);
        for (long long j = 0; j < h; ++j)
            for (long long i = 0; i < w; ++i)
                if (Cell* c = cellAt(x + i, y + j)) { c->ch = ch; c->sgr = codes; }
        return Value();
    });
    def("box", 4, 5, [](Interpreter&, Args& a, int ln) {   // box(x, y, width, height, "cyan"): an outline made of + - |
        ensureScreen();
        long long x = needInt(a[0], "box", ln), y = needInt(a[1], "box", ln);
        long long w = needInt(a[2], "box", ln), h = needInt(a[3], "box", ln);
        if (w < 2 || h < 2) err("'box' needs a width and height of at least 2.", ln);
        std::string codes = styleCodes(optionalText(a, 4, "box", ln), ln);
        auto set = [&](long long cx, long long cy, const char* ch) { if (Cell* c = cellAt(cx, cy)) { c->ch = ch; c->sgr = codes; } };
        for (long long i = 1; i < w - 1; ++i) { set(x + i, y, "-"); set(x + i, y + h - 1, "-"); }
        for (long long j = 1; j < h - 1; ++j) { set(x, y + j, "|"); set(x + w - 1, y + j, "|"); }
        set(x, y, "+"); set(x + w - 1, y, "+"); set(x, y + h - 1, "+"); set(x + w - 1, y + h - 1, "+");
        return Value();
    });
    def("draw_screen", 0, 0, [](Interpreter&, Args&, int) { drawScreen(); return Value(); });
}

} // namespace wst

#else   // Windows: not ported yet, so the terminal functions simply do not exist there.

namespace wst {
void Interpreter::registerTerminalBuiltins() {}
}

#endif
