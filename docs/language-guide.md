# The wst language guide

This is the full reference for the core language — everything except the standard
library (see [standard-library.md](standard-library.md)), the GUI and terminal
libraries (see [gui-and-terminal.md](gui-and-terminal.md)), and running programs from
the command line (see [cli-and-system.md](cli-and-system.md)).

wst's syntax is deliberately plain: words instead of symbols where English reads more
clearly, `$` to mark a variable, `{ }` for blocks, `;` to end a statement, and
CSS/HTML-flavored properties (`name: value;`) and tags (`<window>`) where that fits.

## Comments

```wst
# Everything from a # to the end of the line is a comment.
```

There is no block-comment syntax — only `#` to end of line.

## Variables

Every variable name starts with `$`. Variables do not need to be declared; assigning to
one creates it.

```wst
$name = "Ada";
$age = 36;
$age += 1;        # also -=  *=  /=  %=  ^=
increase $age;    # sugar for $age += 1;
decrease $age by 2;   # sugar for $age -= 2;
```

Reading a variable that has never been assigned is a runtime error, not `nothing`.

### Scope

A plain assignment inside a function creates a *local* variable. To write to a variable
from an enclosing (global) scope, declare it first:

```wst
$total = 0;

function add_to_total $n {
    global $total;
    $total += $n;
}
```

Without `global $total;`, the assignment inside the function would create a new, local
`$total` instead.

## Types

wst has seven kinds of value: `number`, `string`, `boolean`, `list`, `dictionary`,
`task` (see [tasks](tasks.md)), and `nothing` (the null value, written `nothing` in
source). There is no separate integer type — all numbers are double-precision floating
point, and a "whole number" is simply one with no fractional part.

```wst
42              # number
3.14            # number
0xFF            # number, 255 (hexadecimal, since v0.0.7)
6.02e23         # number, scientific notation (since v0.0.7)
"hello"         # string — only double quotes are recognized
true, false     # boolean
[1, 2, 3]       # list
{ a: 1; b: 2; } # dictionary — ; or , between entries
nothing         # the null value
```

A numeric literal may be followed by `px` (e.g. `400px`), which is simply dropped —
handy for GUI size properties where a CSS-like unit reads naturally.

String literals support the escapes `\n`, `\t`, `\"` and `\\`. There is no triple-quoted
or raw string form.

### Lists and dictionaries

Lists and dictionaries are indexed with `[ ]`, **1-based**, and dictionaries can also be
read and written with `.name`:

```wst
$xs = [10, 20, 30];
show $xs[1];          # 10 — not 0!
$xs[4] = 40;           # assigning exactly one past the end appends
add 50 to $xs;         # [10, 20, 30, 40, 50]

$person = { name: "Ada"; age: 36; };
show $person.name;     # "Ada"
show $person["age"];   # 36
$person.email = "ada@example.com";   # assigning a missing key creates it
remove "age" from $person;
remove 1 from $xs;     # removes by position
```

Lists and dictionaries are value types: assigning one to another variable, or passing it
to a function, copies it. There are no references or aliases.

### Equality and comparison

`==` and `!=` do a deep comparison (two lists or dictionaries are equal if their
contents are). `<`, `<=`, `>`, `>=` only work between two numbers or two strings —
comparing a boolean, list, dictionary or `nothing` with `<` is a runtime error, and
there is no chained comparison (`1 < 2 < 3` compares the boolean result of `1 < 2`
against `3`, which fails).

## Operators

| Operator | Meaning |
|---|---|
| `+` | adds numbers, concatenates strings (if either side is text), or joins two lists |
| `-` `*` `/` `%` `^` | subtract, multiply, divide, modulo, power — numbers only |
| `*` | a string times a number repeats the text that many times: `"ab" * 3` → `"ababab"` |
| `==` `!=` | deep equality |
| `<` `<=` `>` `>=` | numbers vs. numbers, or strings vs. strings |
| `and` `or` | short-circuiting, boolean operands only |
| `not` | boolean negation |
| `-` (unary) | numeric negation |

Dividing or taking `%` by zero is a runtime error (it does not produce `infinity` or
`NaN`). There are no bitwise operators.

## Control flow

