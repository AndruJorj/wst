// waste (wst) - the interpreter (evaluator + built-in library + text-mode GUI).
#pragma once

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <memory>
#include <mutex>
#include <map>
#include <set>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast.hpp"
#include "resolve.hpp"

namespace wst {

// Thrown by quit(); not catchable by try/catch.
struct ExitSignal { int code; };

// A scope holds the variables of one function call (or of the whole program, for the global scope).
// Variables are found by number (see NameTable in resolve.hpp), never by hashing their name.
//   * The global scope keeps one pointer per variable number (null = not set yet).
//   * A function's scope keeps its first few variables in a small array inside the Scope itself (no allocation,
//     no hashing); a function with more variables spills into separately allocated entries.
// In both cases a variable never moves once it exists, so a reference to it stays valid while other variables are
// created. (The interpreter relies on that.) Nothing outside Scope looks inside it.
struct Scope {
    explicit Scope(bool isGlobalScope = false) : dense(isGlobalScope) {}
    ~Scope() { for (int i = 0; i < inlineCount; ++i) at(i)->~Entry(); }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

    Value* find(int id) {                         // null if the variable does not exist here
        if (dense) return static_cast<size_t>(id) < slots.size() ? slots[static_cast<size_t>(id)].get() : nullptr;
        for (int i = 0; i < inlineCount; ++i) { Entry* e = at(i); if (e->id == id) return &e->v; }
        for (auto& m : more) if (m->id == id) return &m->v;
        return nullptr;
    }

    Value& slot(int id) {                         // the variable, created (as nothing) if it is new
        if (dense) {
            size_t k = static_cast<size_t>(id);
            if (k >= slots.size()) slots.resize(k + 1);
            if (!slots[k]) slots[k].reset(new Value());
            return *slots[k];
        }
        Entry* spare = nullptr;                   // an entry freed by erase(), to be reused
        for (int i = 0; i < inlineCount; ++i) {
            Entry* e = at(i);
            if (e->id == id) return e->v;
            if (e->id < 0 && !spare) spare = e;
        }
        for (auto& m : more) {
            if (m->id == id) return m->v;
            if (m->id < 0 && !spare) spare = m.get();
        }
        if (spare) { spare->id = id; return spare->v; }
        if (inlineCount < INLINE) {
            Entry* e = new (rawEntry(inlineCount)) Entry{id, Value()};
            ++inlineCount;
            return e->v;
        }
        more.emplace_back(new Entry{id, Value()});
        return more.back()->v;
    }

    void erase(int id) {                          // the variable stops existing
        if (dense) { if (static_cast<size_t>(id) < slots.size()) slots[static_cast<size_t>(id)].reset(); return; }
        for (int i = 0; i < inlineCount; ++i) { Entry* e = at(i); if (e->id == id) { e->id = -1; e->v = Value(); return; } }
        for (auto& m : more) if (m->id == id) { m->id = -1; m->v = Value(); return; }
    }

