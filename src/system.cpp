// waste (wst) - system library (v0.0.6).
//
// What is in here, in plain words:
//   * arguments()           the words typed after the program name:  wst tool.wst one two
//   * read_line()           the next line typed (or piped) into the program, or "nothing" when the input is finished
//   * read_input()          everything that is left of the input, as one piece of text
//   * show_error(...)       like show, but to the error stream (so it does not mix with normal output)
//   * set_exit_status(n)    the number the program gives back to the shell when it ends
//   * run(command)          runs another program and gives back what it printed, what went wrong and how it ended
//   * run_live(command)     runs another program with its output going straight to the screen
//   * folders and files     list_files, is_file, is_folder, file_size, file_modified, make_folder, ...
//
// Nothing in here changes how any older built-in works. (Only quit() learns to use set_exit_status.)
#include "interpreter.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <unordered_map>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace wst {

namespace {

[[noreturn]] void err(const std::string& msg, int line) { throw WasteError(msg, line); }

const std::string& needText(const Value& v, const char* fn, int line) {
    if (v.type != VT::String)
        err(std::string("'") + fn + "' needs text, but got a " + v.typeName() + ".", line);
    return v.str();
}

long long needInt(const Value& v, const char* fn, int line) {
    if (v.type != VT::Number)
        err(std::string("'") + fn + "' needs a number, but got a " + v.typeName() + ".", line);
    if (std::floor(v.num) != v.num)
        err(std::string("'") + fn + "' needs a whole number, but got " + numberToString(v.num) + ".", line);
    return static_cast<long long>(v.num);
}

// ---------------------------------------------------------------- paths written as plain text

bool isSep(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

// "a/b/c.txt" -> "c.txt"     "a/b/" -> "b"     "/" -> ""
std::string nameOf(const std::string& path) {
    std::string s = path;
    while (!s.empty() && isSep(s.back())) s.pop_back();
    size_t cut = s.size();
    while (cut > 0 && !isSep(s[cut - 1])) --cut;
    return s.substr(cut);
}

// "a/b/c.txt" -> "a/b"     "c.txt" -> ""     "/c.txt" -> "/"
std::string folderOf(const std::string& path) {
    std::string s = path;
    while (s.size() > 1 && isSep(s.back())) s.pop_back();
    size_t cut = s.size();
    while (cut > 0 && !isSep(s[cut - 1])) --cut;
    if (cut == 0) return "";
    std::string head = s.substr(0, cut);
    while (head.size() > 1 && isSep(head.back())) head.pop_back();
    return head;
}

std::string joinPaths(const std::vector<Value>& parts) {
    std::string out;
    for (const auto& p : parts) {
        std::string next = p.toString();
        if (!out.empty()) {                                   // a part never starts a new root: "a" and "/b" give "a/b"
            size_t start = 0;
            while (start < next.size() && isSep(next[start])) ++start;
            next = next.substr(start);
        }
        if (next.empty()) continue;
        if (out.empty()) { out = next; continue; }
        while (out.size() > 1 && isSep(out.back())) out.pop_back();   // "a//" + "b" gives "a/b"
        out += (out.size() == 1 && isSep(out[0])) ? next : "/" + next;   // the root "/" already ends in a slash
    }
    return out;
}

// Seconds since 1970 (the same unit as timestamp()), or -1 if the path cannot be read.
// ---------------------------------------------------------------- v0.0.8: guessing a MIME type

// Looks up the MIME type for a file extension (no leading dot, any case). Unknown extensions,
// and files with no extension at all, give the generic "application/octet-stream".
std::string mimeForExtension(const std::string& ext) {
    std::string low = ext;
    for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const std::unordered_map<std::string, std::string> table = {
        {"txt", "text/plain"}, {"md", "text/markdown"}, {"csv", "text/csv"},
        {"html", "text/html"}, {"htm", "text/html"}, {"css", "text/css"},
        {"js", "text/javascript"}, {"json", "application/json"}, {"xml", "application/xml"},
        {"wst", "text/plain"}, {"c", "text/x-c"}, {"h", "text/x-c"},
        {"cpp", "text/x-c++"}, {"hpp", "text/x-c++"}, {"py", "text/x-python"}, {"sh", "application/x-sh"},
        {"png", "image/png"}, {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"},
        {"svg", "image/svg+xml"}, {"webp", "image/webp"}, {"ico", "image/x-icon"}, {"bmp", "image/bmp"},
        {"pdf", "application/pdf"}, {"zip", "application/zip"}, {"gz", "application/gzip"},
        {"tar", "application/x-tar"}, {"7z", "application/x-7z-compressed"},
        {"mp3", "audio/mpeg"}, {"wav", "audio/wav"}, {"ogg", "audio/ogg"},
        {"mp4", "video/mp4"}, {"webm", "video/webm"}, {"avi", "video/x-msvideo"},
        {"woff", "font/woff"}, {"woff2", "font/woff2"}, {"ttf", "font/ttf"}, {"otf", "font/otf"},
        {"exe", "application/x-msdownload"}, {"bin", "application/octet-stream"},
    };
    auto it = table.find(low);
    return it == table.end() ? "application/octet-stream" : it->second;
}

double modifiedTime(const std::string& path) {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) return -1;
    return static_cast<double>(st.st_mtime);
}

// ---------------------------------------------------------------- running other programs (Unix)

#ifndef _WIN32

struct Finished {
    std::string out, errors;
    int status = 0;
};

// Who is going to be run: either one text for the shell ("ls -l | wc"), or a list of words that is run
// directly, with no shell in between (so no quoting problems).
struct Command {
    bool viaShell = false;
    std::vector<std::string> words;
};

Command commandFrom(const Value& v, const char* fn, int line) {
    Command c;
    if (v.type == VT::String) {
        if (v.str().find_first_not_of(" \t\r\n") == std::string::npos)
            err(std::string("'") + fn + "' needs a command to run, but the text is empty.", line);
        c.viaShell = true;
        c.words.push_back(v.str());
    } else if (v.type == VT::List) {
        if (v.items().empty()) err(std::string("'") + fn + "' needs a list with at least the program name in it.", line);
        for (const auto& w : v.items()) c.words.push_back(w.toString());
        if (c.words[0].empty()) err(std::string("'") + fn + "' needs a program name as the first item of the list.", line);
    } else {
        err(std::string("'") + fn + "' needs text such as \"ls -l\", or a list such as [\"ls\", \"-l\"], but got a " +
            v.typeName() + ".", line);
    }
    return c;
}

void closeFd(int& fd) {
    if (fd >= 0) { ::close(fd); fd = -1; }
}

struct IgnoreBrokenPipe {   // writing to a program that has already finished must not kill wst
    struct sigaction old;
    IgnoreBrokenPipe() {
        struct sigaction ign;
        std::memset(&ign, 0, sizeof ign);
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        sigaction(SIGPIPE, &ign, &old);
    }
    ~IgnoreBrokenPipe() { sigaction(SIGPIPE, &old, nullptr); }
};

int waitFor(pid_t pid) {
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) return 1;
    }
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);   // the same number a shell reports
    return 1;
}

