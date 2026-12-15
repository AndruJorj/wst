# Standard library reference

This covers the general-purpose built-in functions: math, text, conversion, lists and
dictionaries, functions-as-values, and basic file/console I/O. The GUI helpers
(`get_input`, `set_input`, `set_text`) are listed here too, since they're part of the
same core library; the GUI tag syntax itself is in
[gui-and-terminal.md](gui-and-terminal.md), along with the terminal/game library.
Cooperative tasks (`new_task`, `resume`, `yield`, ...) have their own page:
[tasks.md](tasks.md). Command-line arguments, running other programs, and the
filesystem functions are in [cli-and-system.md](cli-and-system.md).

Arguments shown in `[brackets]` are optional.

Every function below that comes from v0.0.1 (marked **legacy**) is a reserved name — a
program cannot define its own function with that name. Everything else can be shadowed
by a same-named function in your own program; see
[language-guide.md](language-guide.md#legacy-built-in-names).

## Math

| Function | legacy? | Description |
|---|---|---|
| `round(x [, places])` | yes | Rounds to the nearest whole number, or to `places` decimal places |
| `floor(x)` | yes | Rounds down |
| `ceil(x)` | yes | Rounds up |
| `abs(x)` | yes | Absolute value |
| `sqrt(x)` | yes | Square root (`x` must not be negative) |
| `sin(x)` `cos(x)` `tan(x)` | yes | Trigonometric functions (radians) |
| `asin(x)` `acos(x)` | no | Inverse sine/cosine; `x` must be from -1 to 1 |
| `atan(x)` | no | Inverse tangent |
| `atan2(y, x)` | no | Two-argument inverse tangent |
| `exp(x)` | yes | *e* raised to `x` |
| `log(x)` | yes | Natural logarithm (`x` must be greater than 0) |
| `log10(x)` | yes | Base-10 logarithm |
| `pi()` | yes | 3.14159265358979323846 |
| `max(a, b, ...)` / `max(list)` | yes | The largest value |
| `min(a, b, ...)` / `min(list)` | yes | The smallest value |
| `sum(list)` | yes | Adds every number in a list |
| `average(list)` | yes | The mean of a non-empty list |
| `product(list)` | no | Multiplies every number in a list |
| `clamp(x, lo, hi)` | no | Restricts `x` to the range `lo` to `hi` |
| `sign(x)` | no | `1`, `-1`, or `0` |
| `fixed(x, places)` | no | `x` as text with exactly `places` decimal digits (e.g. for money) |
| `random()` | yes | A random number from 0 up to (not including) 1 |
| `random(lo, hi)` | yes | A random **whole** number from `lo` to `hi`, inclusive |
| `random_seed(n)` | no | Makes `random` / `random_item` / `shuffle` repeat the same sequence |
| `milliseconds()` | no | Milliseconds since the program started — subtract two readings to time something |

## Text

| Function | legacy? | Description |
|---|---|---|
| `uppercase(s)` / `lowercase(s)` | yes | Case conversion |
| `capitalize(s)` | no | Upper-cases only the first character |
| `trim(s)` | yes | Removes leading/trailing whitespace |
| `length(x)` | yes | Byte length of text, or item count of a list/dictionary |
| `contains(x, v)` | yes | Substring test (text), membership test (list), or key test (dictionary) |
| `starts_with(s, p)` / `ends_with(s, p)` | yes | Prefix / suffix test |
| `split(s, delim)` | yes | Splits text into a list on an exact delimiter |
| `join(list [, delim])` | yes | Joins a list into text (default delimiter is `""`) |
| `replace(s, target, rep)` | yes | Replaces every occurrence of `target` |
| `slice(x, start [, end])` / `substring(...)` | yes | A 1-based, inclusive sub-range of text or a list |
| `find(x, target)` | yes | 1-based position of the first match, or `0` if not found |
| `pad_left(s, width [, fill])` / `pad_right(...)` | no | Pads text to a minimum width (default fill is a space) |
| `lines(s)` | no | Splits text into a list of lines (handles `\r\n`) |
| `words(s)` | no | Splits text on whitespace |
| `char_code(s)` | no | The character code of the first character |
| `char_from(code)` | no | The one-character string for a code from 1 to 127 |

## Conversion

| Function | legacy? | Description |
|---|---|---|
| `text(x)` | yes | Converts any value to text (the same text `show` would print) |
| `number(x)` | yes | Parses text (or converts a boolean) to a number; errors on invalid text |
| `type_of(x)` | yes | `"number"`, `"string"`, `"boolean"`, `"list"`, `"dictionary"`, `"task"`, or `"nothing"` |

## Lists and dictionaries

| Function | legacy? | Description |
|---|---|---|
| `sort(list)` | yes | Ascending: numbers first, then text, both in natural order |
| `sort_by(list_of_dicts, key)` | no | Sorts records by one of their dictionary keys |
| `reverse(x)` | yes | Reverses a list or a piece of text |
| `range([from,] to [, by])` | yes | A list of numbers; `from` defaults to 1, `by` defaults to ±1 |
| `keys(dict)` | yes | A list of a dictionary's keys, in insertion order |
| `values(dict)` | yes | A list of a dictionary's values |
| `pairs(dict)` | no | `[[key, value], ...]` — handy for looping over both at once |
| `first(x)` / `last(x)` | no | The first/last item of a non-empty list, or character of non-empty text |
| `unique(list)` | no | Removes duplicate items, keeping the first occurrence |
| `count(x, target)` | no | Number of occurrences in text or a list |
| `is_empty(x)` | no | True for empty text/list/dictionary, or for `nothing` |
| `merge(dict1, dict2)` | no | Combines two dictionaries; keys in `dict2` win on conflict |
| `random_item(list)` | no | A random item from a non-empty list |
| `shuffle(list)` | no | A list with its items in random order |
| `take(x, n)` / `drop(x, n)` | no | The first `n` items, or everything except the first `n` (text or lists) |
| `zip(list1, list2)` | no | Pairs items up, `[[a1, b1], [a2, b2], ...]`, stopping at the shorter list |
| `numbered(list)` | no | `[[1, item1], [2, item2], ...]` — items together with their 1-based position |
| `flatten(list)` | no | Flattens one level of nested lists |

## Functions as values

wst has no anonymous functions or closures, so these all take a function's **name**, as
text, and call it on your behalf:

| Function | Description |
|---|---|
| `call(name, ...args)` | Calls the named function (user-defined or built-in) with the given arguments |
| `function_exists(name)` | True if a function with that name exists |
| `map(list, name)` | A new list made by calling `name(item)` on every item |
| `filter(list, name)` | Keeps the items for which `name(item)` returns `true` |
| `reduce(list, name [, start])` | Calls `name(total, item)` across the whole list, carrying an accumulator |
| `each(list, name)` | Calls `name(item)` on every item, for side effects (e.g. `show`-ing them) |
| `any(list, name)` | True if `name(item)` returns `true` for at least one item |
| `all(list, name)` | True if `name(item)` returns `true` for every item |

```wst
function double $x { return $x * 2; }
show map([1, 2, 3], "double");     # [2, 4, 6]
```

## Files and console I/O

| Function | legacy? | Description |
|---|---|---|
| `read file "path"` | — | An *expression* (not a function call) that reads a whole file as text |
| `write <value> to file "path";` | — | A *statement* that overwrites a file with text |
| `append <value> to file "path";` | — | A *statement* that adds text to the end of a file |
| `read_lines(path)` | no | Reads a file as a list of lines |
| `file_exists(path)` | yes | True if the path can be opened for reading |
| `delete_file(path)` | yes | Deletes a file |
| `ask([prompt])` | yes | Prints an optional prompt, then reads one line from the console |
| `ask_number([prompt])` | no | Like `ask`, but keeps re-asking until the input is a valid number |
| `show_inline(...)` | no | Like `show`, but prints no trailing newline |
| `current_time()` / `current_date()` | yes | The current local time/date as text |
| `timestamp()` | yes | Seconds since 1 January 1970 (Unix epoch) |
| `environment(name)` | yes | The value of an environment variable, or `""` if unset |
| `wait(seconds)` | yes | Pauses the program |
| `quit([code])` | yes | Ends the program immediately, with the given exit code (default: `set_exit_status`'s value, or 0) |

`quit()` cannot be caught by `try`/`catch` — it always ends the program.

## GUI helper functions

These work together with `<window>` declarations — see
[gui-and-terminal.md](gui-and-terminal.md) for the tag syntax itself.

| Function | Description |
|---|---|
| `get_input(name)` | The current text typed into the named `<input>` element |
| `set_input(name, value)` | Sets an `<input>` element's text programmatically |
| `set_text(name, value)` | Overrides what a `<text>` or `<button>` element displays |