    // names handed over with "global" inside a function
    bool isGlobalName(int id) const { return !globals.empty() && std::find(globals.begin(), globals.end(), id) != globals.end(); }
    void declareGlobal(int id) { if (!isGlobalName(id)) globals.push_back(id); }

private:
    struct Entry { int id; Value v; };            // id < 0 = free
    static const int INLINE = 6;
    bool dense;
    std::vector<std::unique_ptr<Value>> slots;    // global scope only
    alignas(Entry) unsigned char buf[INLINE * sizeof(Entry)];
    int inlineCount = 0;
    std::vector<std::unique_ptr<Entry>> more;
    std::vector<int> globals;
    void* rawEntry(int i) { return buf + static_cast<size_t>(i) * sizeof(Entry); }
    Entry* at(int i) { return std::launder(reinterpret_cast<Entry*>(rawEntry(i))); }
};

enum class Flow { Normal, Stop, Skip, Return };

// ---- v0.0.4: tasks (cooperative coroutines) ----
// A task is a function that can pause itself with yield() and be continued later with resume().
// Each task runs on its own thread, but the threads take strict turns (a hand-off, like passing a baton),
// so only ONE piece of waste code ever runs at a time: no locks, no data races, nothing to think about.
struct TaskCancel {};   // thrown inside a paused task to unwind it when the program ends

struct Task {
    enum State { Ready, Suspended, Running, Done, Failed };
    State state = Ready;
    std::string fn;                  // the function this task runs
    std::vector<Value> args;
    int line = 0;
    bool started = false, cancel = false;
    std::thread th;
    std::mutex m;
    std::condition_variable cv;
    size_t txAtResume = 0;           // how many transactions were open when it was resumed (it may not yield inside one of its own)
    bool coTurn = false;             // true while the task (not the caller) is the one running
    Value transfer;                  // value travelling between resume() and yield()
    Value result;                    // what the function returned, once Done
    std::exception_ptr error;        // an error (or quit) inside the task, re-raised in whoever resumed it
    // the interpreter state that belongs to this task while it is paused
    std::vector<Scope*> frames;
    int depth = 0, loopDepth = 0;
};

// ---- v0.0.6: observable values   when $x changes { ... }
struct Watcher {
    StmtP stmt;                   // the 'when' statement that made it: its block is the handler (running that statement
                                  // again only resets the baseline). Held here so the program text outlives a REPL line.
    ExprP path;                   // $name or $name.key.key: the global variable (or part of one) being watched
    std::string key;              // the path as text, for 'stop watching'
    int root = -1;                // the number of the variable the path starts with
    Value last;                   // the value the handler was last told about
    Value pendingOld;             // the value before the first change the handler has not seen yet
    bool queued = false, running = false, dead = false;
    int line = 0;
};

// ---- v0.0.6: transactions   transaction { ... }   undo last transaction;
// While a transaction is open, the first change to each variable and each file is remembered, so that everything can be
// put back: when the block fails, when it says 'abort transaction;', or later with 'undo last transaction;'.
struct VarSnap {
    Scope* scope;       // the global scope, or the scope of the function that opened the transaction
    int id;
    bool existed;       // false = the variable did not exist yet
    Value old;
};

struct FileStep {       // one thing to do to put the outside world back (the steps are done last-first)
    enum Kind { Restore, Rename, RemoveFolder, MakeFolder, ChangeFolder } kind = Restore;
    std::string a, b;   // Restore: the file | Rename: renames a to b | the folders: a
    bool existed = false;
    std::string content;
};

struct Transaction {
    Scope* home = nullptr;                       // the scope that ran 'transaction' (its own variables are put back too)
    std::vector<VarSnap> vars;
    std::set<std::pair<Scope*, int>> varsSeen;
    std::vector<FileStep> steps;
    // Where in 'steps' the latest copy of each file was kept. A later change to that file needs no new copy, unless a
    // rename or a folder was made or deleted since: then the steps must be done in an order that has its own entry.
    std::map<std::string, size_t> filesSeen;
    long lastStructure = -1;                     // the position of the latest rename / folder step (-1 = none yet)
    int line = 0;
};

struct PathPrint {      // how a file or folder looked when a transaction finished
    std::string path;
    bool exists = false, isDir = false;
    size_t size = 0, hash = 0;
};

struct TxRecord {       // a finished transaction that 'undo last transaction' can still put back
    std::vector<VarSnap> vars;
    std::vector<FileStep> steps;
    std::vector<PathPrint> prints;
    size_t bytes = 0;
};

struct TxAbort {};      // thrown by 'abort transaction;' and caught by the innermost 'transaction'

class Interpreter;

// The read-only library functions that the interpreter calls without copying their arguments first (builtins.cpp).
Value libLength(const Value& v, int line);
Value libIsEmpty(const Value& v, int line);
Value libContains(const Value& c, const Value& x, int line);
Value libFirst(const Value& v, int line);
Value libLast(const Value& v, int line);
Value libCount(const Value& c, const Value& x, int line);
Value libFind(const Value& c, const Value& x, int line);
Value libGetOr(const Value& c, const Value& key, const Value& fallback, int line);

using BuiltinFn = std::function<Value(Interpreter&, std::vector<Value>&, int)>;
struct Builtin { int minArgs; int maxArgs; BuiltinFn fn; };

class Interpreter {
public:
    Interpreter();
    ~Interpreter();   // v0.0.4: unwinds any paused tasks
    Interpreter(const Interpreter&) = delete;
    Interpreter& operator=(const Interpreter&) = delete;

