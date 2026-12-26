#include "interpreter.hpp"

#include "lexer.hpp"
#include "parser.hpp"
#include "resolve.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>

namespace wst {

static const int MAX_DEPTH = 1000;

namespace {
// Room for the first few arguments of a call, so that calling a user function needs no allocation.
struct ArgBuf {
    static const size_t N = 4;
    alignas(Value) unsigned char raw[N * sizeof(Value)];
    size_t n = 0;
    Value* data() { return std::launder(reinterpret_cast<Value*>(raw)); }
    void push(Value&& v) { new (raw + n * sizeof(Value)) Value(std::move(v)); ++n; }
    ArgBuf() = default;
    ArgBuf(const ArgBuf&) = delete;
    ArgBuf& operator=(const ArgBuf&) = delete;
    ~ArgBuf() { for (size_t i = 0; i < n; ++i) data()[i].~Value(); }
};
}


Interpreter::Interpreter() {
    frames.push_back(&global);
    attemptId = names.id("$attempt");
    oldId = names.id("$old");
    newId = names.id("$new");
    registerBuiltins();
}

// ------------------------------------------------------------ variables

Value* Interpreter::findVar(int id) {
    Scope* cur = frames.back();
    if (cur != &global && !cur->isGlobalName(id)) {
        if (Value* p = cur->find(id)) return p;
    }
    return global.find(id);
}

Scope& Interpreter::scopeFor(int id) {
    Scope* cur = frames.back();
    return (cur == &global || cur->isGlobalName(id)) ? global : *cur;
}

Value& Interpreter::slotForAssign(int id) {
    Scope* cur = frames.back();
    if (cur == &global || cur->isGlobalName(id)) return global.slot(id);
    return cur->slot(id);
}

// A literal or a plain variable can be read right where it is, with no copy and no temporary.
// Gives null for any other kind of expression.
const Value* Interpreter::quick(const Expr& e) {
    if (e.kind == EK::Lit) return &e.lit;
    if (e.kind == EK::Var) {
        Value* p = findVar(vid(e));
        if (!p) throw WasteError("The variable " + e.name + " has not been given a value yet.", e.line);
        return p;
    }
    return nullptr;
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
        if (i < 1 || i > static_cast<long long>(base.items().size()))
            throw WasteError("Position " + std::to_string(i) + " is outside the list. The list has " +
                             std::to_string(base.items().size()) + " item(s), and positions start at 1.", line);
        return &base.items()[static_cast<size_t>(i - 1)];
    }
    if (base.type == VT::Dict) {
        std::string key = idx.toString();
        int k = base.dictIndex(key);
        if (k < 0) throw WasteError("The dictionary has no key called '" + key + "'.", line);
        return &base.items()[static_cast<size_t>(k)];
    }
    if (base.type == VT::String) {
        long long i = toIndex(idx, line);
        if (i < 1 || i > static_cast<long long>(base.str().size()))
            throw WasteError("Position " + std::to_string(i) + " is outside the text, which has " +
                             std::to_string(base.str().size()) + " character(s).", line);
        std::string ch(1, base.str()[static_cast<size_t>(i - 1)]);
        tmp = Value::Str(ch);
        return &tmp;
    }
    throw WasteError(std::string("Square brackets [ ] only work on lists, dictionaries and text, not on a ") +
                     base.typeName() + ".", line);
}

const Value* Interpreter::ref(const Expr& e, Value& tmp) {
    switch (e.kind) {
        case EK::Lit:
            return &e.lit;
        case EK::Var: {
            Value* p = findVar(vid(e));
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
            return &base->items()[static_cast<size_t>(k)];
        }
        default:
            tmp = eval(e);
            return &tmp;
    }
}

