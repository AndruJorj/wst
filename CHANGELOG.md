# Changelog

All notable changes to wst are recorded here, release by release. wst has one hard
rule across every release: programs that worked on an earlier version keep working
identically on every later one. Nothing below removes or changes existing behavior —
each version only adds.

## v0.0.7

- Hexadecimal integer literals: `0xFF`, `0X10`.
- Scientific notation for numbers: `6.02e23`, `2e-3`.

## v0.0.6 — the system library

- `arguments()` and `program_name()` — the words typed after the program name, and the
  program's own file name.
- `set_exit_status(n)` — the exit code the program gives back to the shell; `quit()`
  now uses it as its default code.
- `read_line()` and `read_input()` — reading standard input as lines or as one block of text.
- `show_error(...)` — like `show`, but writes to the error stream.
- `run(command)` / `run_live(command)` — running external programs, either capturing
  their output or sharing the screen and keyboard with them (Linux/macOS only).
- A full set of filesystem functions: `list_files`, `is_file`, `is_folder`, `path_exists`,
  `file_size`, `file_modified`, `make_folder`, `delete_folder`, `rename_file`, `copy_file`,
  `current_folder`, `change_folder`, `join_path`, `file_name`, `folder_of`, `file_extension`.

## v0.0.5 — the terminal and game library

- Instant, unbuffered key input: `instant_keys(true)`, `get_key([seconds])`.
- A screen you draw on, double-buffered so redraws never flicker: `clear_screen`, `put`,
  `fill_box`, `box`, `draw_screen`.
- `fullscreen(true)` for a dedicated alternate screen with a hidden cursor, restored
  automatically on exit, on an error, or on Ctrl+C.
- Terminal styles written as plain words, like CSS: `paint("Danger!", "bold red on black")`.
- `terminal_size()`, `is_terminal()`, `cursor_to`, `text_width`, `hide_cursor`, `show_cursor`, `bell`.
- `milliseconds()` and `random_seed(n)`.

## v0.0.4 — list-building loops and cooperative tasks

- List-building comprehensions: `for each $n in $list where $n > 1 give $n * 2`, and a
  counting form: `for each $i from 1 to 10 by 2 give $i`.
- Counting loops as statements: `for each $i from 1 to 10 { ... }`, and `where` filters
  on an ordinary `for each ... in ...` loop.
- Cooperative coroutines ("tasks"): `new_task`, `resume`, `yield`, `task_done`,
  `task_status`, `collect`, `run_all`. A task can also be looped over directly with `for each`.
- Higher-order helpers: `each`, `any`, `all`, `take`, `drop`, `zip`, `numbered`, `flatten`.

## v0.0.3 — text interpolation

- `fill "Hello, {$name}! You have { length($items) } items."` — drops the value of any
  expression into text wrapped in `{ }`. Ordinary `"..."` text is never touched; only text
  explicitly marked with `fill` is scanned for `{ }`.

## v0.0.2 — control flow, functions as values, and 33 new functions

- `unless` / `until` (inverted `if` / `while`), `choose` / `when` / `otherwise`,
  `increase` / `decrease`, `insert ... into ... at ...`, and `use "file.wst";` for loading
  other files.
- Default parameter values on functions: `function greet $name, $greeting = "Hello" { ... }`.
- The conditional expression `if <cond> then <a> else <b>`.
- Functions as values, passed by name: `call`, `function_exists`, `map`, `filter`,
  `reduce`, `sort_by`.
- 27 further functions across lists, text and math: `first`, `last`, `unique`, `count`,
  `is_empty`, `merge`, `pairs`, `random_item`, `shuffle`, `capitalize`, `pad_left`,
  `pad_right`, `lines`, `words`, `char_code`, `char_from`, `clamp`, `sign`, `product`,
  `atan`, `atan2`, `asin`, `acos`, `fixed`, `show_inline`, `ask_number`, `read_lines`.

## v0.0.1 — initial release

- Core language: variables (`$name`), `show`, `if` / `else`, `repeat ... times`, `while`,
  `for each ... in ...`, `stop` / `skip`, `function` / `return`, `try` / `catch`, `throw`,
  `write` / `append ... to file ...`, `add` / `remove`, `global`.
- Data types: numbers, text, booleans, lists, dictionaries, and `nothing`.
- A built-in text-mode GUI: `<window>` blocks with `<button>`, `<input>` and `<text>`
  elements, driven entirely from the terminal.
- A standard library of math, text, list, dictionary, conversion and file functions, plus
  the GUI helpers `get_input`, `set_input`, `set_text`.
- An interactive REPL, `wst program.wst`, `wst -e "code"`, and `wst --check file.wst`.

[Unreleased]: this file is updated as part of each release; see the project's issue
tracker and pull requests for work in progress.
