// waste (wst) - syntax tree.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "value.hpp"

namespace wst {

struct Expr;
struct Stmt;
using ExprP = std::shared_ptr<Expr>;
using StmtP = std::shared_ptr<Stmt>;

// v0.0.6 (stage 1): operators and a few hot library calls are recognised once, when a program is prepared
// (resolve.cpp), instead of being compared as text every time they run. Nodes that were never prepared keep the
// defaults below (None / false), and the interpreter then simply does the slow, always-correct thing.
enum class Op : unsigned char { None, Add, Sub, Mul, Div, Mod, Pow, Eq, Ne, Lt, Gt, Le, Ge, And, Or, Not, Neg };
enum class Fast : unsigned char { None, Length, IsEmpty, Contains, First, Last, Count, Find, GetOr };
Op opFromText(const std::string& text);   // "+" -> Op::Add, "and" -> Op::And ... (Op::None for anything else)
const char* opText(Op op);                // and back again, for error messages
Fast fastFromName(const std::string& name);   // "length" -> Fast::Length ... (Fast::None for anything else)

enum class EK { Lit, Var, ListLit, DictLit, Index, Member, Unary, Binary, Call, ReadFile,
          Pick /* v0.0.2: if <cond> then <a> else <b> */,
          Comprehension /* v0.0.4: for each $x in <list> [where <test>] give <value> */ };

// One expression node. Which fields are used depends on "kind":
//   Lit: lit | Var: name | ListLit: items | DictLit: keys + items
//   Index: a[b] | Member: a.name | Unary: op a | Binary: a op b
//   Call: name(items) | ReadFile: a is the path
//   Pick: items[0] = condition, items[1] = value if true, items[2] = value if false
//   Comprehension: name = loop variable, items[0] = the 'give' value, b = the 'where' test (may be null),
//                  a = the collection, OR op == "count" with items[1], items[2], items[3] = from, to, by
struct Expr {
    EK kind;
    int line;
    Value lit;
    std::string name, op;
    std::vector<ExprP> items;
    std::vector<std::string> keys;
    ExprP a, b;
    // set by prepare():
    Op opc = Op::None;       // Unary / Binary: the operator
    Fast fast = Fast::None;  // Call: one of the hot library functions, called with the right number of arguments
    bool pure = false;       // true = evaluating this can never change a variable (no function calls inside)
    int vid = -1;            // Var / Comprehension: the number of the variable (see NameTable in resolve.hpp)
    // Call: where the function was found the last time this call ran. Valid while cacheVersion equals the
    // interpreter's functionsVersion (which changes whenever a function is defined). Only the interpreter uses these.
    mutable const Stmt* userFn = nullptr;
    mutable const void* builtinFn = nullptr;
    mutable unsigned cacheVersion = 0;
    Expr(EK k, int l) : kind(k), line(l) {}
};

enum class SK {
    Assign, Show, ExprStmt, If, Repeat, While, ForEach, Stop, Skip,
    FuncDecl, Return, Try, Throw, WriteFile, AddTo, RemoveFrom, Global,
    Block, Window, OpenWindow, CloseWindow,
    Choose, Insert, Use,  // v0.0.2
    Swap, Assert, Retry,  // v0.0.6 (second batch)
    When, StopWatching,   // v0.0.6 (observable values)
    Transaction, AbortTx, Undo   // v0.0.6 (transactions)
};

// ----- GUI definitions -----
struct ElementDef {
    std::string tag;   // button, input, text
    std::string name;  // name="..."
    int line = 0;
    std::vector<std::pair<std::string, ExprP>> props;      // text:, label:, value: ...
    std::vector<std::pair<std::string, StmtP>> handlers;   // on_press:, on_submit: ...
};

struct WindowDef {
    std::string name;
    int line = 0;
    std::vector<std::pair<std::string, ExprP>> sizeProps;
    std::vector<std::pair<std::string, ExprP>> titleProps;
    std::vector<ElementDef> elements;
};

// One statement node. Fields used per kind:
//   Assign: target, op ("=", "+=" ...), value
//   Show: args | ExprStmt: value
//   If: cond, body, elseBody | Repeat: cond (the count), body | While: cond, body
//   ForEach: name, value (the collection), body
//   FuncDecl: name, params, body | Return: value (may be null)
//   Try: body, name (error variable), elseBody (the catch block) | Throw: value
//   WriteFile: value (content), target (path), flag (true = append)
//   AddTo / RemoveFrom: value, target | Global: params (names)
//   Block: body | Window: window | OpenWindow / CloseWindow: value
// v0.0.2 additions:
//   If / While: flag == true means inverted ("unless" / "until")
//   FuncDecl: defaults[i] is the default-value expression of params[i] (null = required)
//   Choose: value (the subject), cases (when-lists + bodies), elseBody ("otherwise")
//   Insert: value (item), target (list), args[0] (position; absent = end)
//   Use: value (file name)
// v0.0.6 additions:
//   Swap: target (first place), value (second place)
//   Assert: cond (the test), value (optional message), name (the test as it was written, for the error message)
//   Retry: cond (the number of attempts), body
//   When: target (the watched variable or path), body (the block, which runs at the top level with $old and $new set)
//   StopWatching: target (the path to stop watching)
//   Transaction: body (the block whose changes are all kept or all put back) | AbortTx, Undo: nothing
// v0.0.4 additions:
//   ForEach: cond = optional 'where' test; flag == true means a counting loop (from / to / by in args,
//            so no list is ever built)
struct Stmt {
    SK kind;
    int line;
    std::string name, op;
    ExprP target, value, cond;
    std::vector<ExprP> args;
    std::vector<std::string> params;
    std::vector<StmtP> body, elseBody;
    std::vector<ExprP> defaults;   // v0.0.2: parallel to params
    std::vector<std::pair<std::vector<ExprP>, std::vector<StmtP>>> cases;   // v0.0.2: choose / when
    bool flag = false;
    std::shared_ptr<WindowDef> window;
    Op opc = Op::None;   // set by prepare(): Assign with += -= *= ... holds the arithmetic operator
    int vid = -1;                // set by prepare(): ForEach / Try: the number of the loop / error variable
    std::vector<int> pids;       // set by prepare(): FuncDecl / Global: the numbers of the names in 'params'
    Stmt(SK k, int l) : kind(k), line(l) {}
};

} // namespace wst