// capture == true : the program's input comes from "input" (or is empty), and what it prints is collected.
// capture == false: the program shares the screen and the keyboard with wst.
Finished spawn(const Command& cmd, const std::string* input, bool capture, int line) {
    std::cout.flush();
    std::cerr.flush();

    // Everything the child needs is made BEFORE fork(), so the child only has to call plain system functions.
    std::vector<char*> argv;
    if (cmd.viaShell) {
        argv = {const_cast<char*>("sh"), const_cast<char*>("-c"), const_cast<char*>(cmd.words[0].c_str()), nullptr};
    } else {
        for (const auto& w : cmd.words) argv.push_back(const_cast<char*>(w.c_str()));
        argv.push_back(nullptr);
    }
    const std::string failPrefix = "Could not run \"" + cmd.words[0] + "\": ";

    int inP[2] = {-1, -1}, outP[2] = {-1, -1}, errP[2] = {-1, -1};
    if (capture) {
        if (::pipe(inP) != 0 || ::pipe(outP) != 0 || ::pipe(errP) != 0) {
            for (int* p : {inP, outP, errP}) { closeFd(p[0]); closeFd(p[1]); }
            err("Could not start the program, because the system would not make a pipe for it.", line);
        }
    }

    pid_t pid = ::fork();
    if (pid < 0) {
        for (int* p : {inP, outP, errP}) { closeFd(p[0]); closeFd(p[1]); }
        err("Could not start the program, because the system would not make a new process.", line);
    }
    if (pid == 0) {   // ---- the child
        if (capture) {
            ::dup2(inP[0], 0);
            ::dup2(outP[1], 1);
            ::dup2(errP[1], 2);
            for (int* p : {inP, outP, errP}) { ::close(p[0]); ::close(p[1]); }
        }
        if (cmd.viaShell) ::execv("/bin/sh", argv.data());
        else ::execvp(argv[0], argv.data());
        int e = errno;
        const char* why = std::strerror(e);
        ssize_t ignored;
        ignored = ::write(2, failPrefix.data(), failPrefix.size());
        ignored = ::write(2, why, std::strlen(why));
        ignored = ::write(2, "\n", 1);
        (void)ignored;
        ::_exit(127);
    }

    // ---- the parent
    Finished res;
    if (!capture) {
        res.status = waitFor(pid);
        return res;
    }

    closeFd(inP[0]);
    closeFd(outP[1]);
    closeFd(errP[1]);
    IgnoreBrokenPipe guard;

    size_t sent = 0;
    const bool haveInput = input && !input->empty();
    if (!haveInput) closeFd(inP[1]);   // nothing to send: the program sees "end of input" at once
    else ::fcntl(inP[1], F_SETFL, ::fcntl(inP[1], F_GETFL) | O_NONBLOCK);

    char buf[65536];
    while (inP[1] >= 0 || outP[0] >= 0 || errP[0] >= 0) {
        pollfd fds[3] = {{inP[1], POLLOUT, 0}, {outP[0], POLLIN, 0}, {errP[0], POLLIN, 0}};
        int r = ::poll(fds, 3, -1);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[0].fd >= 0 && (fds[0].revents & (POLLERR | POLLHUP))) {
            closeFd(inP[1]);
        } else if (fds[0].fd >= 0 && (fds[0].revents & POLLOUT)) {
            ssize_t n = ::write(inP[1], input->data() + sent, std::min<size_t>(input->size() - sent, sizeof buf));
            if (n > 0) sent += static_cast<size_t>(n);
            else if (n < 0 && errno != EAGAIN && errno != EINTR) closeFd(inP[1]);
            if (sent >= input->size()) closeFd(inP[1]);
        }
        for (int k = 1; k <= 2; ++k) {
            int& fd = (k == 1) ? outP[0] : errP[0];
            std::string& dest = (k == 1) ? res.out : res.errors;
            if (fd < 0 || !(fds[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            ssize_t n = ::read(fd, buf, sizeof buf);
            if (n > 0) dest.append(buf, static_cast<size_t>(n));
            else if (n == 0 || (errno != EINTR && errno != EAGAIN)) closeFd(fd);
        }
    }
    closeFd(inP[1]);
    closeFd(outP[0]);
    closeFd(errP[0]);
    res.status = waitFor(pid);
    return res;
}

#endif   // !_WIN32

// Turns a filesystem failure into a plain sentence.
[[noreturn]] void pathFailure(const std::string& what, const std::string& path, int line) {
    err("Could not " + what + " \"" + path + "\".", line);
}

// Does the name fit the pattern?  * stands for any run of characters (even none), ? for exactly one.
bool wildMatch(const std::string& p, const std::string& s) {
    size_t pi = 0, si = 0, star = std::string::npos, mark = 0;
    while (si < s.size()) {
        if (pi < p.size() && p[pi] == '*') { star = pi++; mark = si; }
        else if (pi < p.size() && (p[pi] == '?' || p[pi] == s[si])) { ++pi; ++si; }
        else if (star != std::string::npos) { pi = star + 1; si = ++mark; }   // let the last * swallow one more character
        else return false;
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

} // namespace

// ---------------------------------------------------------------- the built-in functions

void Interpreter::registerSystemBuiltins() {
    auto def = [this](const char* name, int mn, int mx, BuiltinFn fn) { builtins[name] = Builtin{mn, mx, std::move(fn)}; };
    using Args = std::vector<Value>;

    // ------------------------------------------------ the program and its arguments
    def("arguments", 0, 0, [](Interpreter& in, Args&, int) {
        Value out = Value::List();
        for (const auto& s : in.programArgs) out.itemsw().push_back(Value::Str(s));
        return out;
    });
    def("program_name", 0, 0, [](Interpreter& in, Args&, int) { return Value::Str(in.programName); });
    // v0.0.8: parse_arguments() sorts arguments() into flags and plain words.
    //   wst tool.wst --name=Alex --verbose report.txt
    //   -> { flags: { name: "Alex"; verbose: true; }; positional: ["report.txt"]; }
    // A word starting with "--" is a flag. "--key=value" gives that flag a value; "--key" alone
    // (nothing after it) is simply true. Every other word is a plain, positional word.
    def("parse_arguments", 0, 0, [](Interpreter& in, Args&, int) {
        Value flags = Value::Dict();
        Value positional = Value::List();
        for (const auto& w : in.programArgs) {
            if (!(w.size() > 2 && w[0] == '-' && w[1] == '-')) { positional.itemsw().push_back(Value::Str(w)); continue; }
            std::string body = w.substr(2);
            size_t eq = body.find('=');
            if (eq == std::string::npos) flags.dictSet(body, Value::Bool(true));
            else flags.dictSet(body.substr(0, eq), Value::Str(body.substr(eq + 1)));
        }
        Value out = Value::Dict();
        out.dictSet("flags", flags);
        out.dictSet("positional", positional);
        return out;
    });

    def("set_exit_status", 1, 1, [](Interpreter& in, Args& a, int ln) {
        long long n = needInt(a[0], "set_exit_status", ln);
        if (n < 0 || n > 255) err("'set_exit_status' needs a number from 0 to 255, but got " + numberToString(static_cast<double>(n)) + ".", ln);
        in.exitStatus = static_cast<int>(n);
        return Value();
    });

    // ------------------------------------------------ standard input and output as streams
    // read_line() gives the next line, or "nothing" when there is no more input.
    def("read_line", 0, 0, [](Interpreter&, Args&, int) {
        std::cout.flush();
        std::string line;
        if (!std::getline(std::cin, line)) return Value();
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return Value::Str(line);
    });
    // read_input() gives everything that is left, as one piece of text (empty text if nothing is left).
    def("read_input", 0, 0, [](Interpreter&, Args&, int) {
        std::cout.flush();
        std::string all((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        return Value::Str(all);
    });
    def("show_error", 0, -1, [](Interpreter&, Args& a, int) {
        std::string line;
        for (size_t i = 0; i < a.size(); ++i) {
            if (i) line += " ";
            line += a[i].toString();
        }
        std::cout.flush();
        std::cerr << line << '\n';
        std::cerr.flush();
        return Value();
    });

    // ------------------------------------------------ running other programs
#ifndef _WIN32
    // run("ls -l")                    text goes through the shell, so pipes and quotes work as in a terminal
    // run(["ls", "-l", $folder])      a list runs the program directly: every item is exactly one argument
    // run("sort", "b\na\n")           the optional second value is typed into the program as its input
    // The answer is a dictionary:  { output: ...; errors: ...; status: 0; ok: true; }
    def("run", 1, 2, [](Interpreter&, Args& a, int ln) {
        if (Interpreter::journaling)
            err("'run' cannot be used inside a transaction, because what another program does cannot be undone.", ln);
        Command cmd = commandFrom(a[0], "run", ln);
        std::string input;
        const std::string* inp = nullptr;
        if (a.size() > 1) { input = needText(a[1], "run", ln); inp = &input; }
        Finished f = spawn(cmd, inp, true, ln);
        Value d = Value::Dict();
        d.dictSet("output", Value::Str(f.out));
        d.dictSet("errors", Value::Str(f.errors));
        d.dictSet("status", Value::Num(f.status));
        d.dictSet("ok", Value::Bool(f.status == 0));
        return d;
    });
    // run_live(...) lets the program talk to the screen and keyboard directly. Gives back its status number.
    def("run_live", 1, 1, [](Interpreter&, Args& a, int ln) {
        if (Interpreter::journaling)
            err("'run_live' cannot be used inside a transaction, because what another program does cannot be undone.", ln);
        Command cmd = commandFrom(a[0], "run_live", ln);
        return Value::Num(spawn(cmd, nullptr, false, ln).status);
    });
#endif

    // ------------------------------------------------ folders
    def("list_files", 1, 1, [](Interpreter&, Args& a, int ln) {
        std::string path = a[0].toString();
        std::vector<std::string> names;
        std::error_code ec;
        bool ok = fs::is_directory(path, ec) && !ec;
        if (ok) {
            try {
                for (const auto& entry : fs::directory_iterator(path)) names.push_back(entry.path().filename().string());
            } catch (const fs::filesystem_error&) { ok = false; }
        }
        if (!ok) err("Could not read the folder \"" + path + "\". Does it exist, and is it a folder?", ln);
        std::sort(names.begin(), names.end());
        Value out = Value::List();
        for (auto& n : names) out.itemsw().push_back(Value::Str(n));
        return out;
    });
    // glob("sprites/*.png") gives the paths that match, in alphabetical order. * stands for any run of characters
    // (even none) and ? for exactly one character. Wildcards are only allowed in the last part of the path.
    // A name that starts with a dot only matches when the last part of the pattern starts with a dot too (as in a shell).
    // A folder that does not exist simply matches nothing.
    def("glob", 1, 1, [](Interpreter&, Args& a, int ln) {
        std::string pattern = a[0].toString();
        size_t slash = pattern.find_last_of('/');
        std::string dir = slash == std::string::npos ? "" : pattern.substr(0, slash + 1);   // keeps the trailing '/'
        std::string last = slash == std::string::npos ? pattern : pattern.substr(slash + 1);
        if (dir.find_first_of("*?") != std::string::npos)
            err("'glob' only allows * and ? in the last part of the path, like \"sprites/*.png\".", ln);
        Value out = Value::List();
        if (last.empty()) return out;
        std::error_code ec;
        if (last.find_first_of("*?") == std::string::npos) {   // no wildcard: the path itself, if it exists
            if (fs::exists(pattern, ec) && !ec) out.itemsw().push_back(Value::Str(pattern));
            return out;
        }
        std::string where = dir.empty() ? "." : dir;
        if (!fs::is_directory(where, ec) || ec) return out;
        std::vector<std::string> names;
        try {
            for (const auto& entry : fs::directory_iterator(where)) {
                std::string n = entry.path().filename().string();
                if (n.empty() || (n[0] == '.' && last[0] != '.')) continue;
                if (wildMatch(last, n)) names.push_back(n);
            }
        } catch (const fs::filesystem_error&) {}
        std::sort(names.begin(), names.end());
        for (auto& n : names) out.itemsw().push_back(Value::Str(dir + n));
        return out;
    });
    def("is_file", 1, 1, [](Interpreter&, Args& a, int) {
        std::error_code ec;
        return Value::Bool(fs::is_regular_file(a[0].toString(), ec) && !ec);
    });
    def("is_folder", 1, 1, [](Interpreter&, Args& a, int) {
        std::error_code ec;
        return Value::Bool(fs::is_directory(a[0].toString(), ec) && !ec);
    });
    def("path_exists", 1, 1, [](Interpreter&, Args& a, int) {
        std::error_code ec;
        return Value::Bool(fs::exists(a[0].toString(), ec) && !ec);
    });
    def("file_size", 1, 1, [](Interpreter&, Args& a, int ln) {
        std::string path = a[0].toString();
        std::error_code ec;
        if (!fs::is_regular_file(path, ec) || ec) err("Could not get the size of \"" + path + "\". Is it a file that exists?", ln);
        auto n = fs::file_size(path, ec);
        if (ec) pathFailure("get the size of", path, ln);
        return Value::Num(static_cast<double>(n));
    });
    def("file_modified", 1, 1, [](Interpreter&, Args& a, int ln) {
        std::string path = a[0].toString();
        double t = modifiedTime(path);
        if (t < 0) err("Could not get the date of \"" + path + "\". Does it exist?", ln);
        return Value::Num(t);
    });
    def("make_folder", 1, 1, [](Interpreter& in, Args& a, int ln) {
        std::string path = a[0].toString();
        std::error_code ec;
        if (path.empty()) err("'make_folder' needs the name of a folder, but the text is empty.", ln);
        if (fs::exists(path, ec) && !fs::is_directory(path, ec))
            err("Could not make the folder \"" + path + "\", because a file with that name already exists.", ln);
        std::vector<std::string> created;   // inside a transaction: which of the folders on the way are new
        if (Interpreter::journaling) {
            std::vector<std::string> missing;
            for (fs::path q = Interpreter::txAbsolute(path); !q.empty() && !fs::exists(q, ec); q = q.parent_path()) {
                missing.push_back(q.string());
                if (q == q.parent_path()) break;
            }
            created.assign(missing.rbegin(), missing.rend());   // the outermost first
        }
        fs::create_directories(path, ec);
        if (ec) err("Could not make the folder \"" + path + "\". Is the folder it should go in writable?", ln);
        if (Interpreter::journaling) in.txNoteMakeFolder(created);
        return Value();
    });
    def("delete_folder", 1, 1, [](Interpreter& in, Args& a, int ln) {
        std::string path = a[0].toString();
        std::error_code ec;
        if (!fs::is_directory(path, ec) || ec) err("Could not delete the folder \"" + path + "\". Does it exist, and is it a folder?", ln);
        if (!fs::remove(path, ec) || ec) err("Could not delete the folder \"" + path + "\". A folder must be empty before it can be deleted.", ln);
        if (Interpreter::journaling) in.txNoteDeleteFolder(path);
        return Value();
    });
    def("rename_file", 2, 2, [](Interpreter& in, Args& a, int ln) {
        std::string from = a[0].toString(), to = a[1].toString();
        std::error_code ec;
        bool replacedFolder = false;
        if (Interpreter::journaling) {   // a file that is renamed over is replaced, so keep a copy of it
            replacedFolder = fs::is_directory(to, ec);
            if (!replacedFolder) in.txBackupFile(to, ln);
        }
        fs::rename(from, to, ec);
        if (ec) err("Could not rename \"" + from + "\" to \"" + to + "\". Does the first one exist?", ln);
        if (Interpreter::journaling) in.txNoteRename(from, to, replacedFolder);
        return Value();
    });
    def("copy_file", 2, 2, [](Interpreter& in, Args& a, int ln) {
        std::string from = a[0].toString(), to = a[1].toString();
        std::error_code ec;
        if (!fs::is_regular_file(from, ec) || ec) err("Could not copy \"" + from + "\". Is it a file that exists?", ln);
        if (Interpreter::journaling) in.txBackupFile(to, ln);
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        if (ec) err("Could not copy \"" + from + "\" to \"" + to + "\". Is the place it should go writable?", ln);
        return Value();
    });
    def("current_folder", 0, 0, [](Interpreter&, Args&, int ln) {
        std::error_code ec;
        std::string p = fs::current_path(ec).string();
        if (ec) err("Could not find out which folder the program is in.", ln);
        return Value::Str(p);
    });
    def("change_folder", 1, 1, [](Interpreter& in, Args& a, int ln) {
        std::string path = a[0].toString();
        std::error_code ec;
        std::string before;
        if (Interpreter::journaling) before = fs::current_path(ec).string();
        fs::current_path(path, ec);
        if (ec) err("Could not move into the folder \"" + path + "\". Does it exist?", ln);
        if (Interpreter::journaling) in.txNoteChangeFolder(before);
        return Value();
    });

    // ------------------------------------------------ taking paths apart and putting them together
    def("join_path", 1, -1, [](Interpreter&, Args& a, int) { return Value::Str(joinPaths(a)); });
    def("file_name", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(nameOf(a[0].toString())); });
    def("folder_of", 1, 1, [](Interpreter&, Args& a, int) { return Value::Str(folderOf(a[0].toString())); });
    def("file_extension", 1, 1, [](Interpreter&, Args& a, int) {
        std::string n = nameOf(a[0].toString());
        size_t dot = n.rfind('.');
        if (dot == std::string::npos || dot == 0) return Value::Str("");   // no dot, or a hidden file like ".profile"
        return Value::Str(n.substr(dot + 1));
    });
    // v0.0.8: mime_type(path) guesses the MIME type from the file's extension (not its contents).
    def("mime_type", 1, 1, [](Interpreter&, Args& a, int) {
        std::string n = nameOf(a[0].toString());
        size_t dot = n.rfind('.');
        std::string ext = (dot == std::string::npos || dot == 0) ? "" : n.substr(dot + 1);
        return Value::Str(mimeForExtension(ext));
    });
}

} // namespace wst