```wst
if $x > 0 {
    show "positive";
} else if $x < 0 {
    show "negative";
} else {
    show "zero";
}

unless $x > 0 {       # runs the block when the condition is FALSE
    show "not positive";
} else {
    show "positive";
}

repeat 3 times {
    show "hi";
}

while $x < 10 {
    increase $x;
}

until $x >= 10 {      # runs while the condition is FALSE
    increase $x;
}
```

`stop;` and `skip;` work like `break` and `continue`, and are only valid inside a loop.

### choose / when / otherwise

```wst
choose $day {
    when "sat", "sun" {
        show "weekend";
    }
    otherwise {
        show "weekday";
    }
}
```

Each `when` can list several values (compared with `==`); the first match wins.
`otherwise` is optional.

### for each

```wst
for each $item in $list { show $item; }
for each $ch in "abc" { show $ch; }          # iterates characters
for each $key in $dict { show $key; }        # iterates keys, in insertion order

for each $n in $list where $n > 10 { show $n; }   # only runs the body when the test passes

for each $i from 1 to 10 { show $i; }             # a counting loop — no list is ever built
for each $i from 10 to 1 { show $i; }             # counts down automatically
for each $i from 1 to 10 by 2 { show $i; }        # custom step
```

`for each` can also loop over a [task](tasks.md): each round resumes the task and hands
you the value it yielded.

### List-building loops (comprehensions)

A `for each` used as a *value*, with `give`, builds a new list instead of running a
block:

```wst
$squares = for each $n in range(1, 5) give $n ^ 2;        # [1, 4, 9, 16, 25]
$big     = for each $n in $nums where $n > 10;             # keeps items that pass the test
$names   = for each $p in $people where $p.age >= 18 give $p.name;
$odds    = for each $i from 1 to 9 by 2 give $i;
```

`where` alone (no `give`) keeps the matching items themselves.

### The conditional expression

```wst
$label = if $age >= 18 then "adult" else "minor";
```

Only the chosen side is evaluated.

## Functions

```wst
function greet $name, $greeting = "Hello" {
    return fill "{$greeting}, {$name}!";
}

show greet("Ada");                 # "Hello, Ada!"
show greet("Ada", "Hi");           # "Hi, Ada!"
```

- Parameters with a default value may be left off when calling; a parameter without a
  default cannot come *after* one that has one.
- `return;` with nothing after it returns `nothing`; a function that falls off the end
  also returns `nothing`.
- Recursion works normally; calls are limited to 1000 levels deep to catch infinite
  recursion.
- There are no anonymous functions or closures. To pass behavior around, pass a
  function's *name* as text and call it with `call(name, ...)`, or use one of the
  higher-order helpers in the [standard library](standard-library.md) (`map`, `filter`,
  `reduce`, `each`, `any`, `all`, `sort_by`).
- A function can also be called without parentheses, as a command:
  `greet "Ada", "Hi";` is the same as `greet("Ada", "Hi");`.

## Error handling

```wst
try {
    $result = 10 / $divisor;
} catch $e {
    show "Something went wrong: " + $e;
}

throw "That is not allowed.";
```

`catch` always receives the error as a plain string (the default variable name is
`$error` if you write `catch { ... }` without naming one). There are no typed/classified
errors — every problem, whether it comes from the language itself or from `throw`, is
just text.

## Text interpolation

```wst
$name = "Ada";
show fill "Hello, {$name}! You have { length($name) } letters in your name.";
```

Only text written with the `fill` keyword is scanned for `{ }`; an ordinary `"..."`
string is left exactly as written, even if it contains braces. Write `\{` and `\}` for a
literal brace inside a `fill`-ed string.

## Files

```wst
$text = read file "notes.txt";
write "hello\n" to file "out.txt";
append "more\n" to file "out.txt";
```

(See [standard-library.md](standard-library.md) for `read_lines`, `file_exists`,
`delete_file`, and the filesystem functions added in v0.0.6.)

## Modules

```wst
use "helpers.wst";
```

`use` runs another `.wst` file once, in the global scope, so its functions and windows
become available to the file that used it. The same file is never loaded twice. `use`
can only appear at the top level of a program, not inside a function.

## Legacy built-in names

Every built-in function that existed in v0.0.1 is reserved — a program cannot define a
function with the same name. Every built-in added from v0.0.2 onward can be shadowed: if
your program defines its own `first` or `count`, your version wins. This means a program
written against an older version of wst never breaks because a later version added a
library function with the same name. See [standard-library.md](standard-library.md) for
which names fall into which group.
