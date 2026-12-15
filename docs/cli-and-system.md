# Running wst, and the system library

## Command line

```
wst                      start the interactive prompt
wst program.wst [words]  run a program (it can read the words with arguments())
wst --check file.wst     check a program for syntax errors without running it
wst -e "show 1 + 2;"     run a snippet of code
wst --version            show the version
wst --help               show this help
```

Any words after the program's filename become its arguments, readable with
`arguments()`.

## The interactive prompt (REPL)

Running `wst` with no file starts a prompt. Type wst code and press Enter; a bare
expression shows its value (it's silently rewritten as `show <expression>;`).
Multi-line blocks (`if ... {`, `function ... {`, etc.) are detected automatically and
the prompt changes to `...>` until the block is complete. Type `help` for a short
reminder, and `quit` or `exit` to leave.

## The system library (v0.0.6)

### The program itself

| Function | Description |
|---|---|
| `arguments()` | A list of the words typed after the program's filename |
| `program_name()` | The program's own file name (`""` for `-e` snippets and the REPL) |
| `set_exit_status(n)` | Sets the exit code (0–255) the program will give the shell when it ends; also becomes `quit()`'s default code |

### Standard input and output as streams

| Function | Description |
|---|---|
| `read_line()` | The next line of input, or `nothing` once input has ended |
| `read_input()` | Everything left of the input, as one piece of text |
| `show_error(...)` | Like `show`, but writes to the error stream instead of standard output |

### Running other programs

*Linux and macOS only.*

```wst
$result = run("ls -l");                     # text goes through the shell: pipes, quotes, etc. all work
$result = run(["ls", "-l", $folder]);       # a list runs the program directly, no shell, no quoting problems
$result = run("sort", "banana\napple\n");   # the optional second argument is piped in as the program's input
# $result is { output: "..."; errors: "..."; status: 0; ok: true; }

run_live("top");    # shares the screen and keyboard directly with the program; gives back its exit status
```

### Files and folders

| Function | Description |
|---|---|
| `list_files(path)` | A sorted list of the names inside a folder |
| `is_file(path)` / `is_folder(path)` / `path_exists(path)` | What kind of thing is at a path |
| `file_size(path)` | Size in bytes |
| `file_modified(path)` | Last-modified time, in the same units as `timestamp()` |
| `make_folder(path)` | Creates a folder (and any missing parent folders) |
| `delete_folder(path)` | Deletes an empty folder |
| `rename_file(from, to)` / `copy_file(from, to)` | Renames or copies (overwriting an existing destination) |
| `current_folder()` / `change_folder(path)` | Reads or changes the program's working directory |
| `join_path(...)` | Joins path pieces together sensibly (`join_path("a", "/b")` → `"a/b"`) |
| `file_name(path)` | The last path component (`"a/b/c.txt"` → `"c.txt"`) |
| `folder_of(path)` | Everything except the last path component |
| `file_extension(path)` | The extension without its dot, or `""` if there isn't one |