Value* Interpreter::mutRef(const Expr& e) {
    switch (e.kind) {
        case EK::Var: {
            Value* p = findVar(vid(e));
            if (!p) throw WasteError("The variable " + e.name + " has not been given a value yet.", e.line);
            return p;
        }
        case EK::Index: {
            Value idx = eval(*e.b);
            Value* base = mutRef(*e.a);
            if (base->type == VT::List) {
                long long i = toIndex(idx, e.line);
                long long n = static_cast<long long>(base->items().size());
                if (i == n + 1) base->itemsw().push_back(Value());   // assigning just past the end appends
                else if (i < 1 || i > n)
                    throw WasteError("Position " + std::to_string(i) + " is outside the list. The list has " +
                                     std::to_string(n) + " item(s), and positions start at 1.", e.line);
                return &base->itemsw()[static_cast<size_t>(i - 1)];
            }
            if (base->type == VT::Dict) {
                std::string key = idx.toString();
                int k = base->dictIndex(key);
                if (k < 0) k = base->dictAdd(key, Value());
                return &base->itemsw()[static_cast<size_t>(k)];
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
            if (k < 0) k = base->dictAdd(e.name, Value());
            return &base->itemsw()[static_cast<size_t>(k)];
        }
        default:
            throw WasteError("That cannot be changed.", e.line);
    }
}

// ------------------------------------------------------------ operators

Value Interpreter::binaryOp(const std::string& op, const Value& l, const Value& r, int line) {
    Op o = opFromText(op);
    if (o == Op::None || o == Op::And || o == Op::Or || o == Op::Not) throw WasteError("Unknown operator '" + op + "'.", line);
    return binaryOp(o, l, r, line);
}

Value Interpreter::binaryOp(Op op, const Value& l, const Value& r, int line) {
    // Numbers on both sides are by far the most common case: no text, no type names, nothing to build.
    if (l.type == VT::Number && r.type == VT::Number) {
        switch (op) {
            case Op::Add: return Value::Num(l.num + r.num);
            case Op::Sub: return Value::Num(l.num - r.num);
            case Op::Mul: return Value::Num(l.num * r.num);
            case Op::Div:
                if (r.num == 0) throw WasteError("You cannot divide by zero.", line);
                return Value::Num(l.num / r.num);
            case Op::Mod:
                if (r.num == 0) throw WasteError("You cannot use % with zero (division by zero).", line);
                return Value::Num(std::fmod(l.num, r.num));
            case Op::Pow: return Value::Num(std::pow(l.num, r.num));
            case Op::Eq:  return Value::Bool(l.num == r.num);
            case Op::Ne:  return Value::Bool(l.num != r.num);
            case Op::Lt:  return Value::Bool(l.num < r.num);
            case Op::Gt:  return Value::Bool(l.num > r.num);
            case Op::Le:  return Value::Bool(!(l.num > r.num));   // (as it always was: not-a-number is neither less nor greater)
            case Op::Ge:  return Value::Bool(!(l.num < r.num));
            default: break;
        }
    }

    switch (op) {
        case Op::Eq: return Value::Bool(l.equals(r));
        case Op::Ne: return Value::Bool(!l.equals(r));

        case Op::Lt: case Op::Gt: case Op::Le: case Op::Ge: {
            int cmp;
            if (l.type == VT::Number && r.type == VT::Number) cmp = l.num < r.num ? -1 : (l.num > r.num ? 1 : 0);
            else if (l.type == VT::String && r.type == VT::String) cmp = l.str() < r.str() ? -1 : (l.str() > r.str() ? 1 : 0);
            else throw WasteError(std::string("Cannot compare a ") + l.typeName() + " with a " + r.typeName() +
                                  " using '" + opText(op) + "'. Both sides must be numbers, or both must be text.", line);
            if (op == Op::Lt) return Value::Bool(cmp < 0);
            if (op == Op::Gt) return Value::Bool(cmp > 0);
            if (op == Op::Le) return Value::Bool(cmp <= 0);
            return Value::Bool(cmp >= 0);
        }

        case Op::Add: {
            if (l.type == VT::String || r.type == VT::String) {
                std::string out = l.type == VT::String ? l.str() : l.toString();
                if (r.type == VT::String) out += r.str(); else out += r.toString();
                return Value::Str(std::move(out));
            }
            if (l.type == VT::List && r.type == VT::List) {
                Value out = l;
                std::vector<Value>& dest = out.itemsw();
                dest.insert(dest.end(), r.items().begin(), r.items().end());
                return out;
            }
            throw WasteError(std::string("Cannot add a ") + l.typeName() + " and a " + r.typeName() +
                             ". '+' joins text, adds numbers, or joins two lists.", line);
        }

        case Op::Mul:
            if (l.type == VT::String && r.type == VT::Number) {
                if (r.num < 0 || std::floor(r.num) != r.num || r.num * static_cast<double>(l.str().size()) > 100000000.0)
                    throw WasteError("Text can only be repeated a whole, non-negative number of times (and not absurdly many).", line);
                std::string out;
                for (long long i = 0; i < static_cast<long long>(r.num); ++i) out += l.str();
                return Value::Str(out);
            }
            [[fallthrough]];
        case Op::Sub: case Op::Div: case Op::Mod: case Op::Pow:
            // (two numbers were handled above, so anything that gets here has the wrong kinds of value)
            throw WasteError(std::string("'") + opText(op) + "' needs two numbers, but got a " + l.typeName() + " and a " +
                             r.typeName() + ".", line);

        default:
            break;
    }
    throw WasteError(std::string("Unknown operator '") + opText(op) + "'.", line);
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
            for (const auto& it : e.items) out.itemsw().push_back(eval(*it));
            return out;
        }

        case EK::DictLit: {
            Value out = Value::Dict();
            for (size_t i = 0; i < e.items.size(); ++i) out.dictSet(e.keys[i], eval(*e.items[i]));
            return out;
        }

        case EK::Unary: {
            Value v = eval(*e.a);
            if ((e.opc != Op::None ? e.opc : (e.op == "-" ? Op::Neg : Op::Not)) == Op::Neg) {
                if (v.type != VT::Number)
                    throw WasteError(std::string("A minus sign needs a number, but got a ") + v.typeName() + ".", e.line);
                return Value::Num(-v.num);
            }
            if (v.type != VT::Bool)
                throw WasteError(std::string("'not' needs true or false, but got a ") + v.typeName() + ".", e.line);
            return Value::Bool(!v.b);
        }

        case EK::Binary: {
            Op op = e.opc != Op::None ? e.opc : opFromText(e.op);
            if (op == Op::And || op == Op::Or) {
                Value l = eval(*e.a);
                if (l.type != VT::Bool)
                    throw WasteError("'" + e.op + "' needs true/false values, but the left side is a " + l.typeName() + ".", e.line);
                if (op == Op::And && !l.b) return Value::Bool(false);
                if (op == Op::Or && l.b) return Value::Bool(true);
                Value r = eval(*e.b);
                if (r.type != VT::Bool)
                    throw WasteError("'" + e.op + "' needs true/false values, but the right side is a " + r.typeName() + ".", e.line);
                return Value::Bool(r.b);
            }
            // The left value must be the one from BEFORE the right side runs. When the right side cannot change
            // anything (no function calls in it), both sides can simply be read where they are, without copies.
            if (const Value* l = quick(*e.a)) {
                if (const Value* r = quick(*e.b)) return binaryOp(op, *l, *r, e.line);
                if (e.b->pure) {
                    Value rt;
                    const Value* r = ref(*e.b, rt);
                    return binaryOp(op, *l, *r, e.line);
                }
                Value lcopy = *l;
                Value r = eval(*e.b);
                return binaryOp(op, lcopy, r, e.line);
            }
            if (e.b->pure) {
                Value lt, rt;
                const Value* l = ref(*e.a, lt);
                const Value* r = ref(*e.b, rt);
                return binaryOp(op, *l, *r, e.line);
            }
            Value l = eval(*e.a);
            Value r = eval(*e.b);
            return binaryOp(op, l, r, e.line);
        }

        case EK::Call: {
            if (e.fast != Fast::None && !(fastShadowed & (1u << static_cast<unsigned>(e.fast)))) return evalFastCall(e);
            // The function is looked up after the arguments are worked out (as it always was), but the answer is
            // remembered with the call, and only looked up again when some function has been defined since.
            if (e.items.size() <= ArgBuf::N) {
                ArgBuf buf;
                for (const auto& a : e.items) buf.push(eval(*a));
                if (e.cacheVersion != functionsVersion) resolveCall(e);
                if (e.userFn) return callUser(*e.userFn, buf.data(), buf.n, e.line);
                std::vector<Value> args;
                args.reserve(buf.n);
                for (size_t i = 0; i < buf.n; ++i) args.push_back(std::move(buf.data()[i]));
                if (e.builtinFn) return callBuiltin(e.name, *static_cast<const Builtin*>(e.builtinFn), args, e.line);
                throw WasteError("There is no function called '" + e.name + "'. (Check the spelling, or define it with: function " + e.name + " ... { })", e.line);
            }
            std::vector<Value> args;
            args.reserve(e.items.size());
            for (const auto& a : e.items) args.push_back(eval(*a));
            if (e.cacheVersion != functionsVersion) resolveCall(e);
            if (e.userFn) return callUser(*e.userFn, args.data(), args.size(), e.line);
            if (e.builtinFn) return callBuiltin(e.name, *static_cast<const Builtin*>(e.builtinFn), args, e.line);
            throw WasteError("There is no function called '" + e.name + "'. (Check the spelling, or define it with: function " + e.name + " ... { })", e.line);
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
                Scope& sc; int name; bool had = false; Value old;
                Restore(Scope& s, int n) : sc(s), name(n) {
                    if (Value* p = sc.find(n)) { had = true; old = *p; }
                }
                ~Restore() { if (had) sc.slot(name) = old; else sc.erase(name); }
            };
            Value snap;                  // a list being looped over is shared, not copied: the loop keeps this one reference, and
            std::vector<Value> seq;      // if the body changes the variable, it gets its own copy. (Dictionary keys, text and tasks go here.)
            bool counting = e.op == "count";
            Counter c{0, 0, 1};
            if (counting) {
                c = makeCounter(*this, e.items[1].get(), e.items[2].get(), e.items.size() > 3 ? e.items[3].get() : nullptr, e.line);
            } else {
                Value tmp;
                const Value* cp = ref(*e.a, tmp);   // read in place: the list is copied once (below), not twice
                const Value& coll = *cp;
                if (coll.type == VT::List) { if (cp == &tmp) snap = std::move(tmp); else snap = *cp; }
                else if (coll.type == VT::Dict) for (const auto& k : coll.keys()) seq.push_back(Value::Str(k));
                else if (coll.type == VT::String) for (char ch : coll.str()) seq.push_back(Value::Str(std::string(1, ch)));
                else if (coll.type == VT::Task) seq = drainTask(taskOf(coll, "for each", e.line), -1, e.line);
                else throw WasteError(std::string("'for each' needs a list (or dictionary, text or task), but got a ") +
                                      coll.typeName() + ".", e.line);
            }
            int loopVar = vid(e);
            Restore guard(scopeFor(loopVar), loopVar);
            Value out = Value::List();
            auto visit = [&](const Value& item) {
                slotForAssign(loopVar) = item;
                if (e.b && !condition(e.b, "where", e.line)) return;
                out.itemsw().push_back(eval(*e.items[0]));
            };
            if (counting) for (long long i = c.from; c.more(i); i += c.step) visit(Value::Num(static_cast<double>(i)));
            else {
                const std::vector<Value>& source = snap.type == VT::List ? snap.items() : seq;
                for (size_t i = 0; i < source.size(); ++i) visit(source[i]);
            }
            return out;
        }

        case EK::ReadFile: {
            Value path = eval(*e.a);
            if (path.type != VT::String)
                throw WasteError("The file name after 'read file' must be text, like read file \"notes.txt\".", e.line);
            std::ifstream in(path.str(), std::ios::binary);
            if (!in) throw WasteError("Could not read the file \"" + path.str() + "\". Does it exist?", e.line);
            std::stringstream ss;
            ss << in.rdbuf();
            return Value::Str(ss.str());
        }
    }
    return Value();
}

