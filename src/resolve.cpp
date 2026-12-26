// waste (wst) - program preparation (see resolve.hpp).
#include "resolve.hpp"

namespace wst {

Op opFromText(const std::string& t) {
    if (t == "+") return Op::Add;
    if (t == "-") return Op::Sub;
    if (t == "*") return Op::Mul;
    if (t == "/") return Op::Div;
    if (t == "%") return Op::Mod;
    if (t == "^") return Op::Pow;
    if (t == "==") return Op::Eq;
    if (t == "!=") return Op::Ne;
    if (t == "<") return Op::Lt;
    if (t == ">") return Op::Gt;
    if (t == "<=") return Op::Le;
    if (t == ">=") return Op::Ge;
    if (t == "and") return Op::And;
    if (t == "or") return Op::Or;
    if (t == "not") return Op::Not;
    return Op::None;
}

const char* opText(Op op) {
    switch (op) {
        case Op::Add: return "+";
        case Op::Sub: return "-";
        case Op::Mul: return "*";
        case Op::Div: return "/";
        case Op::Mod: return "%";
        case Op::Pow: return "^";
        case Op::Eq:  return "==";
        case Op::Ne:  return "!=";
        case Op::Lt:  return "<";
        case Op::Gt:  return ">";
        case Op::Le:  return "<=";
        case Op::Ge:  return ">=";
        case Op::And: return "and";
        case Op::Or:  return "or";
        case Op::Not: return "not";
        case Op::Neg: return "-";
        default:      return "?";
    }
}

Fast fastFromName(const std::string& n) {
    if (n == "length")   return Fast::Length;
    if (n == "is_empty") return Fast::IsEmpty;
    if (n == "contains") return Fast::Contains;
    if (n == "first")    return Fast::First;
    if (n == "last")     return Fast::Last;
    if (n == "count")    return Fast::Count;
    if (n == "find")     return Fast::Find;
    if (n == "get_or")   return Fast::GetOr;
    return Fast::None;
}

namespace {

size_t fastArgs(Fast f) {
    switch (f) {
        case Fast::Length: case Fast::IsEmpty: case Fast::First: case Fast::Last: return 1;
        case Fast::Contains: case Fast::Count: case Fast::Find: return 2;
        case Fast::GetOr: return 3;
        default: return 0;
    }
}

struct Preparer {
    NameTable& names;
    explicit Preparer(NameTable& n) : names(n) {}

    // Returns true when evaluating the expression can never change a variable.
    bool expr(const ExprP& ep) {
        if (!ep) return true;
        Expr& e = *ep;
        bool pure = true;
        switch (e.kind) {
            case EK::Lit:
                break;
            case EK::Var:
                e.vid = names.id(e.name);
                break;
            case EK::ListLit:
            case EK::DictLit:
            case EK::Pick:
                for (const auto& it : e.items) { bool p = expr(it); pure = pure && p; }
                break;
            case EK::Index: {
                bool x = expr(e.a), y = expr(e.b);
                pure = x && y;
                break;
            }
            case EK::Member:
                pure = expr(e.a);
                break;
            case EK::Unary:
                e.opc = e.op == "-" ? Op::Neg : Op::Not;
                pure = expr(e.a);
                break;
            case EK::Binary: {
                e.opc = opFromText(e.op);
                bool x = expr(e.a), y = expr(e.b);
                pure = x && y;
                break;
            }
            case EK::Call: {
                for (const auto& it : e.items) expr(it);
                Fast f = fastFromName(e.name);
                if (f != Fast::None && e.items.size() == fastArgs(f)) e.fast = f;
                pure = false;   // a call may run any code
                break;
            }
            case EK::ReadFile:
                expr(e.a);
                pure = false;
                break;
            case EK::Comprehension:
                e.vid = names.id(e.name);   // the loop variable
                for (const auto& it : e.items) expr(it);
                expr(e.a);
                expr(e.b);
                pure = false;
                break;
        }
        e.pure = pure;
        return pure;
    }

    void stmts(const std::vector<StmtP>& v) { for (const auto& s : v) stmt(s); }

    // Every kind of statement keeps its parts in the same few fields, so one walk covers them all.
    void stmt(const StmtP& sp) {
        if (!sp) return;
        Stmt& s = *sp;
        expr(s.target);
        expr(s.value);
        expr(s.cond);
        for (const auto& a : s.args) expr(a);
        for (const auto& d : s.defaults) expr(d);
        stmts(s.body);
        stmts(s.elseBody);
        for (const auto& c : s.cases) {
            for (const auto& m : c.first) expr(m);
            stmts(c.second);
        }
        if (s.kind == SK::ForEach || s.kind == SK::Try) s.vid = names.id(s.name);   // the loop / error variable
        if (s.kind == SK::FuncDecl || s.kind == SK::Global) {
            s.pids.clear();
            for (const auto& n : s.params) s.pids.push_back(names.id(n));
        }
        if (s.kind == SK::Assign && s.op.size() == 2) s.opc = opFromText(s.op.substr(0, 1));   // += -= *= /= %= ^=
        if (s.window) window(*s.window);
    }

    void window(WindowDef& w) {
        for (const auto& p : w.sizeProps) expr(p.second);
        for (const auto& p : w.titleProps) expr(p.second);
        for (auto& el : w.elements) {
            for (const auto& p : el.props) expr(p.second);
            for (const auto& h : el.handlers) stmt(h.second);
        }
    }
};

} // namespace

void prepare(const std::vector<StmtP>& program, NameTable& names) {
    Preparer p(names);
    p.stmts(program);
}

} // namespace wst
