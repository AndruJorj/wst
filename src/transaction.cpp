// waste (wst) - transactions (v0.0.6).
//
//   transaction {
//       rename_file("old.txt", "new.txt");
//       $counter += 1;
//   }
//   undo last transaction;
//
// While a transaction is open, the first change to each variable is remembered (a copy of a value is nearly free, so
// this costs next to nothing), and every file operation leaves behind a step that puts things back:
//   * a file that is written, appended to, copied over or deleted gets a copy of what it held (the first time only);
//   * a rename is undone by renaming back, so the file keeps its dates and permissions;
//   * made folders are removed again, deleted folders are made again, and change_folder() goes back.
// The steps are done last-first. If the block fails, or says 'abort transaction;', they are done at once. If it
// finishes, they are kept (the last 20 transactions) so that 'undo last transaction;' can still use them.
//
// What is not put back: text that was shown or asked for, what another program did (so run() is refused inside a
// transaction), functions defined, 'when' blocks registered, windows opened. A crash or Ctrl+C in the middle cannot be
// repaired either: the steps live in memory.
#include "interpreter.hpp"

#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>

namespace fs = std::filesystem;

namespace wst {

namespace {

const size_t MAX_BACKUP = 64ull * 1024 * 1024;           // the largest file that can be changed inside a transaction
const size_t MAX_HISTORY = 20;                            // how many finished transactions can still be undone
const size_t MAX_HISTORY_BYTES = 256ull * 1024 * 1024;    // ... and how much file content they may hold in all

bool readWhole(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

PathPrint printOf(const std::string& path) {
    PathPrint pp;
    pp.path = path;
    std::error_code ec;
    pp.exists = fs::exists(path, ec) && !ec;
    if (!pp.exists) return pp;
    pp.isDir = fs::is_directory(path, ec);
    if (!pp.isDir) {
        std::string content;
        if (readWhole(path, content)) {
            pp.size = content.size();
            pp.hash = std::hash<std::string>{}(content);
        }
    }
    return pp;
}

} // namespace

std::string Interpreter::txAbsolute(const std::string& path) {
    std::error_code ec;
    fs::path p = fs::absolute(path, ec);
    if (ec) return path;
    std::string s = p.lexically_normal().string();
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();   // "a/b/" and "a/b" are the same folder
    return s;
}

// ------------------------------------------------------------ remembering

void Interpreter::txOpen(int line) {
    Transaction tx;
    tx.home = frames.back();
    tx.line = line;
    txStack.push_back(std::move(tx));
    journaling = true;
    updateHooks();
}

void Interpreter::txSnapshot(Scope& sc, int id) {
    if (txStack.empty()) return;
    Transaction& tx = txStack.back();
    if (&sc != &global && &sc != tx.home) return;                 // a called function's own variables vanish when it returns
    if (!tx.varsSeen.insert({&sc, id}).second) return;           // (only the first change to a variable is put back)
    Value* p = sc.find(id);
    tx.vars.push_back(VarSnap{&sc, id, p != nullptr, p ? *p : Value()});
}

void Interpreter::txBeforeVar(int id) {
    if (txStack.empty()) return;
    txSnapshot(scopeFor(id), id);
}

void Interpreter::txBeforeTarget(const Expr& target, bool plain) {
    if (txStack.empty()) return;
    const Expr* t = &target;
    const bool direct = t->kind == EK::Var;
    while (t->kind == EK::Index || t->kind == EK::Member) t = t->a.get();
    if (t->kind != EK::Var) return;
    const int id = vid(*t);
    if (plain && direct) { txSnapshot(scopeFor(id), id); return; }   // $x = ...  makes or changes the variable of this scope
    Value* p = findVar(id);                                          // += add ... $x[1] = ...  change the one that is found
    if (!p) return;                                                  // (the statement will fail: nothing to put back)
    txSnapshot(p == global.find(id) ? global : *frames.back(), id);
}

void Interpreter::txBackupFile(const std::string& path, int line) {
    if (txStack.empty()) return;
    Transaction& tx = txStack.back();
    const std::string abs = txAbsolute(path);
    auto seen = tx.filesSeen.find(abs);
    if (seen != tx.filesSeen.end() && static_cast<long>(seen->second) > tx.lastStructure)
        return;                                                   // already kept, and no rename or folder step has come since
    FileStep st;
    st.kind = FileStep::Restore;
    st.a = abs;
    std::error_code ec;
    if (fs::is_regular_file(abs, ec)) {
        auto size = fs::file_size(abs, ec);
        if (!ec && size > MAX_BACKUP) {
            throw WasteError("The file \"" + path + "\" is too large (over 64 MB) to be changed inside a transaction, because wst keeps a copy "
                             "of it in memory so that it can be put back.", line);
        }
        if (!readWhole(abs, st.content)) { throw WasteError("Could not read the file \"" + path + "\" to keep a copy of it for the transaction.", line); }
        st.existed = true;
    } else if (fs::exists(abs, ec)) {
        return;                                                   // a folder (or something else): the operation itself will fail
    }
    tx.steps.push_back(std::move(st));
    tx.filesSeen[abs] = tx.steps.size() - 1;
}

void Interpreter::txNoteRename(const std::string& from, const std::string& to, bool replacedFolder) {
    if (txStack.empty()) return;
    Transaction& tx = txStack.back();
    const std::string a = txAbsolute(from), b = txAbsolute(to);
    if (replacedFolder) { FileStep st; st.kind = FileStep::MakeFolder; st.a = b; tx.steps.push_back(std::move(st)); }
    FileStep st;
    st.kind = FileStep::Rename;
    st.a = b;                                                     // undone by renaming the new name back to the old one
    st.b = a;
    tx.steps.push_back(std::move(st));
    tx.lastStructure = static_cast<long>(tx.steps.size()) - 1;    // (both names now mean something different)
}

void Interpreter::txNoteMakeFolder(const std::vector<std::string>& created) {
    if (txStack.empty()) return;
    for (const auto& c : created) {
        FileStep st;
        st.kind = FileStep::RemoveFolder;
        st.a = txAbsolute(c);
        txStack.back().steps.push_back(std::move(st));
        txStack.back().lastStructure = static_cast<long>(txStack.back().steps.size()) - 1;
    }
}

void Interpreter::txNoteDeleteFolder(const std::string& path) {
    if (txStack.empty()) return;
    FileStep st;
    st.kind = FileStep::MakeFolder;
    st.a = txAbsolute(path);
    txStack.back().steps.push_back(std::move(st));
    txStack.back().lastStructure = static_cast<long>(txStack.back().steps.size()) - 1;
}

void Interpreter::txNoteChangeFolder(const std::string& oldPath) {
    if (txStack.empty()) return;
    FileStep st;
    st.kind = FileStep::ChangeFolder;
    st.a = oldPath;
    txStack.back().steps.push_back(std::move(st));
}

// ------------------------------------------------------------ putting back

std::string Interpreter::txUndoSteps(std::vector<FileStep>& steps) {
    std::string failed;
    auto fail = [&](const std::string& what) { if (!failed.empty()) failed += ", "; failed += "\"" + what + "\""; };
    for (size_t i = steps.size(); i-- > 0;) {
        FileStep& st = steps[i];
        std::error_code ec;
        switch (st.kind) {
            case FileStep::Restore:
                if (st.existed) {
                    std::ofstream out(st.a, std::ios::out | std::ios::binary | std::ios::trunc);
                    if (out) out.write(st.content.data(), static_cast<std::streamsize>(st.content.size()));
                    if (!out) fail(st.a);
                } else if (fs::is_regular_file(st.a, ec)) {
                    fs::remove(st.a, ec);
                    if (ec) fail(st.a);
                }
                break;
            case FileStep::Rename:
                fs::rename(st.a, st.b, ec);
                if (ec) fail(st.b);
                break;
            case FileStep::RemoveFolder:
                if (fs::is_directory(st.a, ec)) { fs::remove(st.a, ec); if (ec) fail(st.a); }
                break;
            case FileStep::MakeFolder:
                fs::create_directories(st.a, ec);
                if (ec) fail(st.a);
                break;
            case FileStep::ChangeFolder:
                fs::current_path(st.a, ec);
                if (ec) fail(st.a);
                break;
        }
    }
    return failed;
}

void Interpreter::txRestoreVars(std::vector<VarSnap>& vars, int line) {
    std::set<int> globalIds;
    for (size_t i = vars.size(); i-- > 0;) {
        VarSnap& v = vars[i];
        if (v.existed) v.scope->slot(v.id) = std::move(v.old);
        else v.scope->erase(v.id);
        if (v.scope == &global) globalIds.insert(v.id);
    }
    // The values changed, so 'when' blocks watching them run (an error in one of them must not hide the real problem).
    for (int id : globalIds) {
        try { notifyGlobalChange(id, line); } catch (const WasteError&) {}
    }
}

std::string Interpreter::txRollback(int line) {
    Transaction tx = std::move(txStack.back());
    txStack.pop_back();
    journaling = !txStack.empty();
    updateHooks();
    std::string failed = txUndoSteps(tx.steps);
    txRestoreVars(tx.vars, line);
    return failed;
}

void Interpreter::txCommit() {
    Transaction tx = std::move(txStack.back());
    txStack.pop_back();
    if (!txStack.empty()) {
        // inside another transaction: what this one changed now belongs to that one
        Transaction& parent = txStack.back();
        for (auto& v : tx.vars) {
            if (v.scope != &global && v.scope != parent.home) continue;
            if (!parent.varsSeen.insert({v.scope, v.id}).second) continue;
            parent.vars.push_back(std::move(v));
        }
        const size_t offset = parent.steps.size();
        for (auto& st : tx.steps) parent.steps.push_back(std::move(st));
        for (const auto& f : tx.filesSeen) parent.filesSeen[f.first] = f.second + offset;   // (the inner transaction came later)
        if (tx.lastStructure >= 0) parent.lastStructure = tx.lastStructure + static_cast<long>(offset);
    } else {
        TxRecord rec;
        for (auto& v : tx.vars) if (v.scope == &global) rec.vars.push_back(std::move(v));   // (a function's own variables are gone)
        rec.steps = std::move(tx.steps);
        // Remember how everything looks now, so that 'undo' can tell whether anything else has changed it since.
        std::set<std::string> paths;
        for (const auto& st : rec.steps) {
            if (st.kind == FileStep::ChangeFolder) continue;
            paths.insert(st.a);
            if (st.kind == FileStep::Rename) paths.insert(st.b);
            rec.bytes += st.content.size();
        }
        for (const auto& p : paths) rec.prints.push_back(printOf(p));
        txHistory.push_back(std::move(rec));
        size_t total = 0;
        for (const auto& r : txHistory) total += r.bytes;
        while (txHistory.size() > MAX_HISTORY || (total > MAX_HISTORY_BYTES && txHistory.size() > 1)) {
            total -= txHistory.front().bytes;
            txHistory.pop_front();
        }
    }
    journaling = !txStack.empty();
    updateHooks();
}

// ------------------------------------------------------------ the statements

Flow Interpreter::execTransaction(const Stmt& s) {
    const size_t before = txStack.size();
    struct Keep {   // however this ends, the stack of open transactions must not be left longer than it was
        Interpreter& in;
        size_t n;
        ~Keep() {
            if (in.txStack.size() > n) {
                while (in.txStack.size() > n) in.txStack.pop_back();
                journaling = !in.txStack.empty();
                updateHooks();
            }
        }
    } keep{*this, before};

    const size_t savedFrames = frames.size();
    const int savedDepth = depth, savedLoops = loopDepth;
    txOpen(s.line);
    try {
        Flow f = execBlock(s.body);   // (return, stop and skip leave the block like any other normal end: the changes are kept)
        txCommit();
        return f;
    } catch (const WasteError& e) {
        frames.resize(savedFrames);
        depth = savedDepth;
        loopDepth = savedLoops;
        std::string failed = txRollback(s.line);
        if (!failed.empty())
            throw WasteError(std::string(e.what()) + " (and the rollback could not put these back: " + failed + ")", e.line);
        throw;
    } catch (const TxAbort&) {
        frames.resize(savedFrames);
        depth = savedDepth;
        loopDepth = savedLoops;
        std::string failed = txRollback(s.line);
        if (!failed.empty()) throw WasteError("The transaction was aborted, but these could not be put back: " + failed, s.line);
        return Flow::Normal;
    } catch (const ExitSignal&) {
        txRollback(s.line);   // the program is ending in the middle of a transaction: all or nothing means nothing
        throw;
    }
}

void Interpreter::undoLastTransaction(int line) {
    if (!txStack.empty()) throw WasteError("'undo last transaction' cannot be used inside a transaction.", line);
    if (txHistory.empty()) throw WasteError("There is no transaction to undo.", line);
    TxRecord& last = txHistory.back();
    for (const auto& pp : last.prints) {
        PathPrint now = printOf(pp.path);
        if (now.exists != pp.exists || now.isDir != pp.isDir || now.size != pp.size || now.hash != pp.hash)
            throw WasteError("Cannot undo the last transaction, because \"" + pp.path + "\" has changed since it ran.", line);
    }
    TxRecord rec = std::move(last);
    txHistory.pop_back();
    std::string failed = txUndoSteps(rec.steps);
    txRestoreVars(rec.vars, line);
    if (!failed.empty()) throw WasteError("The last transaction could only be partly undone. These could not be put back: " + failed, line);
}

} // namespace wst