// ------------------------------------------------------------ hot library calls

// length(), contains(), first() ... read their first argument without copying it. (For a big list or dictionary the
// copy used to cost far more than the call itself.) The argument is only read in place when the other arguments
// cannot change it; otherwise it is copied first, exactly as before. The rules and error messages are the library's own
// (libLength and friends in builtins.cpp), so the result is always what the normal call would have given.
Value Interpreter::evalFastCall(const Expr& e) {
    bool inPlace = true;
    for (size_t i = 1; i < e.items.size(); ++i)
        if (!e.items[i]->pure) { inPlace = false; break; }
    Value tmp;
    const Value* c;
    if (inPlace) c = ref(*e.items[0], tmp);
    else { tmp = eval(*e.items[0]); c = &tmp; }
    switch (e.fast) {
        case Fast::Length:   return libLength(*c, e.line);
        case Fast::IsEmpty:  return libIsEmpty(*c, e.line);
        case Fast::First:    return libFirst(*c, e.line);
        case Fast::Last:     return libLast(*c, e.line);
        case Fast::Contains: { Value x = eval(*e.items[1]); return libContains(*c, x, e.line); }
        case Fast::Count:    { Value x = eval(*e.items[1]); return libCount(*c, x, e.line); }
        case Fast::Find:     { Value x = eval(*e.items[1]); return libFind(*c, x, e.line); }
        case Fast::GetOr:    { Value k = eval(*e.items[1]); Value f = eval(*e.items[2]); return libGetOr(*c, k, f, e.line); }
        default: break;
    }
    return Value();
}

