// waste (wst) - the interpreter (evaluator + built-in library + text-mode GUI).
#pragma once

#include <condition_variable>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast.hpp"

namespace wst {

// Thrown by quit(); not catchable by try/catch.
struct ExitSignal { int code; };

struct Scope {
    std::unordered_map<std::string, Value> vars;
    std::unordered_set<std::string> globals;   // names declared with "global" inside a function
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
    bool coTurn = false;             // true while the task (not the caller) is the one running
    Value transfer;                  // value travelling between resume() and yield()
    Value result;                    // what the function returned, once Done
    std::exception_ptr error;        // an error (or quit) inside the task, re-raised in whoever resumed it
    // the interpreter state that belongs to this task while it is paused
    std::vector<Scope*> frames;
    int depth = 0, loopDepth = 0;
};

class Interpreter;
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
    Scope global;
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
    Value binaryOp(const std::string& op, const Value& l, const Value& r, int line);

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

private:
    void registerBuiltins();   // builtins.cpp
    void registerTerminalBuiltins();   // terminal.cpp (v0.0.5)
    void registerSystemBuiltins();     // system.cpp (v0.0.6)
    void switchToTask(Task& t);   // hand the baton to a task and wait until it hands it back
    void taskMain(Task& t);       // body of a task's thread
    Scope& scopeFor(const std::string& name);   // the scope an assignment to $name would write into

    Value* findVar(const std::string& name);
    Value& slotForAssign(const std::string& name);
    const Value* ref(const Expr& e, Value& tmp);
    Value* mutRef(const Expr& e);
    const Value* indexInto(const Value& base, const Value& idx, Value& tmp, int line);
    Value callUser(const Stmt& fn, std::vector<Value>& args, int line);
    bool condition(const ExprP& e, const char* what, int line);
    void defineFunction(const StmtP& s);
    void registerWindow(const StmtP& s);

    // GUI helpers (gui.cpp)
    void runHandler(const StmtP& h);
};

} // namespace wst
