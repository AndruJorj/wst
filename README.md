# wst — the waste programming language

**wst** ("waste") is a small, plain-English scripting language with a CSS/HTML-flavored
syntax: variables start with `$`, properties read `name: value;`, and blocks use `{ }`.
It's implemented from scratch as a tree-walking interpreter in C++17 — no external
parser generator, no bytecode VM, just a lexer, a recursive-descent parser, and a direct
AST evaluator.

```wst
function greet $name {
    return fill "Hello, {$name}!";
}

$people = ["Ada", "Grace", "Linus"];
for each $p in $people {
    show greet($p);
}

show "Sum 1 to 10: " + sum(range(1, 10));
```

## Features

- **Plain-English control flow** — `if` / `else`, `unless`, `repeat ... times`,
  `while` / `until`, `for each ... in ...` (over lists, dictionaries, text, or counting
  ranges), `choose` / `when` / `otherwise`.
- **Functions** with default parameter values, recursion, and no anonymous-function
  footguns — behavior is passed around by function name (`map`, `filter`, `reduce`,
  `each`, `any`, `all`, `call`).
- **Error handling** with `try` / `catch` / `throw`.
- **String interpolation**: `` fill "Hello, {$name}! You have {length($items)} items." ``
- **List-building comprehensions**: `for each $n in $list where $n > 1 give $n * 2`
- **Cooperative coroutines ("tasks")** — `new_task`, `resume`, `yield`, `collect`,
  `run_all` — real generator-style control flow with no callbacks.
- **A built-in text-mode GUI** — declare `<window>` blocks with `<button>`, `<input>`
  and `<text>` elements, driven entirely from the terminal (no graphics library
  required, works over SSH).
- **A terminal/game library** (Linux/macOS) — instant key input, ANSI styles written as
  plain words (`"bold red on black"`), and a flicker-free double-buffered screen, for
  building real-time terminal games.
- **A system library** — command-line arguments, reading/writing files, running
  external programs, and walking the filesystem.
- **130+ built-in functions** across math, text, lists, dictionaries, conversions, and
  I/O — see the [standard library reference](docs/standard-library.md).
- An interactive REPL, a one-shot `wst -e "..."` mode, and a `--check` mode for
  syntax-only validation.

## Installing

### Requirements

- A C++17 compiler (`g++`, `clang++`, or MSVC)
- POSIX threads — used by wst's cooperative tasks
- Linux or macOS for the full experience. The core language, standard library, and
  text-mode GUI all build and run anywhere C++17 and CMake do; the terminal/game
  library (`instant_keys`, `get_key`, the screen buffer, etc.) is Linux/Unix/macOS only
  and is not yet ported to Windows.

### Build with the bundled script (Linux/macOS)

```bash
git clone https://github.com/<you>/wst.git
cd wst
./build.sh              # builds ./wst
./build.sh test         # builds, then runs the test suite
./build.sh install      # builds, then copies wst to ~/.local/bin
```

### Build with CMake (any platform)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/wst             # or build\wst.exe on Windows
```

## Using it

```bash
wst                        # start the interactive prompt
wst program.wst arg1 arg2  # run a program (read the extra words with arguments())
wst --check program.wst    # check for syntax errors without running it
wst -e "show 1 + 2;"       # run a snippet of code
wst --version              # show the version
```

Try it against the bundled examples:

```bash
./wst examples/hello.wst
./wst examples/fizzbuzz.wst
./wst examples/tasks_demo.wst
./wst examples/guess_the_number.wst   # interactive
./wst examples/gui_counter.wst        # the text-mode GUI
```

## Documentation

| | |
|---|---|
| [Language guide](docs/language-guide.md) | Syntax and semantics: variables, types, operators, control flow, functions, error handling, modules |
| [Standard library](docs/standard-library.md) | Every general-purpose built-in function, by category |
| [Tasks](docs/tasks.md) | Cooperative coroutines: `new_task`, `resume`, `yield` |
| [GUI and terminal](docs/gui-and-terminal.md) | The text-mode `<window>` GUI, and the terminal/game library |
| [CLI and system](docs/cli-and-system.md) | Command-line usage, the REPL, and the system library (`run`, filesystem, etc.) |
| [Changelog](CHANGELOG.md) | What was added in each version, v0.0.1 through v0.0.7 |

## Project status

Current version: **v0.0.7**. wst has one hard design rule across every release: a
program that worked on an earlier version keeps working, identically, on every later
one — new versions only add, they never remove or change existing behavior. See
[CHANGELOG.md](CHANGELOG.md) for the full version history.

## Testing

```bash
./build.sh test
```

runs the smoke-test suite under `tests/` against the compiled binary and diffs each
program's actual output against its expected output.

## Contributing

Issues and pull requests are welcome. Please keep the project's one hard rule in mind:
nothing in an existing `.wst` program should ever start behaving differently because of
a later change — additions only.

## License

[MIT](LICENSE)