// ------------------------------------------------------------ functions

void Interpreter::defineFunction(const StmtP& s) {
    if (builtins.count(s->name) && legacyBuiltins.count(s->name))
        throw WasteError("'" + s->name + "' is a built-in function and cannot be redefined. Please pick another name.", s->line);
    functions[s->name] = s;
    ++functionsVersion;   // every call site that remembered where its function was must look again
    Fast f = fastFromName(s->name);   // a program's own function with a hot library name wins, as it always did
    if (f != Fast::None) fastShadowed |= 1u << static_cast<unsigned>(f);
}

void Interpreter::resolveCall(const Expr& e) {
    auto uf = functions.find(e.name);
    e.userFn = uf != functions.end() ? uf->second.get() : nullptr;
    e.builtinFn = nullptr;
    if (!e.userFn) {
        auto bf = builtins.find(e.name);
        if (bf != builtins.end()) e.builtinFn = &bf->second;
    }
    e.cacheVersion = functionsVersion;
}

Value Interpreter::callBuiltin(const std::string& name, const Builtin& b, std::vector<Value>& args, int line) {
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

Value Interpreter::callFunction(const std::string& name, std::vector<Value>& args, int line) {
    auto uf = functions.find(name);
    if (uf != functions.end()) return callUser(*uf->second, args, line);

    auto bf = builtins.find(name);
    if (bf != builtins.end()) return callBuiltin(name, bf->second, args, line);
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
    return callUser(fn, args.data(), args.size(), line);
}

// "args" are handed over: the values are moved into the new function's variables (callers never reuse them).
Value Interpreter::callUser(const Stmt& fn, Value* args, size_t nargs, int line) {
    // Parameters with a default value (v0.0.2) may be left out; without defaults this is the old exact-count check.
    size_t maxArgs = fn.params.size(), minArgs = maxArgs;
    while (minArgs > 0 && minArgs - 1 < fn.defaults.size() && fn.defaults[minArgs - 1]) --minArgs;
    if (nargs < minArgs || nargs > maxArgs)
        throw WasteError("The function '" + fn.name + "' needs " +
                         (minArgs == maxArgs ? std::to_string(maxArgs) : std::to_string(minArgs) + " to " + std::to_string(maxArgs)) +
                         " argument(s), but got " + std::to_string(nargs) + ".", line);
    if (depth >= MAX_DEPTH)
        throw WasteError("Functions are nested more than " + std::to_string(MAX_DEPTH) +
                         " levels deep. Is a function calling itself forever?", line);

    auto pid = [&](size_t i) { return i < fn.pids.size() ? fn.pids[i] : names.id(fn.params[i]); };
    Scope local;
    for (size_t i = 0; i < nargs; ++i) local.slot(pid(i)) = std::move(args[i]);   // (callers never reuse the argument list)

    CallGuard guard(*this);
    frames.push_back(&local);
    ++depth;
    loopDepth = 0;
    // Fill in defaults inside the new frame, so a default may use earlier parameters.
    for (size_t i = nargs; i < fn.params.size(); ++i) local.slot(pid(i)) = eval(*fn.defaults[i]);
    Flow f = execBlock(fn.body);
    if (f == Flow::Return) return std::move(retVal);   // (retVal is always given a new value before it is read again)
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

// (written as a separate function only so the statement can be followed by a check for watchers; it is inlined back)
__attribute__((always_inline)) inline Flow Interpreter::execAssign(const Stmt& s) {
        Value v = eval(*s.value);
        if (s.op == "=") {
            if (s.target->kind == EK::Var) slotForAssign(vid(*s.target)) = std::move(v);
            else *mutRef(*s.target) = std::move(v);
        } else {
            Op op = s.opc != Op::None ? s.opc : opFromText(s.op.substr(0, 1));
            Value* slot = mutRef(*s.target);
            // The common cases change the variable right where it is: no copy of the old value, and a text or
            // list that grows is extended instead of being rebuilt.
            if (op == Op::Add) {
                if (slot->type == VT::Number && v.type == VT::Number) { slot->num += v.num; return Flow::Normal; }
                if (slot->type == VT::String) {
                    if (v.type == VT::String) slot->strw() += v.str(); else slot->strw() += v.toString();
                    return Flow::Normal;
                }
                if (slot->type == VT::List && v.type == VT::List) {
                    std::vector<Value>& dest = slot->itemsw();
                    dest.insert(dest.end(), v.items().begin(), v.items().end());
                    return Flow::Normal;
                }
            } else if (slot->type == VT::Number && v.type == VT::Number) {
                if (op == Op::Sub) { slot->num -= v.num; return Flow::Normal; }
                if (op == Op::Mul) { slot->num *= v.num; return Flow::Normal; }
            }
            Value result = binaryOp(op, *slot, v, s.line);   // (if this throws, the variable is left as it was)
            *slot = std::move(result);
        }
        return Flow::Normal;
    
}

Flow Interpreter::exec(const StmtP& sp) {
    const Stmt& s = *sp;
    switch (s.kind) {
        case SK::Assign: {
            if (__builtin_expect(hooked, 0)) txBeforeTarget(*s.target, s.op == "=");
            Flow f = execAssign(s);
            if (__builtin_expect(hooked, 0)) writeToTarget(*s.target, s.line);
            return f;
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
            const int loopVar = s.vid >= 0 ? s.vid : names.id(s.name);
            auto oneRound = [&](Value& item) -> int {
                if (__builtin_expect(hooked, 0)) txBeforeVar(loopVar);
                slotForAssign(loopVar) = std::move(item);
                if (__builtin_expect(hooked, 0)) writeToVar(loopVar, s.line);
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
                    Value item = Value::Num(static_cast<double>(i));
                    int r = oneRound(item);
                    if (r == 1) break;
                    if (r == 2) return Flow::Return;
                }
                return Flow::Normal;
            }
            Value tmp;
            const Value* cp = ref(*s.value, tmp);   // read in place: the list is copied once (below), not twice
            const Value& coll = *cp;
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
            Value snap;              // a list being looped over is shared, not copied: the loop keeps this one reference, and
            std::vector<Value> seq;  // if the body changes the variable, it gets its own copy. (Dictionary keys and text go here.)
            if (coll.type == VT::List) { if (cp == &tmp) snap = std::move(tmp); else snap = *cp; }
            else if (coll.type == VT::Dict) for (const auto& k : coll.keys()) seq.push_back(Value::Str(k));
            else if (coll.type == VT::String) for (char c : coll.str()) seq.push_back(Value::Str(std::string(1, c)));
            else throw WasteError(std::string("'for each' needs a list (or dictionary, or text), but got a ") +
                                  coll.typeName() + ".", s.line);
            const std::vector<Value>& source = snap.type == VT::List ? snap.items() : seq;
            LoopScope ls(loopDepth);
            for (size_t i = 0; i < source.size(); ++i) {
                Value item = source[i];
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
                const int errVar = s.vid >= 0 ? s.vid : names.id(s.name);
                if (__builtin_expect(hooked, 0)) txBeforeVar(errVar);
                slotForAssign(errVar) = Value::Str(err.what());
                if (__builtin_expect(hooked, 0)) writeToVar(errVar, s.line);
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
            if (__builtin_expect(journaling, 0)) txBackupFile(path.str(), s.line);
            std::ofstream out(path.str(), s.flag ? (std::ios::out | std::ios::app) : std::ios::out);
            if (!out) throw WasteError("Could not open the file \"" + path.str() + "\" for writing.", s.line);
            out << content.toString();
            return Flow::Normal;
        }

        case SK::AddTo: {
            if (__builtin_expect(hooked, 0)) txBeforeTarget(*s.target, false);
            Value v = eval(*s.value);
            Value* list = mutRef(*s.target);
            if (list->type != VT::List)
                throw WasteError(std::string("'add' only works on lists, but this is a ") + list->typeName() + ".", s.line);
            list->itemsw().push_back(std::move(v));
            if (__builtin_expect(hooked, 0)) writeToTarget(*s.target, s.line);
            return Flow::Normal;
        }

        case SK::RemoveFrom: {
            if (__builtin_expect(hooked, 0)) txBeforeTarget(*s.target, false);
            Value v = eval(*s.value);
            Value* coll = mutRef(*s.target);
            if (coll->type == VT::List) {
                long long i = toIndex(v, s.line);
                long long n = static_cast<long long>(coll->items().size());
                if (i < 1 || i > n)
                    throw WasteError("Position " + std::to_string(i) + " is outside the list. The list has " +
                                     std::to_string(n) + " item(s), and positions start at 1.", s.line);
                std::vector<Value>& vec = coll->itemsw();
                vec.erase(vec.begin() + (i - 1));
            } else if (coll->type == VT::Dict) {
                std::string key = v.toString();
                int k = coll->dictIndex(key);
                if (k < 0) throw WasteError("The dictionary has no key called '" + key + "'.", s.line);
                coll->dictErase(static_cast<size_t>(k));
            } else {
                throw WasteError(std::string("'remove' works on lists (by position) and dictionaries (by key), not a ") +
                                 coll->typeName() + ".", s.line);
            }
            if (__builtin_expect(hooked, 0)) writeToTarget(*s.target, s.line);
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
            if (__builtin_expect(hooked, 0)) txBeforeTarget(*s.target, false);
            Value v = eval(*s.value);
            long long pos = 0;
            if (!s.args.empty()) pos = toIndex(eval(*s.args[0]), s.line);
            Value* list = mutRef(*s.target);
            if (list->type != VT::List)
                throw WasteError(std::string("'insert' only works on lists, but this is a ") + list->typeName() + ".", s.line);
            long long n = static_cast<long long>(list->items().size());
            if (s.args.empty()) pos = n + 1;
            if (pos < 1 || pos > n + 1)
                throw WasteError("Position " + std::to_string(pos) + " is outside the list. The list has " + std::to_string(n) +
                                 " item(s), so you can insert at positions 1 to " + std::to_string(n + 1) + ".", s.line);
            std::vector<Value>& dest = list->itemsw();
            dest.insert(dest.begin() + (pos - 1), std::move(v));
            if (__builtin_expect(hooked, 0)) writeToTarget(*s.target, s.line);
            return Flow::Normal;
        }

        case SK::Use: {   // use "file.wst";  -- runs that file once, in the global scope
            Value p = eval(*s.value);
            if (p.type != VT::String)
                throw WasteError("The file name after 'use' must be text, like: use \"helpers.wst\";", s.line);
            if (frames.size() > 1)
                throw WasteError("'use' can only be written at the top level of a program, not inside a function.", s.line);
            if (usedFiles.count(p.str())) return Flow::Normal;   // already loaded
            std::ifstream in(p.str(), std::ios::binary);
            if (!in) throw WasteError("Could not read the file \"" + p.str() + "\". Does it exist?", s.line);
            usedFiles.insert(p.str());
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
                throw WasteError("In \"" + p.str() + "\"" + where + ": " + e.what(), s.line);
            }
            return Flow::Normal;
        }

        case SK::Swap: {   // swap $a, $b;  -- both values are read first, then each is written into the other place
            if (__builtin_expect(hooked, 0)) { txBeforeTarget(*s.target, false); txBeforeTarget(*s.value, false); }
            Value first = eval(*s.target);
            Value second = eval(*s.value);
            *mutRef(*s.target) = std::move(second);
            *mutRef(*s.value) = std::move(first);
            if (__builtin_expect(hooked, 0)) { writeToTarget(*s.target, s.line); writeToTarget(*s.value, s.line); }
            return Flow::Normal;
        }

        case SK::Assert: {   // assert <test> [, "message"];
            if (condition(s.cond, "assert", s.line)) return Flow::Normal;
            std::string msg = s.value ? eval(*s.value).toString() : "";
            if (msg.empty()) throw WasteError("Assertion failed: " + s.name, s.line);
            throw WasteError("Assertion failed: " + msg + " (the test was: " + s.name + ")", s.line);
        }

        case SK::Retry: {   // retry N times { ... }  -- $attempt holds 1, 2, 3 ... inside the block
            Value c = eval(*s.cond);
            if (c.type != VT::Number || std::floor(c.num) != c.num || c.num < 1)
                throw WasteError("'retry' needs a whole number of attempts (1 or more), but got " + c.repr() + ".", s.line);
            long long attempts = static_cast<long long>(c.num);
            size_t savedFrames = frames.size();
            int savedDepth = depth, savedLoops = loopDepth;
            for (long long n = 1;; ++n) {
                if (__builtin_expect(hooked, 0)) txBeforeVar(attemptId);
                slotForAssign(attemptId) = Value::Num(static_cast<double>(n));
                if (__builtin_expect(hooked, 0)) writeToVar(attemptId, s.line);
                try {
                    return execBlock(s.body);
                } catch (const WasteError&) {
                    frames.resize(savedFrames);
                    depth = savedDepth;
                    loopDepth = savedLoops;
                    if (n >= attempts) throw;   // out of attempts: the last error goes on its way
                }
            }
        }

        case SK::Transaction:
            return execTransaction(s);

        case SK::AbortTx:
            if (txStack.empty()) throw WasteError("There is no transaction to abort. 'abort transaction;' must be used inside a transaction { ... } block.", s.line);
            throw TxAbort{};

        case SK::Undo:
            undoLastTransaction(s.line);
            return Flow::Normal;

        case SK::When:
            registerWatcher(sp);
            return Flow::Normal;

        case SK::StopWatching:
            stopWatching(s);
            return Flow::Normal;

        case SK::Global:
            if (frames.back() != &global)
                for (size_t i = 0; i < s.params.size(); ++i)
                    frames.back()->declareGlobal(i < s.pids.size() ? s.pids[i] : names.id(s.params[i]));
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

// ------------------------------------------------------------ observable values (v0.0.6)
//
//   when $health changes { ... }
//
// registers a watcher on a GLOBAL variable (or on a path of keys inside it, like $player.health). After any statement that
// changes it, the block runs with $old and $new set. The rules:
//   * Only a real change counts: giving a variable a value equal to the one it has wakes nobody.
//   * The block runs right after the statement that made the change has finished.
//   * A block never wakes itself: changes it makes to what it watches are noted, but do not run it again.
//   * Blocks woken by other blocks are queued, not nested, and run in the order the values changed. One change may cause
//     at most MAX_WATCHER_RUNS block runs in a row; after that it is an error (two blocks probably keep changing each
//     other's variable).
//   * An error inside a block stops the statement that caused the change, so it can be caught around that statement.
// A watcher sees assignments (= += ... increase decrease), add, remove, insert, swap, and the stepping of a for each
// loop variable (also the variable of catch, and $attempt). A local variable with the same name is a different variable.

static const int MAX_WATCHER_RUNS = 1000;

static std::string watchKey(const Expr& e) {
    return e.kind == EK::Member ? watchKey(*e.a) + "." + e.name : e.name;
}

const Value* Interpreter::globalPath(const Expr& path) {
    if (path.kind == EK::Var) return global.find(vid(path));
    const Value* base = globalPath(*path.a);
    if (!base || base->type != VT::Dict) return nullptr;
    int k = base->dictIndex(path.name);
    return k < 0 ? nullptr : &base->items()[static_cast<size_t>(k)];
}

void Interpreter::registerWatcher(const StmtP& sp) {
    const Stmt& s = *sp;
    const Expr* r = s.target.get();
    while (r->kind == EK::Member) r = r->a.get();
    const int root = vid(*r);
    const Value* np = globalPath(*s.target);
    for (const auto& w : watchers)
        if (w->stmt == sp) { w->last = np ? *np : Value(); return; }   // the same 'when' reached again: only the baseline moves
    auto w = std::make_shared<Watcher>();
    w->stmt = sp;
    w->path = s.target;
    w->key = watchKey(*s.target);
    w->root = root;
    w->last = np ? *np : Value();   // the baseline: what the variable holds right now (nothing, if it does not exist yet)
    w->line = s.line;
    watchers.push_back(w);
    if (static_cast<size_t>(root) >= watchedRoots.size()) watchedRoots.resize(static_cast<size_t>(root) + 1, 0);
    watchedRoots[static_cast<size_t>(root)] = 1;
    watching = true;
    updateHooks();
}

void Interpreter::stopWatching(const Stmt& s) {
    const std::string key = watchKey(*s.target);
    for (const auto& w : watchers) if (w->key == key) w->dead = true;
    watchers.erase(std::remove_if(watchers.begin(), watchers.end(), [](const std::shared_ptr<Watcher>& w) { return w->dead; }), watchers.end());
    watching = !watchers.empty();
    updateHooks();
}

__attribute__((noinline, cold)) void Interpreter::writeToTarget(const Expr& target, int line) {
    const Expr* t = &target;
    while (t->kind == EK::Index || t->kind == EK::Member) t = t->a.get();
    if (t->kind == EK::Var) writeToVar(vid(*t), line);
}

__attribute__((noinline, cold)) void Interpreter::writeToVar(int id, int line) {
    if (static_cast<size_t>(id) >= watchedRoots.size() || !watchedRoots[static_cast<size_t>(id)]) return;
    Value* p = findVar(id);
    if (!p || p != global.find(id)) return;   // a local variable of the same name is not the one being watched
    notifyGlobalChange(id, line);
}

void Interpreter::notifyGlobalChange(int id, int line) {
    if (static_cast<size_t>(id) >= watchedRoots.size() || !watchedRoots[static_cast<size_t>(id)]) return;
    static const Value nothing;
    for (const auto& w : watchers) {
        if (w->root != id) continue;
        const Value* np = globalPath(*w->path);
        const Value& now = np ? *np : nothing;
        if (now.sameAs(w->last) || now.equals(w->last)) continue;
        if (!w->running && !w->queued) {
            w->pendingOld = w->last;   // (a second change before the block runs keeps the first old value)
            w->queued = true;
            watchQueue.push_back(w);
        }
        w->last = now;   // (while its own block runs, a watcher only keeps track of the new value)
    }
    drainWatchers(line);
}

void Interpreter::drainWatchers(int line) {
    if (drainingWatchers || watchQueue.empty()) return;
    struct Done {   // however this ends, the next change starts with a clean slate
        Interpreter& in;
        ~Done() {
            in.drainingWatchers = false;
            for (const auto& w : in.watchQueue) w->queued = false;
            in.watchQueue.clear();
        }
    } done{*this};
    drainingWatchers = true;
    int runs = 0;
    while (!watchQueue.empty()) {
        std::shared_ptr<Watcher> w = watchQueue.front();
        watchQueue.pop_front();
        w->queued = false;
        if (w->dead) continue;
        if (++runs > MAX_WATCHER_RUNS)
            throw WasteError("Watchers keep waking each other: more than " + std::to_string(MAX_WATCHER_RUNS) +
                             " 'when' blocks have run because of one change. A 'when' block probably changes something that "
                             "another one watches, and back again.", line);
        const Value* np = globalPath(*w->path);
        // The block runs at the top level, like the handlers of a window: $x = 1; there changes the global $x. $old and
        // $new are ordinary globals for as long as it runs (whatever the program had in them is put back afterwards).
        if (depth >= MAX_DEPTH)
            throw WasteError("Functions are nested more than " + std::to_string(MAX_DEPTH) + " levels deep. Is a function calling itself forever?", line);
        struct Running { Watcher& w; explicit Running(Watcher& x) : w(x) { w.running = true; } ~Running() { w.running = false; } } running(*w);
        struct Borrowed {
            Scope& sc; int id; bool had = false; Value saved;
            Borrowed(Scope& s, int i, Value v) : sc(s), id(i) {
                if (Value* p = sc.find(id)) { had = true; saved = *p; }
                sc.slot(id) = std::move(v);
            }
            ~Borrowed() { if (had) sc.slot(id) = std::move(saved); else sc.erase(id); }
        };
        Borrowed borrowOld(global, oldId, std::move(w->pendingOld));
        Borrowed borrowNew(global, newId, np ? *np : Value());
        CallGuard guard(*this);
        frames.push_back(&global);
        ++depth;
        loopDepth = 0;
        execBlock(w->stmt->body);
    }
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
    t.txAtResume = txStack.size();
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
    if (txStack.size() != t->txAtResume)
        throw WasteError("'yield' cannot be used inside a transaction, because the transaction would have to stay open while other code runs.", line);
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
    prepare(program, names);   // v0.0.6 stage 1 and 2: one walk over the program that fills in the notes used to run it faster
    // Functions and windows can be used before the line that defines them.
    for (const auto& s : program) {
        if (s->kind == SK::FuncDecl) defineFunction(s);
        else if (s->kind == SK::Window) registerWindow(s);
    }
    for (const auto& s : program) exec(s);
}

} // namespace wst