    // Run a whole program (functions and windows are registered first).
    void run(const std::vector<StmtP>& program);

    // GUI: runs the interactive window loop if any window is open
    // (or opens the first declared window if none was ever opened).
    void runGui(bool autoOpenFirst);
    bool hasOpenWindows() const { return !openWindows.empty(); }

    // ---- state shared with the built-in library and GUI ----
    Scope global{true};
    NameTable names;                 // every variable name the program uses, with its number
    unsigned functionsVersion = 1;   // changes whenever a function is defined (call sites remember where they found theirs)
    int attemptId = 0;               // the number of $attempt (set by retry)
    int oldId = 0, newId = 0;        // the numbers of $old and $new (set while a 'when' block runs)
    std::vector<Scope*> frames;
    std::unordered_map<std::string, Builtin> builtins;
    std::unordered_map<std::string, StmtP> functions;

    std::map<std::string, std::shared_ptr<WindowDef>> windows;
    std::vector<std::string> windowOrder;
    std::vector<std::string> openWindows;
    std::map<std::string, std::string> inputValues;
    std::map<std::string, std::string> textOverrides;
    bool anyOpened = false;

    // v0.0.2: library names that existed in v0.0.1 (cannot be redefined by a program, as before).
    // Built-ins added later are NOT in this set, so an old program that defines its own function
    // with the same name (say "first" or "count") keeps working; the user's function wins.
    std::unordered_set<std::string> legacyBuiltins;
    std::unordered_set<std::string> usedFiles;   // files already loaded by "use"

    // v0.0.6: what the program was started with, and the status it will end with
    std::vector<std::string> programArgs;   // the words after the program name (see arguments())
    std::string programName;                // the program file ("" for -e and the interactive prompt)
    int exitStatus = 0;                     // set with set_exit_status(); used when the program ends normally

    int depth = 0;       // current function-call depth
    int loopDepth = 0;   // loops we are currently inside (within this function)
    Value retVal;

    // ---- evaluation ----
    Value eval(const Expr& e);
    Flow exec(const StmtP& s);
    Flow execBlock(const std::vector<StmtP>& body);
    Value binaryOp(Op op, const Value& l, const Value& r, int line);
    Value binaryOp(const std::string& op, const Value& l, const Value& r, int line);   // same, for an operator written as text

    void openWindow(const std::string& name, int line);
    void closeWindow(const std::string& name);

    // ---- v0.0.4 tasks ----
    std::vector<std::shared_ptr<Task>> tasks;   // task number N is tasks[N-1]
    Task* currentTask = nullptr;                // the task whose code is running right now (null = main program)
    Value newTask(const std::string& fn, std::vector<Value> args, int line);
    Task& taskOf(const Value& v, const char* who, int line);
    Value resumeTask(Task& t, const Value& send, int line);
    Value yieldTask(const Value& v, int line);
    std::vector<Value> drainTask(Task& t, long long limit, int line);

    // Call a user function or built-in by name (public so built-ins like map/filter can use it).
    Value callFunction(const std::string& name, std::vector<Value>& args, int line);

