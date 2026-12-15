#include "interpreter.hpp"

#include "lexer.hpp"
#include "parser.hpp"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>

namespace wst {

static const int MAX_DEPTH = 1000;

Interpreter::Interpreter() {
    frames.push_back(&global);
    registerBuiltins();
}

// ------------------------------------------------------------ variables

Value* Interpreter::findVar(const std::string& name) {
    Scope* cur = frames.back();
    if (cur != &global && !cur->globals.count(name)) {
        auto it = cur->vars.find(name);
        if (it != cur->vars.end()) return &it->second;
    }
    auto it = global.vars.find(name);
    return it == global.vars.end() ? nullptr : &it->second;
}

Scope& Interpreter::scopeFor(const std::string& name) {
    Scope* cur = frames.back();
    return (cur == &global || cur->globals.count(name)) ? global : *cur;
}

Value& Interpreter::slotForAssign(const std::string& name) {
    Scope* cur = frames.back();
    if (cur == &global || cur->globals.count(name)) return global.vars[name];
    return cur->vars[name];
}

// ------------------------------------------------------------ references (no copying)

static long long toIndex(const Value& idx, int line) {
    if (idx.type != VT::Number || std::floor(idx.num) != idx.num)
        throw WasteError("A list position must be a whole number, but got " + idx.repr() + ".", line);
    return static_cast<long long>(idx.num);
}

const Value* Interpreter::indexInto(const Value& base, const Value& idx, Value& tmp, int line) {
    if (base.type == VT::List) {
        long long i = toIndex(idx, line);
        if (i < 1 || i > static_cast<long long>(base.items.size()))
            throw WasteError("Position " + std::to_string(i) + " is outside the list. The list has " +
                             std::to_string(base.items.size()) + " item(s), and positions start at 1.", line);
        return &base.items[static_cast<size_t>(i - 1)];
    }
    if (base.type == VT::Dict) {
        std::string key = idx.toString();
        int k = base.dictIndex(key);
        if (k < 0) throw WasteError("The dictionary has no key called '" + key + "'.", line);
        return &base.items[static_cast<size_t>(k)];
    }
    if (base.type == VT::String) {
        long long i = toIndex(idx, line);
        if (i < 1 || i > static_cast<long long>(base.str.size()))
            throw WasteError("Position " + std::to_string(i) + " is outside the text, which has " +
                             std::to_string(base.str.size()) + " character(s).", line);
        std::string ch(1, base.str[static_cast<size_t>(i - 1)]);
        tmp = Value::Str(ch);
        return &tmp;
    }
    throw WasteError(std::string("Square brackets [ ] only work on lists, dictionaries and text, not on a ") +
                     base.typeName() + ".", line);
}

const Value* Interpreter::ref(const Expr& e, Value& tmp) {
    switch (e.kind) {
        case EK::Var: {
            Value* p = findVar(e.name);
            if (!p) throw WasteError("The variable " + e.name + " has not been given a value yet.", e.line);
            return p;
        }
        case EK::Index: {
            Value idx = eval(*e.b);
            const Value* base = ref(*e.a, tmp);
            return indexInto(*base, idx, tmp, e.line);
        }
        case EK::Member: {
            const Value* base = ref(*e.a, tmp);
            if (base->type != VT::Dict)
                throw WasteError("The dot (.) only works on dictionaries, but this is a " +
                                 std::string(base->typeName()) + ".", e.line);
            int k = base->dictIndex(e.name);
            if (k < 0) throw WasteError("The dictionary has no key called '" + e.name + "'.", e.line);
            return &base->items[static_cast<size_t>(k)];
        }
        default:
            tmp = eval(e);
            return &tmp;
    }
}

Value* Interpreter::mutRef(const Expr& e) {
    switch (e.kind) {
        case EK::Var: {
            Value* p = findVar(e.name);
            if (!p) throw WasteError("The variable " + e.name + " has not been given a value yet.", e.line);
            return p;
        }
        case EK::Index: {
            Value idx = eval(*e.b);
            Value* base = mutRef(*e.a);
            if (base->type == VT::List) {
                long long i = toIndex(idx, e.line);
                long long n = static_cast<long long>(base->items.size());
                if (i == n + 1) base->items.push_back(Value());   // assigning just past the end appends
                else if (i < 1 || i > n)
                    throw WasteError("Position " + std::to_string(i) + " is outside the list. The list has " +
                                     std::to_string(n) + " item(s), and positions start at 1.", e.line);
                return &base->items[static_cast<size_t>(i - 1)];
            }
            if (base->type == VT::Dict) {
                std::string key = idx.toString();
                int k = base->dictIndex(key);
                if (k < 0) { base->keys.push_back(key); base->items.push_back(Value()); k = static_cast<int>(base->items.size()) - 1; }
                return &base->items[static_cast<size_t>(k)];
            }
            throw WasteError(std::string("You can only change items of a list or dictionary, not a ") +
                             base->typeName() + ".", e.line);
        }
        case EK::Member: {
            Value* base = mutRef(*e.a);
            if (base->type != VT::Dict)
                throw WasteError("The dot (.) only works on dictionaries, but this is a " +
                                 std::string(base->typeName()) + ".", e.line);
            int k = base->dictIndex(e.name);
            if (k < 0) { base->keys.push_back(e.name); base->items.push_back(Value()); k = static_cast<int>(base->items.size()) - 1; }
            return &base->items[static_cast<size_t>(k)];
        }
        default:
            throw WasteError("That cannot be changed.", e.line);
    }
}

// ------------------------------------------------------------ operators

Value Interpreter::binaryOp(const std::string& op, const Value& l, const Value& r, int line) {
    if (op == "==") return Value::Bool(l.equals(r));
    if (op == "!=") return Value::Bool(!l.equals(r));

    if (op == "<" || op == ">" || op == "<=" || op == ">=") {
        int cmp;
        if (l.type == VT::Number && r.type == VT::Number) cmp = l.num < r.num ? -1 : (l.num > r.num ? 1 : 0);
        else if (l.type == VT::String && r.type == VT::String) cmp = l.str < r.str ? -1 : (l.str > r.str ? 1 : 0);
        else throw WasteError(std::string("Cannot compare a ") + l.typeName() + " with a " + r.typeName() +
                              " using '" + op + "'. Both sides must be numbers, or both must be text.", line);
        if (op == "<") return Value::Bool(cmp < 0);
        if (op == ">") return Value::Bool(cmp > 0);
        if (op == "<=") return Value::Bool(cmp <= 0);
        return Value::Bool(cmp >= 0);
    }

    if (op == "+") {
        if (l.type == VT::Number && r.type == VT::Number) return Value::Num(l.num + r.num);
        if (l.type == VT::String || r.type == VT::String) return Value::Str(l.toString() + r.toString());
        if (l.type == VT::List && r.type == VT::List) {
            Value out = l;
            out.items.insert(out.items.end(), r.items.begin(), r.items.end());
            return out;
        }
        throw WasteError(std::string("Cannot add a ") + l.typeName() + " and a " + r.typeName() +
                         ". '+' joins text, adds numbers, or joins two lists.", line);
    }

    if (op == "*" && l.type == VT::String && r.type == VT::Number) {
        if (r.num < 0 || std::floor(r.num) != r.num || r.num * static_cast<double>(l.str.size()) > 100000000.0)
            throw WasteError("Text can only be repeated a whole, non-negative number of times (and not absurdly many).", line);
        std::string out;
        for (long long i = 0; i < static_cast<long long>(r.num); ++i) out += l.str;
        return Value::Str(out);
    }

    if (op == "-" || op == "*" || op == "/" || op == "%" || op == "^") {
        if (l.type != VT::Number || r.type != VT::Number)
            throw WasteError(std::string("'") + op + "' needs two numbers, but got a " + l.typeName() + " and a " +
                             r.typeName() + ".", line);
        if (op == "-") return Value::Num(l.num - r.num);
        if (op == "*") return Value::Num(l.num * r.num);
        if (op == "/") {
            if (r.num == 0) throw WasteError("You cannot divide by zero.", line);
            return Value::Num(l.num / r.num);
        }
        if (op == "%") {
            if (r.num == 0) throw WasteError("You cannot use % with zero (division by zero).", line);
            return Value::Num(std::fmod(l.num, r.num));
        }
        return Value::Num(std::pow(l.num, r.num));
    }

    throw WasteError("Unknown operator '" + op + "'.", line);
}

// ------------------------------------------------------------ counting (v0.0.4)

// The numbers of "from A to B [by S]". Used by counting loops and by list-building loops, so the
// numbers are produced one at a time and no list is ever made.
struct Counter {
    long long from, to, step;
    bool more(long long i) const { return step > 0 ? i <= to : i >= to; }
};

static Counter makeCounter(Interpreter& in, const Expr* a, const Expr* b, const Expr* c, int line) {
    auto whole = [&](const Expr* x, const char* what) {
        Value v = in.eval(*x);
        if (v.type != VT::Number || std::floor(v.num) != v.num)
            throw WasteError(std::string("A counting loop needs whole numbers, but the ") + what + " is " + v.repr() + ".", line);
        return static_cast<long long>(v.num);
    };
    Counter k;
    k.from = whole(a, "start");
    k.to = whole(b, "end");
    k.step = c ? whole(c, "step") : (k.from <= k.to ? 1 : -1);   // counts down by itself when start > end
    if (k.step == 0) throw WasteError("A counting loop cannot use a step of zero.", line);
    return k;
}

// ------------------------------------------------------------ expressions

Value Interpreter::eval(const Expr& e) {
    switch (e.kind) {
        case EK::Lit:
            return e.lit;

        case EK::Var:
        case EK::Index:
        case EK::Member: {
            Value tmp;
            const Value* p = ref(e, tmp);
            return *p;
        }

        case EK::ListLit: {
            Value out = Value::List();
            for (const auto& it : e.items) out.items.push_back(eval(*it));
            return out;
        }

        case EK::DictLit: {
            Value out = Value::Dict();
            for (size_t i = 0; i < e.items.size(); ++i) out.dictSet(e.keys[i], eval(*e.items[i]));
            return out;
        }

        case EK::Unary: {
            Value v = eval(*e.a);
            if (e.op == "-") {
                if (v.type != VT::Number)
                    throw WasteError(std::string("A minus sign needs a number, but got a ") + v.typeName() + ".", e.line);
                return Value::Num(-v.num);
            }
            if (v.type != VT::Bool)
                throw WasteError(std::string("'not' needs true or false, but got a ") + v.typeName() + ".", e.line);
            return Value::Bool(!v.b);
        }

        case EK::Binary: {
            if (e.op == "and" || e.op == "or") {
                Value l = eval(*e.a);
                if (l.type != VT::Bool)
                    throw WasteError("'" + e.op + "' needs true/false values, but the left side is a " + l.typeName() + ".", e.line);
                if (e.op == "and" && !l.b) return Value::Bool(false);
                if (e.op == "or" && l.b) return Value::Bool(true);
                Value r = eval(*e.b);
                if (r.type != VT::Bool)
                    throw WasteError("'" + e.op + "' needs true/false values, but the right side is a " + r.typeName() + ".", e.line);
                return Value::Bool(r.b);
            }
            Value l = eval(*e.a);
            Value r = eval(*e.b);
            return binaryOp(e.op, l, r, e.line);
        }

        case EK::Call: {
            std::vector<Value> args;
            args.reserve(e.items.size());
            for (const auto& a : e.items) args.push_back(eval(*a));
            return callFunction(e.name, args, e.line);
        }

        case EK::Pick: {   // if <cond> then <a> else <b>  (only the chosen side is evaluated)
            Value c = eval(*e.items[0]);
            if (c.type != VT::Bool)
                throw WasteError(std::string("The condition of 'if ... then ... else' must be true or false, but it is a ") +
                                 c.typeName() + " (" + c.repr() + ").", e.line);
            return eval(*e.items[c.b ? 1 : 2]);
        }

        case EK::Comprehension: {   // for each $x in <list> [where <test>] give <value>   (builds a new list)
            // The loop variable is only borrowed: whatever $x was before is put back afterwards.
            struct Restore {
                Scope& sc; const std::string& name; bool had = false; Value old;
                Restore(Scope& s, const std::string& n) : sc(s), name(n) {
                    auto it = sc.vars.find(n);
                    if (it != sc.vars.end()) { had = true; old = it->second; }
                }
                ~Restore() { if (had) sc.vars[name] = old; else sc.vars.erase(name); }
            };
            std::vector<Value> seq;
            bool counting = e.op == "count";
            Counter c{0, 0, 1};
            if (counting) {
                c = makeCounter(*this, e.items[1].get(), e.items[2].get(), e.items.size() > 3 ? e.items[3].get() : nullptr, e.line);
            } else {
                Value coll = eval(*e.a);
                if (coll.type == VT::List) seq = coll.items;
                else if (coll.type == VT::Dict) for (const auto& k : coll.keys) seq.push_back(Value::Str(k));
                else if (coll.type == VT::String) for (char ch : coll.str) seq.push_back(Value::Str(std::string(1, ch)));
                else if (coll.type == VT::Task) seq = drainTask(taskOf(coll, "for each", e.line), -1, e.line);
                else throw WasteError(std::string("'for each' needs a list (or dictionary, text or task), but got a ") +
                                      coll.typeName() + ".", e.line);
            }
            Restore guard(scopeFor(e.name), e.name);
            Value out = Value::List();
            auto visit = [&](const Value& item) {
                slotForAssign(e.name) = item;
                if (e.b && !condition(e.b, "where", e.line)) return;
                out.items.push_back(eval(*e.items[0]));
            };
            if (counting) for (long long i = c.from; c.more(i); i += c.step) visit(Value::Num(static_cast<double>(i)));
            else for (const auto& item : seq) visit(item);
            return out;
        }

        case EK::ReadFile: {
            Value path = eval(*e.a);
            if (path.type != VT::String)
                throw WasteError("The file name after 'read file' must be text, like read file \"notes.txt\".", e.line);
            std::ifstream in(path.str, std::ios::binary);
            if (!in) throw WasteError("Could not read the file \"" + path.str + "\". Does it exist?", e.line);
            std::stringstream ss;
            ss << in.rdbuf();
            return Value::Str(ss.str());
        }
    }
    return Value();
}

// ------------------------------------------------------------ functions

void Interpreter::defineFunction(const StmtP& s) {
    if (builtins.count(s->name) && legacyBuiltins.count(s->name))
        throw WasteError("'" + s->name + "' is a built-in function and cannot be redefined. Please pick another name.", s->line);
    functions[s->name] = s;
}

Value Interpreter::callFunction(const std::string& name, std::vector<Value>& args, int line) {
    auto uf = functions.find(name);
    if (uf != functions.end()) return callUser(*uf->second, args, line);

    auto bf = builtins.find(name);
    if (bf != builtins.end()) {
        const Builtin& b = bf->second;
        int n = static_cast<int>(args.size());
        if (n < b.minArgs || (b.maxArgs >= 0 && n > b.maxArgs)) {
            std::string expect;
            if (b.maxArgs < 0) expect = "at least " + std::to_string(b.minArgs);
            else if (b.minArgs == b.maxArgs) expect = std::to_string(b.minArgs);
            else expect = std::to_string(b.minArgs) + " to " + std::to_string(b.maxArgs);
            throw WasteError("'" + name + "' needs " + expect + " argument(s), but got " + std::to_string(n) + ".", line);
        }
        return b.fn(*this, args, line);
    }
    throw WasteError("There is no function called '" + name + "'. (Check the spelling, or define it with: function " + name + " ... { })", line);
}

namespace {
struct CallGuard {
    Interpreter& in;
    size_t frames;
    int depth, loops;
    explicit CallGuard(Interpreter& i) : in(i), frames(i.frames.size()), depth(i.depth), loops(i.loopDepth) {}
    ~CallGuard() { in.frames.resize(frames); in.depth = depth; in.loopDepth = loops; }
};
struct LoopScope {
    int& d;
    explicit LoopScope(int& x) : d(x) { ++d; }
    ~LoopScope() { --d; }
};
}

Value Interpreter::callUser(const Stmt& fn, std::vector<Value>& args, int line) {
    // Parameters with a default value (v0.0.2) may be left out; without defaults this is the old exact-count check.
    size_t maxArgs = fn.params.size(), minArgs = maxArgs;
    while (minArgs > 0 && minArgs - 1 < fn.defaults.size() && fn.defaults[minArgs - 1]) --minArgs;
    if (args.size() < minArgs || args.size() > maxArgs)
        throw WasteError("The function '" + fn.name + "' needs " +
                         (minArgs == maxArgs ? std::to_string(maxArgs) : std::to_string(minArgs) + " to " + std::to_string(maxArgs)) +
                         " argument(s), but got " + std::to_string(args.size()) + ".", line);
    if (depth >= MAX_DEPTH)
        throw WasteError("Functions are nested more than " + std::to_string(MAX_DEPTH) +
                         " levels deep. Is a function calling itself forever?", line);

    Scope local;
    for (size_t i = 0; i < args.size(); ++i) local.vars[fn.params[i]] = args[i];

    CallGuard guard(*this);
    frames.push_back(&local);
    ++depth;
    loopDepth = 0;
    // Fill in defaults inside the new frame, so a default may use earlier parameters.
    for (size_t i = args.size(); i < fn.params.size(); ++i) local.vars[fn.params[i]] = eval(*fn.defaults[i]);
    Flow f = execBlock(fn.body);
    if (f == Flow::Return) {
        Value out = std::move(retVal);
        retVal = Value();
        return out;
    }
    return Value();
}

// ------------------------------------------------------------ statements

bool Interpreter::condition(const ExprP& e, const char* what, int line) {
    Value v = eval(*e);
    if (v.type != VT::Bool)
        throw WasteError(std::string("The condition of '") + what + "' must be true or false, but it is a " +
                         v.typeName() + " (" + v.repr() + "). Try a comparison such as $x > 0.", line);
    return v.b;
}

Flow Interpreter::execBlock(const std::vector<StmtP>& body) {
    for (const auto& s : body) {
        Flow f = exec(s);
        if (f != Flow::Normal) return f;
    }
    return Flow::Normal;
}

void Interpreter::registerWindow(const StmtP& s) {
    const auto& w = s->window;
    if (!windows.count(w->name)) windowOrder.push_back(w->name);
    windows[w->name] = w;
}

Flow Interpreter::exec(const StmtP& sp) {
    const Stmt& s = *sp;
    switch (s.kind) {
        case SK::Assign: {
            Value v = eval(*s.value);
            if (s.op == "=") {
                if (s.target->kind == EK::Var) slotForAssign(s.target->name) = std::move(v);
                else *mutRef(*s.target) = std::move(v);
            } else {
                Value* slot = mutRef(*s.target);
                Value cur = *slot;
                *slot = binaryOp(s.op.substr(0, 1), cur, v, s.line);
            }
            return Flow::Normal;
        }

        case SK::Show: {
            std::string line;
            for (size_t i = 0; i < s.args.size(); ++i) {
                if (i) line += " ";
                line += eval(*s.args[i]).toString();
            }
            std::cout << line << '\n';
            return Flow::Normal;
        }

        case SK::ExprStmt:
            eval(*s.value);
            return Flow::Normal;

        case SK::If:
            // s.flag inverts the test (that is how "unless" works)
            if (condition(s.cond, s.flag ? "unless" : "if", s.line) != s.flag) return execBlock(s.body);
            return execBlock(s.elseBody);

        case SK::Repeat: {
            Value c = eval(*s.cond);
            if (c.type != VT::Number)
                throw WasteError(std::string("'repeat' needs a number, but got a ") + c.typeName() + ".", s.line);
            long long n = static_cast<long long>(c.num);
            LoopScope ls(loopDepth);
            for (long long i = 0; i < n; ++i) {
                Flow f = execBlock(s.body);
                if (f == Flow::Stop) break;
                if (f == Flow::Return) return f;
            }
            return Flow::Normal;
        }

        case SK::While: {
            LoopScope ls(loopDepth);
            while (condition(s.cond, s.flag ? "until" : "while", s.line) != s.flag) {   // flag = "until"
                Flow f = execBlock(s.body);
                if (f == Flow::Stop) break;
                if (f == Flow::Return) return f;
            }
            return Flow::Normal;
        }

        case SK::ForEach: {
            // One round of the loop: 0 = carry on, 1 = leave the loop (stop), 2 = return from the function.
            auto oneRound = [&](const Value& item) -> int {
                slotForAssign(s.name) = item;
                if (s.cond && !condition(s.cond, "where", s.line)) return 0;   // v0.0.4: for each ... where ...
                Flow f = execBlock(s.body);
                if (f == Flow::Stop) return 1;
                if (f == Flow::Return) return 2;
                return 0;
            };
            if (s.flag) {   // v0.0.4 counting loop: numbers are made one at a time, no list is built
                Counter c = makeCounter(*this, s.args[0].get(), s.args[1].get(), s.args.size() > 2 ? s.args[2].get() : nullptr, s.line);
                LoopScope ls(loopDepth);
                for (long long i = c.from; c.more(i); i += c.step) {
                    int r = oneRound(Value::Num(static_cast<double>(i)));
                    if (r == 1) break;
                    if (r == 2) return Flow::Return;
                }
                return Flow::Normal;
            }
            Value coll = eval(*s.value);
            if (coll.type == VT::Task) {   // v0.0.4: loop over the values a task yields, one resume at a time
                Task& t = taskOf(coll, "for each", s.line);
                LoopScope ls(loopDepth);
                while (t.state != Task::Done) {
                    Value v = resumeTask(t, Value(), s.line);
                    if (t.state == Task::Done) break;   // the final return value is not an item
                    int r = oneRound(v);
                    if (r == 1) break;
                    if (r == 2) return Flow::Return;
                }
                return Flow::Normal;
            }
            std::vector<Value> seq;
            if (coll.type == VT::List) seq = coll.items;
            else if (coll.type == VT::Dict) for (const auto& k : coll.keys) seq.push_back(Value::Str(k));
            else if (coll.type == VT::String) for (char c : coll.str) seq.push_back(Value::Str(std::string(1, c)));
            else throw WasteError(std::string("'for each' needs a list (or dictionary, or text), but got a ") +
                                  coll.typeName() + ".", s.line);
            LoopScope ls(loopDepth);
            for (auto& item : seq) {
                int r = oneRound(item);
                if (r == 1) break;
                if (r == 2) return Flow::Return;
            }
            return Flow::Normal;
        }

        case SK::Stop:
            if (loopDepth == 0) throw WasteError("'stop' can only be used inside a loop.", s.line);
            return Flow::Stop;

        case SK::Skip:
            if (loopDepth == 0) throw WasteError("'skip' can only be used inside a loop.", s.line);
            return Flow::Skip;

        case SK::FuncDecl:
            defineFunction(sp);
            return Flow::Normal;

        case SK::Return:
            if (frames.size() <= 1) throw WasteError("'return' can only be used inside a function.", s.line);
            retVal = s.value ? eval(*s.value) : Value();
            return Flow::Return;

        case SK::Try: {
            size_t savedFrames = frames.size();
            int savedDepth = depth, savedLoops = loopDepth;
            try {
                return execBlock(s.body);
            } catch (const WasteError& err) {
                frames.resize(savedFrames);
                depth = savedDepth;
                loopDepth = savedLoops;
                slotForAssign(s.name) = Value::Str(err.what());
                return execBlock(s.elseBody);
            }
        }

        case SK::Throw: {
            Value v = eval(*s.value);
            throw WasteError(v.toString(), s.line);
        }

        case SK::WriteFile: {
            Value content = eval(*s.value);
            Value path = eval(*s.target);
            if (path.type != VT::String)
                throw WasteError("The file name must be text, like: write \"hi\" to file \"a.txt\";", s.line);
            std::ofstream out(path.str, s.flag ? (std::ios::out | std::ios::app) : std::ios::out);
            if (!out) throw WasteError("Could not open the file \"" + path.str + "\" for writing.", s.line);
            out << content.toString();
            return Flow::Normal;
        }

        case SK::AddTo: {
            Value v = eval(*s.value);
            Value* list = mutRef(*s.target);
            if (list->type != VT::List)
                throw WasteError(std::string("'add' only works on lists, but this is a ") + list->typeName() + ".", s.line);
            list->items.push_back(std::move(v));
            return Flow::Normal;
        }

        case SK::RemoveFrom: {
            Value v = eval(*s.value);
            Value* coll = mutRef(*s.target);
            if (coll->type == VT::List) {
                long long i = toIndex(v, s.line);
                long long n = static_cast<long long>(coll->items.size());
                if (i < 1 || i > n)
                    throw WasteError("Position " + std::to_string(i) + " is outside the list. The list has " +
                                     std::to_string(n) + " item(s), and positions start at 1.", s.line);
                coll->items.erase(coll->items.begin() + (i - 1));
            } else if (coll->type == VT::Dict) {
                std::string key = v.toString();
                int k = coll->dictIndex(key);
                if (k < 0) throw WasteError("The dictionary has no key called '" + key + "'.", s.line);
                coll->items.erase(coll->items.begin() + k);
                coll->keys.erase(coll->keys.begin() + k);
            } else {
                throw WasteError(std::string("'remove' works on lists (by position) and dictionaries (by key), not a ") +
                                 coll->typeName() + ".", s.line);
            }
            return Flow::Normal;
        }

        case SK::Choose: {   // choose <value> { when a, b { } otherwise { } }
            Value subject = eval(*s.value);
            for (const auto& c : s.cases)
                for (const auto& m : c.first)
                    if (subject.equals(eval(*m))) return execBlock(c.second);
            return execBlock(s.elseBody);
        }

        case SK::Insert: {   // insert <value> into $list [at N]
            Value v = eval(*s.value);
            long long pos = 0;
            if (!s.args.empty()) pos = toIndex(eval(*s.args[0]), s.line);
            Value* list = mutRef(*s.target);
            if (list->type != VT::List)
                throw WasteError(std::string("'insert' only works on lists, but this is a ") + list->typeName() + ".", s.line);
            long long n = static_cast<long long>(list->items.size());
            if (s.args.empty()) pos = n + 1;
            if (pos < 1 || pos > n + 1)
                throw WasteError("Position " + std::to_string(pos) + " is outside the list. The list has " + std::to_string(n) +
                                 " item(s), so you can insert at positions 1 to " + std::to_string(n + 1) + ".", s.line);
            list->items.insert(list->items.begin() + (pos - 1), std::move(v));
            return Flow::Normal;
        }

        case SK::Use: {   // use "file.wst";  -- runs that file once, in the global scope
            Value p = eval(*s.value);
            if (p.type != VT::String)
                throw WasteError("The file name after 'use' must be text, like: use \"helpers.wst\";", s.line);
            if (frames.size() > 1)
                throw WasteError("'use' can only be written at the top level of a program, not inside a function.", s.line);
            if (usedFiles.count(p.str)) return Flow::Normal;   // already loaded
            std::ifstream in(p.str, std::ios::binary);
            if (!in) throw WasteError("Could not read the file \"" + p.str + "\". Does it exist?", s.line);
            usedFiles.insert(p.str);
            std::stringstream ss;
            ss << in.rdbuf();
            std::string code = ss.str();
            if (code.size() >= 3 && code.compare(0, 3, "\xEF\xBB\xBF") == 0) code.erase(0, 3);   // UTF-8 BOM
            try {
                Parser parser(tokenize(code), code);
                std::vector<StmtP> prog = parser.parseProgram();
                run(prog);
            } catch (const WasteError& e) {
                // Line numbers inside the other file would be confusing next to the main file's source,
                // so say which file it was and report the 'use' line.
                std::string where = e.line > 0 ? " (line " + std::to_string(e.line) + ")" : "";
                throw WasteError("In \"" + p.str + "\"" + where + ": " + e.what(), s.line);
            }
            return Flow::Normal;
        }

        case SK::Global:
            if (frames.back() != &global)
                for (const auto& n : s.params) frames.back()->globals.insert(n);
            return Flow::Normal;

        case SK::Block:
            return execBlock(s.body);

        case SK::Window:
            registerWindow(sp);
            return Flow::Normal;

        case SK::OpenWindow:
            openWindow(eval(*s.value).toString(), s.line);
            return Flow::Normal;

        case SK::CloseWindow:
            closeWindow(eval(*s.value).toString());
            return Flow::Normal;
    }
    return Flow::Normal;
}

// ------------------------------------------------------------ tasks (v0.0.4)
//
// How it works, in one paragraph: resume() gives the "baton" to the task's thread and sleeps until the
// task hands it back (by yield() or by finishing). While the task has the baton, the interpreter's call
// stack (frames, depth ...) is swapped for the task's own, so the task's variables and half-finished
// function calls are exactly as it left them. Only one thread ever runs at a time.

static const int TASK_START_DEPTH = 800;   // tasks run on smaller thread stacks, so they get 200 nested calls, not 1000

Interpreter::~Interpreter() {
    // Tasks still paused when the program ends are unwound cleanly so their threads can finish.
    for (auto& tp : tasks) {
        Task& t = *tp;
        if (t.started && t.state == Task::Suspended) {
            t.cancel = true;
            try { switchToTask(t); } catch (...) {}
        }
    }
}

Value Interpreter::newTask(const std::string& fn, std::vector<Value> args, int line) {
    if (!functions.count(fn) && !builtins.count(fn))
        throw WasteError("There is no function called '" + fn + "' to make a task from.", line);
    auto t = std::make_shared<Task>();
    t->fn = fn;
    t->args = std::move(args);
    t->line = line;
    t->frames.push_back(&global);
    t->depth = TASK_START_DEPTH;
    tasks.push_back(t);
    return Value::TaskRef(static_cast<int>(tasks.size()));
}

Task& Interpreter::taskOf(const Value& v, const char* who, int line) {
    if (v.type != VT::Task)
        throw WasteError(std::string("'") + who + "' needs a task (made with new_task), but got a " + v.typeName() + ".", line);
    return *tasks[static_cast<size_t>(v.num) - 1];
}

void Interpreter::taskMain(Task& t) {
    {   // wait for the first baton
        std::unique_lock<std::mutex> lk(t.m);
        t.cv.wait(lk, [&t]() { return t.coTurn; });
    }
    try {
        if (!t.cancel) {
            Value r = callFunction(t.fn, t.args, t.line);
            t.result = r;
            t.transfer = r;
        }
        t.state = Task::Done;
    } catch (const TaskCancel&) {
        t.state = Task::Done;
    } catch (...) {
        t.error = std::current_exception();   // WasteError or quit(): re-raised in whoever resumed us
        t.state = Task::Failed;
    }
    std::unique_lock<std::mutex> lk(t.m);
    t.coTurn = false;
    t.cv.notify_all();
}

void Interpreter::switchToTask(Task& t) {
    // swap the interpreter's call state for the task's
    std::vector<Scope*> savedFrames = std::move(frames);
    int savedDepth = depth, savedLoops = loopDepth;
    Value savedRet = std::move(retVal);
    Task* prev = currentTask;
    frames = std::move(t.frames);
    depth = t.depth;
    loopDepth = t.loopDepth;
    currentTask = &t;

    bool failedToStart = false;
    try {
        std::unique_lock<std::mutex> lk(t.m);
        t.coTurn = true;
        if (!t.started) {
            t.th = std::thread([this, &t]() { taskMain(t); });
            t.started = true;
        }
        t.cv.notify_all();
        t.cv.wait(lk, [&t]() { return !t.coTurn; });
    } catch (const std::system_error&) {
        failedToStart = true;
        t.coTurn = false;
        t.state = Task::Failed;
    }

    // swap back
    t.frames = std::move(frames);
    t.depth = depth;
    t.loopDepth = loopDepth;
    frames = std::move(savedFrames);
    depth = savedDepth;
    loopDepth = savedLoops;
    retVal = std::move(savedRet);
    currentTask = prev;
    if ((t.state == Task::Done || t.state == Task::Failed) && t.th.joinable()) t.th.join();
    if (failedToStart) throw WasteError("This computer would not let wst start a task (threads are not available).", t.line);
}

Value Interpreter::resumeTask(Task& t, const Value& send, int line) {
    if (t.state == Task::Done) throw WasteError("This task has already finished, so it cannot be resumed.", line);
    if (t.state == Task::Failed) throw WasteError("This task stopped earlier because of an error, so it cannot be resumed.", line);
    if (t.state == Task::Running) throw WasteError("This task is already running (a task cannot resume itself, or the task that resumed it).", line);
    t.transfer = send;      // becomes the result of the yield() it is paused in (ignored the first time)
    t.state = Task::Running;
    switchToTask(t);
    if (t.error) {
        std::exception_ptr e = t.error;
        t.error = nullptr;
        std::rethrow_exception(e);
    }
    Value out = std::move(t.transfer);   // the yielded value, or the function's return value if it finished
    t.transfer = Value();
    return out;
}

Value Interpreter::yieldTask(const Value& v, int line) {
    Task* t = currentTask;
    if (!t) throw WasteError("'yield' can only be used inside a task. Make one with new_task(\"function_name\") and run it with resume().", line);
    t->transfer = v;
    t->state = Task::Suspended;
    std::unique_lock<std::mutex> lk(t->m);
    t->coTurn = false;
    t->cv.notify_all();
    t->cv.wait(lk, [t]() { return t->coTurn; });
    lk.unlock();
    if (t->cancel) throw TaskCancel{};
    Value in = std::move(t->transfer);
    t->transfer = Value();
    return in;
}

// Resumes a task until it finishes (or until `limit` values have been yielded; limit < 0 = no limit).
std::vector<Value> Interpreter::drainTask(Task& t, long long limit, int line) {
    std::vector<Value> out;
    while (t.state != Task::Done && (limit < 0 || static_cast<long long>(out.size()) < limit)) {
        Value v = resumeTask(t, Value(), line);
        if (t.state == Task::Done) break;
        out.push_back(v);
    }
    return out;
}

// ------------------------------------------------------------ program

void Interpreter::run(const std::vector<StmtP>& program) {
    // Functions and windows can be used before the line that defines them.
    for (const auto& s : program) {
        if (s->kind == SK::FuncDecl) defineFunction(s);
        else if (s->kind == SK::Window) registerWindow(s);
    }
    for (const auto& s : program) exec(s);
}

} // namespace wst
