// waste (wst) - the standard library.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <random>
#include <thread>

#include "interpreter.hpp"

namespace wst {

namespace {

[[noreturn]] void err(const std::string& msg, int line) { throw WasteError(msg, line); }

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

long long needInt(const Value& v, const char* fn, int line) {
    double d = needNum(v, fn, line);
    if (std::floor(d) != d) err(std::string("'") + fn + "' needs a whole number, but got " + numberToString(d) + ".", line);
    return static_cast<long long>(d);
}

std::string trimStr(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::mt19937& rng() {
    static std::mt19937 gen{std::random_device{}()};
    return gen;
}

std::string timeString(const char* fmt) {
    std::time_t t = std::time(nullptr);
    char buf[64];
    std::strftime(buf, sizeof buf, fmt, std::localtime(&t));
    return buf;
}

// Order used by sort(): numbers first, then text, then everything else.
bool sortLess(const Value& a, const Value& b) {
    auto rank = [](const Value& v) { return v.type == VT::Number ? 0 : (v.type == VT::String ? 1 : 2); };
    int ra = rank(a), rb = rank(b);
    if (ra != rb) return ra < rb;
    if (ra == 0) return a.num < b.num;
    return a.toString() < b.toString();
}

Value sliceOf(const Value& x, std::vector<Value>& a, int ln, const char* fn) {
    long long len = x.type == VT::String ? static_cast<long long>(x.str().size()) : static_cast<long long>(x.items().size());
    long long start = needInt(a[1], fn, ln);
    long long end = a.size() > 2 ? needInt(a[2], fn, ln) : len;
    if (start < 1) start = 1;
    if (end > len) end = len;
    if (x.type == VT::String) {
        if (start > end) return Value::Str("");
        return Value::Str(x.str().substr(static_cast<size_t>(start - 1), static_cast<size_t>(end - start + 1)));
    }
    Value out = Value::List();
    for (long long i = start; i <= end; ++i) out.itemsw().push_back(x.items()[static_cast<size_t>(i - 1)]);
    return out;
}

// ---- v0.0.2 helpers ----
const std::string& needText(const Value& v, const char* fn, int line) {
    if (v.type != VT::String)
        err(std::string("'") + fn + "' needs text, but got a " + v.typeName() + ".", line);
    return v.str();
}

// Splits text into lines. A trailing newline does not create an extra empty line; "\r\n" is handled.
Value splitLines(const std::string& text) {
    Value out = Value::List();
    size_t start = 0;
    while (start < text.size()) {
        size_t p = text.find('\n', start);
        std::string line = text.substr(start, p == std::string::npos ? std::string::npos : p - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.itemsw().push_back(Value::Str(line));
        if (p == std::string::npos) break;
        start = p + 1;
    }
    return out;
}

std::string padded(const Value& text, const Value& width, const Value* fill, bool left, const char* fn, int ln) {
    std::string s = text.toString();
    long long w = needInt(width, fn, ln);
    std::string ch = fill ? needText(*fill, fn, ln) : std::string(" ");
    if (ch.size() != 1) err(std::string("'") + fn + "' needs a single character to pad with.", ln);
    if (w > 10000000) err(std::string("'") + fn + "' would make an enormous piece of text.", ln);
    if (static_cast<long long>(s.size()) >= w) return s;
    std::string fillStr(static_cast<size_t>(w) - s.size(), ch[0]);
    return left ? fillStr + s : s + fillStr;
}

} // namespace

// ---- the read-only library functions the interpreter can also call without copying their arguments first.
// (Interpreter::evalFastCall calls these directly; the library entries below call them too, so the rules and the
// error messages live in exactly one place.)

Value libLength(const Value& v, int ln) {
    switch (v.type) {
        case VT::String: return Value::Num(static_cast<double>(v.str().size()));
        case VT::List:
        case VT::Dict:   return Value::Num(static_cast<double>(v.items().size()));
        default: err(std::string("'length' works on text, lists and dictionaries, not a ") + v.typeName() + ".", ln);
    }
}

Value libIsEmpty(const Value& v, int ln) {
    switch (v.type) {
        case VT::Null:   return Value::Bool(true);
        case VT::String: return Value::Bool(v.str().empty());
        case VT::List:
        case VT::Dict:   return Value::Bool(v.items().empty());
        default: err(std::string("'is_empty' works on text, lists, dictionaries and nothing, not a ") + v.typeName() + ".", ln);
    }
}

Value libContains(const Value& c, const Value& x, int ln) {
    if (c.type == VT::String) return Value::Bool(c.str().find(x.toString()) != std::string::npos);
    if (c.type == VT::List) {
        for (const auto& v : c.items()) if (v.equals(x)) return Value::Bool(true);
        return Value::Bool(false);
    }
    if (c.type == VT::Dict) return Value::Bool(c.dictIndex(x.toString()) >= 0);
    err(std::string("'contains' works on text, lists and dictionaries, not a ") + c.typeName() + ".", ln);
}

Value libFirst(const Value& v, int ln) {
    if (v.type == VT::String && !v.str().empty()) return Value::Str(v.str().substr(0, 1));
    if (v.type == VT::List && !v.items().empty()) return v.items().front();
    err("'first' needs a list or text that is not empty.", ln);
}

Value libLast(const Value& v, int ln) {
    if (v.type == VT::String && !v.str().empty()) return Value::Str(v.str().substr(v.str().size() - 1));
    if (v.type == VT::List && !v.items().empty()) return v.items().back();
    err("'last' needs a list or text that is not empty.", ln);
}

Value libCount(const Value& c, const Value& x, int ln) {
    long long n = 0;
    if (c.type == VT::String) {
        std::string part = x.toString();
        if (part.empty()) err("'count' needs a non-empty piece of text to look for.", ln);
        size_t p = 0;
        while ((p = c.str().find(part, p)) != std::string::npos) { ++n; p += part.size(); }
    } else if (c.type == VT::List) {
        for (const auto& v : c.items()) if (v.equals(x)) ++n;
    } else {
        err(std::string("'count' works on text and lists, not a ") + c.typeName() + ".", ln);
    }
    return Value::Num(static_cast<double>(n));
}

Value libFind(const Value& c, const Value& x, int ln) {
    if (c.type == VT::String) {
        size_t p = c.str().find(x.toString());
        return Value::Num(p == std::string::npos ? 0.0 : static_cast<double>(p + 1));
    }
    if (c.type == VT::List) {
        for (size_t i = 0; i < c.items().size(); ++i)
            if (c.items()[i].equals(x)) return Value::Num(static_cast<double>(i + 1));
        return Value::Num(0);
    }
    err(std::string("'find' works on text and lists, not a ") + c.typeName() + ".", ln);
}

Value libGetOr(const Value& c, const Value& key, const Value& fallback, int ln) {
    if (c.type == VT::Dict) {
        int k = c.dictIndex(key.toString());
        return k >= 0 ? c.items()[static_cast<size_t>(k)] : fallback;
    }
    if (c.type == VT::List) {
        long long i = needInt(key, "get_or", ln);
        return (i >= 1 && i <= static_cast<long long>(c.items().size())) ? c.items()[static_cast<size_t>(i - 1)] : fallback;
    }
    err(std::string("'get_or' works on dictionaries and lists, not a ") + c.typeName() + ".", ln);
}

void Interpreter::registerBuiltins() {
    auto def = [this](const char* name, int mn, int mx, BuiltinFn fn) { builtins[name] = Builtin{mn, mx, std::move(fn)}; };
    using Args = std::vector<Value>;

    // ------------------------------------------------ math
    def("round", 1, 2, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "round", ln);
        if (a.size() == 1) return Value::Num(std::round(x));
        double p = std::pow(10.0, needNum(a[1], "round", ln));
        return Value::Num(std::round(x * p) / p);
    });
    def("floor", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::floor(needNum(a[0], "floor", ln))); });
    def("ceil",  1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::ceil(needNum(a[0], "ceil", ln))); });
    def("abs",   1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::fabs(needNum(a[0], "abs", ln))); });
    def("sqrt",  1, 1, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "sqrt", ln);
        if (x < 0) err("'sqrt' cannot take a negative number.", ln);
        return Value::Num(std::sqrt(x));
    });
    def("sin", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::sin(needNum(a[0], "sin", ln))); });
    def("cos", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::cos(needNum(a[0], "cos", ln))); });
    def("tan", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::tan(needNum(a[0], "tan", ln))); });
    def("exp", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::exp(needNum(a[0], "exp", ln))); });
    def("log", 1, 1, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "log", ln);
        if (x <= 0) err("'log' needs a number greater than zero.", ln);
        return Value::Num(std::log(x));
    });
    def("log10", 1, 1, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "log10", ln);
        if (x <= 0) err("'log10' needs a number greater than zero.", ln);
        return Value::Num(std::log10(x));
    });
    def("pi", 0, 0, [](Interpreter&, Args&, int) { return Value::Num(3.14159265358979323846); });

    auto extreme = [](bool wantMax) {
        const char* nm = wantMax ? "max" : "min";
        return [wantMax, nm](Interpreter&, Args& a, int ln) {
            const std::vector<Value>* src = &a;
            if (a.size() == 1 && a[0].type == VT::List) src = &a[0].items();
            if (src->empty()) err(std::string("'") + nm + "' needs at least one number.", ln);
            double best = needNum((*src)[0], nm, ln);
            for (size_t i = 1; i < src->size(); ++i) {
                double v = needNum((*src)[i], nm, ln);
                best = wantMax ? std::max(best, v) : std::min(best, v);
            }
            return Value::Num(best);
        };
    };
    def("max", 1, -1, extreme(true));
    def("min", 1, -1, extreme(false));

    def("sum", 1, 1, [](Interpreter&, Args& a, int ln) {
        double t = 0;
        for (const auto& v : needList(a[0], "sum", ln)) t += needNum(v, "sum", ln);
        return Value::Num(t);
    });
    def("average", 1, 1, [](Interpreter&, Args& a, int ln) {
        const auto& l = needList(a[0], "average", ln);
        if (l.empty()) err("'average' needs a list with at least one number.", ln);
        double t = 0;
        for (const auto& v : l) t += needNum(v, "average", ln);
        return Value::Num(t / static_cast<double>(l.size()));
    });
    def("random", 0, 2, [](Interpreter&, Args& a, int ln) {
        if (a.empty()) return Value::Num(std::uniform_real_distribution<double>(0.0, 1.0)(rng()));
        if (a.size() == 1) err("'random' needs either no arguments, or a minimum and a maximum: random(1, 6).", ln);
        long long lo = needInt(a[0], "random", ln), hi = needInt(a[1], "random", ln);
        if (lo > hi) std::swap(lo, hi);
        return Value::Num(static_cast<double>(std::uniform_int_distribution<long long>(lo, hi)(rng())));
    });

    // ------------------------------------------------ text
    def("uppercase", 1, 1, [](Interpreter&, Args& a, int) {
        std::string s = a[0].toString();
        for (auto& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return Value::Str(s);
    });
    def("lowercase", 1, 1, [](Interpreter&, Args& a, int) {
        std::string s = a[0].toString();
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return Value::Str(s);
    });
    def("trim", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(trimStr(a[0].toString())); });
    def("length", 1, 1, [](Interpreter&, Args& a, int ln) { return libLength(a[0], ln); });
    def("contains", 2, 2, [](Interpreter&, Args& a, int ln) { return libContains(a[0], a[1], ln); });
    def("starts_with", 2, 2, [](Interpreter&, Args& a, int) {
        std::string s = a[0].toString(), p = a[1].toString();
        return Value::Bool(s.size() >= p.size() && s.compare(0, p.size(), p) == 0);
    });
    def("ends_with", 2, 2, [](Interpreter&, Args& a, int) {
        std::string s = a[0].toString(), p = a[1].toString();
        return Value::Bool(s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0);
    });
    def("split", 2, 2, [](Interpreter&, Args& a, int) {
        std::string text = a[0].toString(), delim = a[1].toString();
        Value out = Value::List();
        if (delim.empty()) {
            for (char c : text) out.itemsw().push_back(Value::Str(std::string(1, c)));
            return out;
        }
        size_t start = 0, p;
        while ((p = text.find(delim, start)) != std::string::npos) {
            out.itemsw().push_back(Value::Str(text.substr(start, p - start)));
            start = p + delim.size();
        }
        out.itemsw().push_back(Value::Str(text.substr(start)));
        return out;
    });
    def("join", 1, 2, [](Interpreter&, Args& a, int ln) {
        std::string delim = a.size() > 1 ? a[1].toString() : "";
        std::string out;
        const auto& l = needList(a[0], "join", ln);
        for (size_t i = 0; i < l.size(); ++i) {
            if (i) out += delim;
            out += l[i].toString();
        }
        return Value::Str(out);
    });
    def("replace", 3, 3, [](Interpreter&, Args& a, int ln) {
        std::string text = a[0].toString(), target = a[1].toString(), rep = a[2].toString();
        if (target.empty()) err("'replace' needs a non-empty piece of text to look for.", ln);
        std::string out;
        size_t start = 0, p;
        while ((p = text.find(target, start)) != std::string::npos) {
            out += text.substr(start, p - start) + rep;
            start = p + target.size();
        }
        out += text.substr(start);
        return Value::Str(out);
    });
    auto slice = [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::String && a[0].type != VT::List)
            err(std::string("'slice' works on text and lists, not a ") + a[0].typeName() + ".", ln);
        return sliceOf(a[0], a, ln, "slice");
    };
    def("slice", 2, 3, slice);
    def("substring", 2, 3, slice);
    def("find", 2, 2, [](Interpreter&, Args& a, int ln) { return libFind(a[0], a[1], ln); });

    // ------------------------------------------------ conversion
    def("text", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(a[0].toString()); });
    def("number", 1, 1, [](Interpreter&, Args& a, int ln) {
        const Value& v = a[0];
        if (v.type == VT::Number) return v;
        if (v.type == VT::Bool) return Value::Num(v.b ? 1 : 0);
        if (v.type == VT::String) {
            std::string s = trimStr(v.str());
            char* end = nullptr;
            double d = std::strtod(s.c_str(), &end);
            if (!s.empty() && end && *end == '\0') return Value::Num(d);
            err("Cannot turn the text \"" + v.str() + "\" into a number.", ln);
        }
        err(std::string("Cannot turn a ") + v.typeName() + " into a number.", ln);
    });
    def("type_of", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(a[0].typeName()); });

    // ------------------------------------------------ lists & dictionaries
    def("sort", 1, 1, [](Interpreter&, Args& a, int ln) {
        needList(a[0], "sort", ln);
        Value out = a[0];
        std::stable_sort(out.itemsw().begin(), out.itemsw().end(), sortLess);
        return out;
    });
    def("reverse", 1, 1, [](Interpreter&, Args& a, int ln) {
        if (a[0].type == VT::String) { Value v = a[0]; std::reverse(v.strw().begin(), v.strw().end()); return v; }
        needList(a[0], "reverse", ln);
        Value out = a[0];
        std::reverse(out.itemsw().begin(), out.itemsw().end());
        return out;
    });
    def("range", 1, 3, [](Interpreter&, Args& a, int ln) {
        long long from = 1, to, step;
        if (a.size() == 1) { to = needInt(a[0], "range", ln); }
        else { from = needInt(a[0], "range", ln); to = needInt(a[1], "range", ln); }
        step = a.size() == 3 ? needInt(a[2], "range", ln) : (from <= to ? 1 : -1);
        if (step == 0) err("'range' cannot use a step of zero.", ln);
        Value out = Value::List();
        if ((step > 0 && from <= to) || (step < 0 && from >= to)) {
            long long count = (to - from) / step + 1;
            if (count > 10000000) err("'range' would make an enormous list.", ln);
        }
        for (long long i = from; step > 0 ? i <= to : i >= to; i += step) out.itemsw().push_back(Value::Num(static_cast<double>(i)));
        return out;
    });
    def("keys", 1, 1, [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::Dict) err(std::string("'keys' needs a dictionary, but got a ") + a[0].typeName() + ".", ln);
        Value out = Value::List();
        for (const auto& k : a[0].keys()) out.itemsw().push_back(Value::Str(k));
        return out;
    });
    def("values", 1, 1, [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::Dict) err(std::string("'values' needs a dictionary, but got a ") + a[0].typeName() + ".", ln);
        Value out = Value::List();
        out.itemsw() = a[0].items();
        return out;
    });

    // ------------------------------------------------ files & system
    def("file_exists", 1, 1, [](Interpreter&, Args& a, int) {
        std::ifstream in(a[0].toString());
        return Value::Bool(static_cast<bool>(in));
    });
    def("delete_file", 1, 1, [](Interpreter& in, Args& a, int ln) {
        std::string p = a[0].toString();
        if (Interpreter::journaling) in.txBackupFile(p, ln);   // inside a transaction: keep a copy so it can be put back
        if (std::remove(p.c_str()) != 0) err("Could not delete the file \"" + p + "\".", ln);
        return Value();
    });
    def("current_time", 0, 0, [](Interpreter&, Args&, int) { return Value::Str(timeString("%Y-%m-%d %H:%M:%S")); });
    def("current_date", 0, 0, [](Interpreter&, Args&, int) { return Value::Str(timeString("%Y-%m-%d")); });
    def("timestamp", 0, 0, [](Interpreter&, Args&, int) {
        return Value::Num(static_cast<double>(std::time(nullptr)));
    });
    def("environment", 1, 1, [](Interpreter&, Args& a, int) {
        const char* v = std::getenv(a[0].toString().c_str());
        return Value::Str(v ? v : "");
    });
    // v0.0.8: set_environment(name, value) sets an environment variable for this program and
    // anything it starts afterwards with run() or run_live().
    def("set_environment", 2, 2, [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::String) err("'set_environment' needs text, but got a " + std::string(a[0].typeName()) + ".", ln);
        const std::string& name = a[0].str();
        std::string value = a[1].toString();
#ifdef _WIN32
        _putenv_s(name.c_str(), value.c_str());
#else
        ::setenv(name.c_str(), value.c_str(), 1);
#endif
        return Value();
    });
    def("ask", 0, 1, [](Interpreter&, Args& a, int) {
        if (!a.empty()) std::cout << a[0].toString();
        std::cout << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) {
            // Input has ended (Ctrl+D / Ctrl+Z, or a pipe ran dry). Stop instead of looping forever.
            std::cout << std::flush;
            std::cerr << "\n(The input ended, so the program stopped.)\n";
            throw ExitSignal{1};
        }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return Value::Str(line);
    });
    def("wait", 1, 1, [](Interpreter&, Args& a, int ln) {
        double s = needNum(a[0], "wait", ln);
        if (s > 0) {
            std::cout << std::flush;
            std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(s * 1000)));
        }
        return Value();
    });
    def("quit", 0, 1, [](Interpreter& in, Args& a, int ln) -> Value {
        int code = a.empty() ? in.exitStatus : static_cast<int>(needNum(a[0], "quit", ln));   // v0.0.6: set_exit_status() is the default
        throw ExitSignal{code};
    });

    // ------------------------------------------------ GUI helpers
    def("get_input", 1, 1, [](Interpreter& in, Args& a, int) {
        auto it = in.inputValues.find(a[0].toString());
        return Value::Str(it == in.inputValues.end() ? "" : it->second);
    });
    def("set_input", 2, 2, [](Interpreter& in, Args& a, int) {
        in.inputValues[a[0].toString()] = a[1].toString();
        return Value();
    });
    def("set_text", 2, 2, [](Interpreter& in, Args& a, int) {
        in.textOverrides[a[0].toString()] = a[1].toString();
        return Value();
    });
    // =====================================================================
    // v0.0.2 additions.
    // Everything registered above this line is "legacy": a program cannot define its own function
    // with one of those names. Everything below can be shadowed by a user function of the same
    // name, so programs written for v0.0.1 never break because of a new library name.
    // =====================================================================
    for (const auto& kv : builtins) legacyBuiltins.insert(kv.first);

    // ------------------------------------------------ functions as values (by name)
    // There are no anonymous functions in waste; you pass the NAME of a function as text.
    //   function double $x { return $x * 2; }
    //   $doubled = map([1, 2, 3], "double");        # [2, 4, 6]
    def("call", 1, -1, [](Interpreter& in, Args& a, int ln) {
        Args rest(a.begin() + 1, a.end());
        return in.callFunction(needText(a[0], "call", ln), rest, ln);
    });
    def("function_exists", 1, 1, [](Interpreter& in, Args& a, int ln) {
        const std::string& n = needText(a[0], "function_exists", ln);
        return Value::Bool(in.functions.count(n) > 0 || in.builtins.count(n) > 0);
    });
    def("map", 2, 2, [](Interpreter& in, Args& a, int ln) {
        const auto& l = needList(a[0], "map", ln);
        const std::string& fn = needText(a[1], "map", ln);
        Value out = Value::List();
        for (const auto& item : l) { Args one{item}; out.itemsw().push_back(in.callFunction(fn, one, ln)); }
        return out;
    });
    def("filter", 2, 2, [](Interpreter& in, Args& a, int ln) {
        const auto& l = needList(a[0], "filter", ln);
        const std::string& fn = needText(a[1], "filter", ln);
        Value out = Value::List();
        for (const auto& item : l) {
            Args one{item};
            Value keep = in.callFunction(fn, one, ln);
            if (keep.type != VT::Bool) err("'filter' needs the function \"" + fn + "\" to return true or false.", ln);
            if (keep.b) out.itemsw().push_back(item);
        }
        return out;
    });
    // reduce(list, "fn", start) calls fn(total, item) for every item. The start value is optional.
    def("reduce", 2, 3, [](Interpreter& in, Args& a, int ln) -> Value {
        const auto& l = needList(a[0], "reduce", ln);
        const std::string& fn = needText(a[1], "reduce", ln);
        size_t i = 0;
        Value total;
        if (a.size() == 3) total = a[2];
        else {
            if (l.empty()) err("'reduce' needs a start value when the list is empty.", ln);
            total = l[0];
            i = 1;
        }
        for (; i < l.size(); ++i) { Args two{total, l[i]}; total = in.callFunction(fn, two, ln); }
        return total;
    });
    // sort_by(list_of_dictionaries, "key") sorts records by one of their keys.
    def("sort_by", 2, 2, [](Interpreter&, Args& a, int ln) {
        const auto& l = needList(a[0], "sort_by", ln);
        std::string key = a[1].toString();
        for (const auto& item : l) {
            if (item.type != VT::Dict) err("'sort_by' needs a list of dictionaries, but found a " + std::string(item.typeName()) + ".", ln);
            if (item.dictIndex(key) < 0) err("'sort_by' found a dictionary with no key called '" + key + "'.", ln);
        }
        Value out = a[0];
        std::stable_sort(out.itemsw().begin(), out.itemsw().end(), [&key](const Value& x, const Value& y) {
            return sortLess(x.items()[static_cast<size_t>(x.dictIndex(key))], y.items()[static_cast<size_t>(y.dictIndex(key))]);
        });
        return out;
    });

    // ------------------------------------------------ lists & dictionaries
    def("first", 1, 1, [](Interpreter&, Args& a, int ln) { return libFirst(a[0], ln); });
    def("last", 1, 1, [](Interpreter&, Args& a, int ln) { return libLast(a[0], ln); });
    def("unique", 1, 1, [](Interpreter&, Args& a, int ln) {
        Value out = Value::List();
        for (const auto& v : needList(a[0], "unique", ln)) {
            bool seen = false;
            for (const auto& o : out.items()) if (o.equals(v)) { seen = true; break; }
            if (!seen) out.itemsw().push_back(v);
        }
        return out;
    });
    def("count", 2, 2, [](Interpreter&, Args& a, int ln) { return libCount(a[0], a[1], ln); });
    def("is_empty", 1, 1, [](Interpreter&, Args& a, int ln) { return libIsEmpty(a[0], ln); });
    def("merge", 2, 2, [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::Dict || a[1].type != VT::Dict) err("'merge' needs two dictionaries. Keys in the second one win.", ln);
        Value out = a[0];
        for (size_t i = 0; i < a[1].items().size(); ++i) out.dictSet(a[1].keys()[i], a[1].items()[i]);
        return out;
    });
    // pairs($dict) -> [[key, value], ...]   handy for looping over both at once
    def("pairs", 1, 1, [](Interpreter&, Args& a, int ln) {
        if (a[0].type != VT::Dict) err(std::string("'pairs' needs a dictionary, but got a ") + a[0].typeName() + ".", ln);
        Value out = Value::List();
        for (size_t i = 0; i < a[0].items().size(); ++i) {
            Value p = Value::List();
            p.itemsw().push_back(Value::Str(a[0].keys()[i]));
            p.itemsw().push_back(a[0].items()[i]);
            out.itemsw().push_back(std::move(p));
        }
        return out;
    });
    def("random_item", 1, 1, [](Interpreter&, Args& a, int ln) {
        const auto& l = needList(a[0], "random_item", ln);
        if (l.empty()) err("'random_item' needs a list with at least one item.", ln);
        return l[std::uniform_int_distribution<size_t>(0, l.size() - 1)(rng())];
    });
    def("shuffle", 1, 1, [](Interpreter&, Args& a, int ln) {
        needList(a[0], "shuffle", ln);
        Value out = a[0];
        std::shuffle(out.itemsw().begin(), out.itemsw().end(), rng());
        return out;
    });

    // ------------------------------------------------ text
    def("capitalize", 1, 1, [](Interpreter&, Args& a, int) {   // first letter upper-case, the rest untouched
        std::string s = a[0].toString();
        if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
        return Value::Str(s);
    });
    def("pad_left",  2, 3, [](Interpreter&, Args& a, int ln) { return Value::Str(padded(a[0], a[1], a.size() > 2 ? &a[2] : nullptr, true,  "pad_left",  ln)); });
    def("pad_right", 2, 3, [](Interpreter&, Args& a, int ln) { return Value::Str(padded(a[0], a[1], a.size() > 2 ? &a[2] : nullptr, false, "pad_right", ln)); });
    def("lines", 1, 1, [](Interpreter&, Args& a, int) { return splitLines(a[0].toString()); });
    def("words", 1, 1, [](Interpreter&, Args& a, int) {
        Value out = Value::List();
        std::string s = a[0].toString(), cur;
        for (char c : s) {
            if (std::isspace(static_cast<unsigned char>(c))) { if (!cur.empty()) { out.itemsw().push_back(Value::Str(cur)); cur.clear(); } }
            else cur += c;
        }
        if (!cur.empty()) out.itemsw().push_back(Value::Str(cur));
        return out;
    });
    def("char_code", 1, 1, [](Interpreter&, Args& a, int ln) {
        const std::string& s = needText(a[0], "char_code", ln);
        if (s.empty()) err("'char_code' needs at least one character.", ln);
        return Value::Num(static_cast<double>(static_cast<unsigned char>(s[0])));
    });
    def("char_from", 1, 1, [](Interpreter&, Args& a, int ln) {
        long long n = needInt(a[0], "char_from", ln);
        if (n < 1 || n > 127) err("'char_from' needs a character code from 1 to 127.", ln);
        return Value::Str(std::string(1, static_cast<char>(n)));
    });

    // ------------------------------------------------ math
    def("clamp", 3, 3, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "clamp", ln), lo = needNum(a[1], "clamp", ln), hi = needNum(a[2], "clamp", ln);
        if (lo > hi) err("'clamp' needs the minimum to be no larger than the maximum.", ln);
        return Value::Num(std::max(lo, std::min(hi, x)));
    });
    def("sign", 1, 1, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "sign", ln);
        return Value::Num(x > 0 ? 1 : (x < 0 ? -1 : 0));
    });
    def("product", 1, 1, [](Interpreter&, Args& a, int ln) {
        double t = 1;
        for (const auto& v : needList(a[0], "product", ln)) t *= needNum(v, "product", ln);
        return Value::Num(t);
    });
    def("atan", 1, 1, [](Interpreter&, Args& a, int ln) { return Value::Num(std::atan(needNum(a[0], "atan", ln))); });
    def("atan2", 2, 2, [](Interpreter&, Args& a, int ln) { return Value::Num(std::atan2(needNum(a[0], "atan2", ln), needNum(a[1], "atan2", ln))); });
    def("asin", 1, 1, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "asin", ln);
        if (x < -1 || x > 1) err("'asin' needs a number from -1 to 1.", ln);
        return Value::Num(std::asin(x));
    });
    def("acos", 1, 1, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "acos", ln);
        if (x < -1 || x > 1) err("'acos' needs a number from -1 to 1.", ln);
        return Value::Num(std::acos(x));
    });
    // fixed(19.5, 2) -> "19.50"   (text with an exact number of decimal places; good for money)
    def("fixed", 2, 2, [](Interpreter&, Args& a, int ln) {
        double x = needNum(a[0], "fixed", ln);
        long long p = needInt(a[1], "fixed", ln);
        if (p < 0 || p > 20) err("'fixed' needs a number of decimal places from 0 to 20.", ln);
        char buf[512];
        std::snprintf(buf, sizeof buf, "%.*f", static_cast<int>(p), x);
        return Value::Str(buf);
    });

    // ------------------------------------------------ input / output / files
    def("show_inline", 0, -1, [](Interpreter&, Args& a, int) {   // like show, but no new line at the end
        std::string line;
        for (size_t i = 0; i < a.size(); ++i) { if (i) line += " "; line += a[i].toString(); }
        std::cout << line << std::flush;
        return Value();
    });
    // ask_number("Age: ") keeps asking until the user types a valid number.
    def("ask_number", 0, 1, [](Interpreter&, Args& a, int) {
        while (true) {
            if (!a.empty()) std::cout << a[0].toString();
            std::cout << std::flush;
            std::string line;
            if (!std::getline(std::cin, line)) {
                std::cout << std::flush;
                std::cerr << "\n(The input ended, so the program stopped.)\n";
                throw ExitSignal{1};
            }
            std::string t = trimStr(line);
            char* end = nullptr;
            double d = std::strtod(t.c_str(), &end);
            if (!t.empty() && end && *end == '\0') return Value::Num(d);
            std::cout << "Please type a number.\n";
        }
    });
    def("read_lines", 1, 1, [](Interpreter&, Args& a, int ln) {
        std::string path = a[0].toString();
        std::ifstream in(path, std::ios::binary);
        if (!in) err("Could not read the file \"" + path + "\". Does it exist?", ln);
        std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return splitLines(all);
    });
    // =====================================================================
    // v0.0.4 additions (also safe to shadow with your own functions).
    // =====================================================================

    // ------------------------------------------------ iterating with functions (by name)
    // each(list, "fn") calls fn(item) for every item (for side effects such as showing things).
    def("each", 2, 2, [](Interpreter& in, Args& a, int ln) {
        const auto& l = needList(a[0], "each", ln);
        const std::string& fn = needText(a[1], "each", ln);
        for (const auto& item : l) { Args one{item}; in.callFunction(fn, one, ln); }
        return Value();
    });
    // any(list, "fn") / all(list, "fn"): does fn return true for at least one / for every item?
    auto quantifier = [](bool wantAny) {
        const char* nm = wantAny ? "any" : "all";
        return [wantAny, nm](Interpreter& in, Args& a, int ln) {
            const auto& l = needList(a[0], nm, ln);
            const std::string& fn = needText(a[1], nm, ln);
            for (const auto& item : l) {
                Args one{item};
                Value r = in.callFunction(fn, one, ln);
                if (r.type != VT::Bool) err(std::string("'") + nm + "' needs the function \"" + fn + "\" to return true or false.", ln);
                if (wantAny && r.b) return Value::Bool(true);
                if (!wantAny && !r.b) return Value::Bool(false);
            }
            return Value::Bool(!wantAny);
        };
    };
    def("any", 2, 2, quantifier(true));
    def("all", 2, 2, quantifier(false));

    // ------------------------------------------------ shaping lists
    def("take", 2, 2, [](Interpreter&, Args& a, int ln) -> Value {   // the first n items (or characters)
        long long n = needInt(a[1], "take", ln);
        if (n < 0) err("'take' needs a number that is not negative.", ln);
        if (a[0].type == VT::String) return Value::Str(a[0].str().substr(0, static_cast<size_t>(n)));
        const auto& l = needList(a[0], "take", ln);
        Value out = Value::List();
        for (size_t i = 0; i < l.size() && static_cast<long long>(i) < n; ++i) out.itemsw().push_back(l[i]);
        return out;
    });
    def("drop", 2, 2, [](Interpreter&, Args& a, int ln) -> Value {   // everything except the first n
        long long n = needInt(a[1], "drop", ln);
        if (n < 0) err("'drop' needs a number that is not negative.", ln);
        if (a[0].type == VT::String) return Value::Str(static_cast<size_t>(n) >= a[0].str().size() ? "" : a[0].str().substr(static_cast<size_t>(n)));
        const auto& l = needList(a[0], "drop", ln);
        Value out = Value::List();
        for (size_t i = static_cast<size_t>(n); i < l.size(); ++i) out.itemsw().push_back(l[i]);
        return out;
    });
    // zip([1, 2], ["a", "b"]) -> [[1, "a"], [2, "b"]]   (stops at the shorter list)
    def("zip", 2, 2, [](Interpreter&, Args& a, int ln) {
        const auto& x = needList(a[0], "zip", ln);
        const auto& y = needList(a[1], "zip", ln);
        Value out = Value::List();
        for (size_t i = 0; i < x.size() && i < y.size(); ++i) {
            Value p = Value::List();
            p.itemsw().push_back(x[i]);
            p.itemsw().push_back(y[i]);
            out.itemsw().push_back(std::move(p));
        }
        return out;
    });
    // numbered(["a", "b"]) -> [[1, "a"], [2, "b"]]   (items together with their positions)
    def("numbered", 1, 1, [](Interpreter&, Args& a, int ln) {
        Value out = Value::List();
        const auto& l = needList(a[0], "numbered", ln);
        for (size_t i = 0; i < l.size(); ++i) {
            Value p = Value::List();
            p.itemsw().push_back(Value::Num(static_cast<double>(i + 1)));
            p.itemsw().push_back(l[i]);
            out.itemsw().push_back(std::move(p));
        }
        return out;
    });
    // flatten([[1, 2], [3], 4]) -> [1, 2, 3, 4]   (one level)
    def("flatten", 1, 1, [](Interpreter&, Args& a, int ln) {
        Value out = Value::List();
        for (const auto& v : needList(a[0], "flatten", ln)) {
            if (v.type == VT::List) { std::vector<Value>& dest = out.itemsw(); dest.insert(dest.end(), v.items().begin(), v.items().end()); }
            else out.itemsw().push_back(v);
        }
        return out;
    });

    // ------------------------------------------------ tasks (cooperative coroutines)
    //   function counter $n { for each $i from 1 to $n { yield $i; } }
    //   $t = new_task("counter", 3);
    //   show resume($t), resume($t);          # 1 2
    //   for each $x in $t { show $x; }        # 3   (a task can be looped over: each yield is one item)
    def("new_task", 1, -1, [](Interpreter& in, Args& a, int ln) {
        std::string fn = needText(a[0], "new_task", ln);
        Args rest(a.begin() + 1, a.end());
        return in.newTask(fn, rest, ln);
    });
    // resume(task) runs the task until its next yield (or until it ends) and gives back the yielded value
    // (or the function's return value). resume(task, value) also sends a value in: it becomes the result
    // of the yield() the task is paused at.
    def("resume", 1, 2, [](Interpreter& in, Args& a, int ln) {
        Task& t = in.taskOf(a[0], "resume", ln);
        return in.resumeTask(t, a.size() > 1 ? a[1] : Value(), ln);
    });
    // yield(value) pauses the current task and hands the value to whoever resumed it.
    def("yield", 0, 1, [](Interpreter& in, Args& a, int ln) {
        return in.yieldTask(a.empty() ? Value() : a[0], ln);
    });
    def("task_done", 1, 1, [](Interpreter& in, Args& a, int ln) {
        return Value::Bool(in.taskOf(a[0], "task_done", ln).state == Task::Done);
    });
    def("task_status", 1, 1, [](Interpreter& in, Args& a, int ln) {
        switch (in.taskOf(a[0], "task_status", ln).state) {
            case Task::Ready:     return Value::Str("ready");
            case Task::Suspended: return Value::Str("waiting");
            case Task::Running:   return Value::Str("running");
            case Task::Done:      return Value::Str("finished");
            default:              return Value::Str("failed");
        }
    });
    // collect(task) gathers every yielded value into a list; collect(task, 5) takes only the first 5.
    def("collect", 1, 2, [](Interpreter& in, Args& a, int ln) {
        Task& t = in.taskOf(a[0], "collect", ln);
        long long limit = a.size() > 1 ? needInt(a[1], "collect", ln) : -1;
        Value out = Value::List();
        out.itemsw() = in.drainTask(t, limit, ln);
        return out;
    });
    // run_all(list_of_tasks) runs them side by side, taking turns (each one runs until its next yield),
    // until every task has finished. Gives back the list of their return values.
    def("run_all", 1, 1, [](Interpreter& in, Args& a, int ln) {
        const auto& l = needList(a[0], "run_all", ln);
        std::vector<Task*> ts;
        for (const auto& v : l) ts.push_back(&in.taskOf(v, "run_all", ln));
        bool busy = true;
        while (busy) {
            busy = false;
            for (Task* t : ts) {
                if (t->state == Task::Done) continue;
                in.resumeTask(*t, Value(), ln);
                if (t->state != Task::Done) busy = true;
            }
        }
        Value out = Value::List();
        for (Task* t : ts) out.itemsw().push_back(t->result);
        return out;
    });

    // =====================================================================
    // v0.0.5 additions
    // =====================================================================
    // milliseconds() counts up from the moment the program started; subtract two readings to time something.
    def("milliseconds", 0, 0, [](Interpreter&, Args&, int) {
        static const auto start = std::chrono::steady_clock::now();
        return Value::Num(static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
    });
    // random_seed(42) makes random() / random_item() / shuffle() repeat the same sequence every run.
    def("random_seed", 1, 1, [](Interpreter&, Args& a, int ln) {
        rng().seed(static_cast<unsigned>(needInt(a[0], "random_seed", ln)));
        return Value();
    });

    // =====================================================================
    // v0.0.6 (second batch) -- safe to shadow with your own functions, like every addition after v0.0.1.
    // =====================================================================
    // write_lines("out.txt", $lines) writes one line per item, each ended by a line break,
    // so read_lines("out.txt") gives the same list back.
    def("write_lines", 2, 2, [](Interpreter& in, Args& a, int ln) {
        const std::string& path = needText(a[0], "write_lines", ln);
        const auto& l = needList(a[1], "write_lines", ln);
        if (Interpreter::journaling) in.txBackupFile(path, ln);
        std::ofstream out(path, std::ios::out);
        if (!out) err("Could not open the file \"" + path + "\" for writing.", ln);
        for (const auto& item : l) out << item.toString() << '\n';
        return Value();
    });
    // get_or($dict, "name", "Player") gives the value stored under a key, or the fallback when the key is missing.
    // On a list the key is a position (1, 2, ...); a position outside the list gives the fallback.
    def("get_or", 3, 3, [](Interpreter&, Args& a, int ln) { return libGetOr(a[0], a[1], a[2], ln); });

    registerTerminalBuiltins();   // terminal.cpp: keys, colors, the game screen
    registerSystemBuiltins();     // system.cpp (v0.0.6): arguments, streams, run, folders
    registerCodecBuiltins();      // codec.cpp (v0.0.8): base64, URL encoding, checksums
    registerFormatBuiltins();     // format.cpp (v0.0.8): tables, size/time text, character tests
}

} // namespace wst