    // transactions
    std::vector<Transaction> txStack;
    std::deque<TxRecord> txHistory;
    static inline bool journaling = false;   // is a transaction open? (the file functions look at this)
    static inline bool hooked = false;       // watching || journaling: the one quick check made around every write
    static void updateHooks() { hooked = watching || journaling; }
    // called by the file functions while a transaction is open
    void txBackupFile(const std::string& path, int line);                       // before a file is written, appended to or deleted
    void txNoteRename(const std::string& from, const std::string& to, bool replacedFolder);
    void txNoteMakeFolder(const std::vector<std::string>& created);             // the folders that did not exist before
    void txNoteDeleteFolder(const std::string& path);
    void txNoteChangeFolder(const std::string& oldPath);
    static std::string txAbsolute(const std::string& path);
    // observable values
    std::vector<std::shared_ptr<Watcher>> watchers;
    std::deque<std::shared_ptr<Watcher>> watchQueue;   // handlers waiting to run, in the order their values changed
    std::vector<char> watchedRoots;                    // by variable number: does any watcher start with this variable?
    // Are there any watchers? The quick check made after every write; one flag for the whole process (there is one
    // interpreter), so that making the check costs a single load.
    static inline bool watching = false;
    bool drainingWatchers = false;                     // a handler loop is already running: new work is queued behind it

private:
    void registerBuiltins();   // builtins.cpp
    void registerTerminalBuiltins();   // terminal.cpp (v0.0.5)
    void registerSystemBuiltins();     // system.cpp (v0.0.6)
    void registerCodecBuiltins();      // codec.cpp (v0.0.8): base64, URL encoding, checksums
    void registerFormatBuiltins();     // format.cpp (v0.0.8): tables, size/time text, character tests
    void switchToTask(Task& t);   // hand the baton to a task and wait until it hands it back
    void taskMain(Task& t);       // body of a task's thread
    Scope& scopeFor(int id);   // the scope an assignment to this variable would write into

    int vid(const Expr& e) { return e.vid >= 0 ? e.vid : names.id(e.name); }   // the variable's number (looked up if the program was not prepared)
    Value* findVar(int id);
    const Value* quick(const Expr& e);          // a literal or a plain variable, read in place (null for anything else)
    Value& slotForAssign(int id);
    const Value* ref(const Expr& e, Value& tmp);
    Value* mutRef(const Expr& e);
    const Value* indexInto(const Value& base, const Value& idx, Value& tmp, int line);
    Value callUser(const Stmt& fn, std::vector<Value>& args, int line);
    Value callUser(const Stmt& fn, Value* args, size_t nargs, int line);
    Flow execAssign(const Stmt& s);
    void registerWatcher(const StmtP& sp);
    void stopWatching(const Stmt& s);
    const Value* globalPath(const Expr& path);     // the watched value right now (null if some part of the path is missing)
    void writeToTarget(const Expr& target, int line);   // call after a statement changed this variable or part of it
    void writeToVar(int id, int line);
    void notifyGlobalChange(int id, int line);          // the global variable with this number has (maybe) changed
    Flow execTransaction(const Stmt& s);
    void txBeforeTarget(const Expr& target, bool plain);   // call before a statement changes this variable or part of it
    void txBeforeVar(int id);
    void txSnapshot(Scope& sc, int id);
    void txOpen(int line);
    void txCommit();
    std::string txRollback(int line);                   // gives back what could not be put back ("" = everything was)
    std::string txUndoSteps(std::vector<FileStep>& steps);
    void txRestoreVars(std::vector<VarSnap>& vars, int line);
    void undoLastTransaction(int line);                  // call after a variable was changed
    void drainWatchers(int line);                       // runs the handlers that are waiting
    void resolveCall(const Expr& call);         // finds (and remembers) the function a call refers to
    Value callBuiltin(const std::string& name, const Builtin& b, std::vector<Value>& args, int line);
    Value evalFastCall(const Expr& e);          // v0.0.6 stage 1: length(), contains() ... without copying the argument
    unsigned fastShadowed = 0;                  // bit per Fast value: the program defined a function with that name
    bool condition(const ExprP& e, const char* what, int line);
    void defineFunction(const StmtP& s);
    void registerWindow(const StmtP& s);

    // GUI helpers (gui.cpp)
    void runHandler(const StmtP& h);
};

} // namespace wst
