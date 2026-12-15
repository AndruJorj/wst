# The GUI and terminal/game libraries

## The text-mode GUI

wst has a built-in GUI system, declared with CSS/HTML-flavored `<window>` tags — but
it is honest about what it actually is: a **text-mode** GUI. Windows are drawn with
plain characters directly in your terminal, and you "click" a button or focus an input
by typing the number shown next to it and pressing Enter. Every language feature below
(windows, elements, properties, event handlers) works exactly the way it would with a
graphical backend — only the drawing is simple ASCII boxes, which makes it something
you can run anywhere, with no graphics library at all.

```wst
$count = 0;

<window main>
    size { width: 400px; }
    title { text: "Counter"; }
    body {
        <text name="display">"Count: 0"</text>
        <button name="inc">"Add one"
            on_press: {
                increase $count;
                set_text("display", fill "Count: {$count}");
            }
        </button>
        <button name="quit_btn">"Quit"
            on_press: { close window "main"; }
        </button>
    }
</window>
```

Running this (see `examples/gui_counter.wst`) draws exactly this:

```
+----------------------------------------------------+
|                      Counter                       |
+----------------------------------------------------+
| Count: 0                                           |
| [1] Add one                                        |
| [2] Quit                                           |
+----------------------------------------------------+
Type a number to use it, or q to quit:
```

Typing `1` and pressing Enter fires `inc`'s `on_press` handler; typing `2` closes the
window. Typing `q` always quits, whatever is on screen.

### Structure

A window is declared with `<window name>` (or `<window name="name">`) and closed with
`</window>`. Inside, three blocks are recognized:

- `size { width: 400px; }` — the window's width is used to size the drawn box
  (clamped between 30 and 76 characters).
- `title { text: "..."; }` — the window's title (`name: "...";` also works).
- `body { ... }` — the elements inside the window.

A program's **first declared window opens automatically** once the program's top-level
statements finish running, if nothing explicitly opened a window already. You can also
open and close windows yourself:

```wst
open window "main";
close window "main";
```

Multiple windows can be open at once; all of them are drawn, one after another, every
time the display refreshes.

### Elements

Three tags are supported inside `body { }`: `<button>`, `<input>`, and `<text>` (the
alias `<label>` also works, and is treated identically to `<text>`).

```wst
<button name="go">Click me
    on_press: { show "clicked"; }
</button>

<input name="box" placeholder="type here" />

<text>Plain label text</text>
```

- `name="..."` identifies the element so you can refer to it from `get_input`,
  `set_input` and `set_text`. It is the only attribute recognized directly in the
  opening tag; any other `key="value"` there is read as an ordinary property.
- An element can be self-closed with `/>` (as `<input ... />` above) if it has no
  content.
- Inside the tag, `key: value;` sets a property (`text:`, `label:`, `value:`,
  `placeholder:`, and so on). A bare `"quoted string"` or `$variable` also sets the
  `text` property directly, and any other free text is taken literally as the `text`
  property too — **but free text containing a bare `:` is parsed as a `key: value;`
  property, not as literal text**, so when in doubt, wrap element text in quotes.
- `on_press:` (for `<button>`) and `on_submit:` (for `<input>`, fired after the user
  types a value) attach an event handler — either a `{ ... }` block or a single
  statement.
### Driving elements from code

```wst
get_input("box")              # the current text typed into an <input name="box">
set_input("box", "hello")     # sets it programmatically
set_text("display", "new label")   # overrides what a <text> or <button> shows
```

There is no function to read a label or button text back out — only `get_input` for an
`<input>`'s typed value. To "remember" what you last set a label to, keep it in your own
variable.

## The terminal and game library

*Added in v0.0.5. Linux, Unix and macOS only — not yet ported to Windows (the functions
below simply do not exist there; the rest of the language, including the text-mode GUI
above, is unaffected).*

This is a separate, lower-level library for building real-time terminal games (think
Tetris, Snake, or a roguelike) — raw key input, ANSI colors and a flicker-free screen
buffer.

### Keys

```wst
instant_keys(true);        # keys arrive the instant they're pressed, with nothing echoed
$key = get_key();          # waits for a key, gives back its name
$key = get_key(0.1);       # waits at most 0.1 seconds; "" if nothing was pressed -- a game-loop tick
instant_keys(false);       # back to normal line-buffered input
```

Key names: single characters (`"a"`, `"A"`, `"7"`, ...), `"space"`, `"enter"`, `"tab"`,
`"escape"`, `"backspace"`, `"up"` `"down"` `"left"` `"right"`, `"home"` `"end"`,
`"page_up"` `"page_down"`, `"delete"`, `"f1"`–`"f12"`, `"ctrl+a"`...`"ctrl+z"`, and
`"alt+x"`-style combinations.

### Styles, as plain words

Colors and attributes are written like a small CSS value, not as raw ANSI codes:

```wst
show_inline paint("Danger!", "bold red on black");
```

- The 8 standard colors (`black red green yellow blue magenta cyan white`), their
  `bright_` variants (e.g. `bright_yellow`), `gray`/`grey`, and the named extras
  `orange`, `pink`, `brown`, `purple`.
- Any 256-color terminal number (`0`–`255`), or a `#rrggbb` hex color.
- `on <color>` sets the background instead of the foreground.
- Attributes: `bold`, `dim`, `italic`, `underline`, `blink`, `reverse`, `strike`.
- `plain` / `normal` / `none` clears all styling.

Words combine freely: `"bold bright_white on blue"`.

### The screen you draw on

Nothing appears until `draw_screen()` is called — it draws everything in a single
write, and only repaints the cells that actually changed, so there is never any flicker.

```wst
clear_screen();                       # or clear_screen("on blue") to fill with a color
put(10, 5, "@", "bold green");        # x is the column, y is the row; (1, 1) is top-left
fill_box(2, 2, 20, 5, "#", "red");    # a filled rectangle
box(2, 2, 20, 5, "cyan");             # an outline made of + - |
draw_screen();
```

### The terminal itself

```wst
is_terminal()          # is stdin/stdout actually a terminal (vs. a pipe or file)?
terminal_size()        # { width: ...; height: ...; }
fullscreen(true)       # your own alternate screen, hidden cursor, instant keys -- all in one call
fullscreen(false)      # puts everything back
hide_cursor() / show_cursor()
bell()                  # the terminal bell
paint(text, style)      # wraps text in the ANSI codes for a style, as a string
cursor_to(x, y)         # the escape sequence to move the cursor, as a string (print it yourself)
text_width(text)        # character count, not byte count -- correct even for multi-byte UTF-8
```

`fullscreen(true)`, like every terminal mode this library changes, is automatically and
fully restored when the program ends — normally, on an uncaught error, after `quit()`,
or on Ctrl+C.
