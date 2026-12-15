# Tasks: cooperative coroutines

*Added in v0.0.4.*

A **task** is a function that can pause itself with `yield` and be picked back up later
with `resume`. wst's tasks are strictly cooperative — only one piece of wst code is ever
actually running at a time, handed off like a baton. There is no real parallelism and
nothing to synchronize yourself: no locks, no race conditions, nothing to think about
beyond the control flow itself.

(Under the hood, each task runs on its own native thread so that `yield` can suspend
execution in the middle of arbitrarily deep function calls, but the interpreter only
ever lets one thread hold the baton at a time.)

## Basics

```wst
function counter $n {
    for each $i from 1 to $n {
        yield $i;
    }
    return "done";
}

$t = new_task("counter", 3);
show resume($t);   # 1
show resume($t);   # 2
show resume($t);   # 3
show resume($t);   # "done" -- the function's own return value
```

- `new_task(name, ...args)` creates a task from a function (built-in or user-defined)
  and the arguments to call it with. The task does not start running yet.
- `resume(task)` runs the task until its next `yield`, or until it returns, and gives
  back whatever was yielded (or returned).
- `resume(task, value)` also *sends* a value in: it becomes the result of the `yield`
  expression the task is currently paused at.
- `yield value;` (or `$x = yield value;`, or bare `yield;`) pauses the current task and
  hands `value` to whoever called `resume`.
- Resuming a task that has already finished, or one that is currently running (a task
  cannot resume itself, or whichever task resumed it), is a runtime error.
- If a task raises an error (or calls `quit()`), that error is re-raised in whoever
  called `resume` on it.

## Looping over a task

`for each` can iterate a task directly — each round resumes it once:

```wst
$t = new_task("counter", 3);
for each $x in $t {
    show $x;    # 1, then 2, then 3 (the final "done" is not visited — a return value is not an item)
}
```

## Status and draining

```wst
task_done($t)      # true once the task has returned
task_status($t)    # "ready" | "waiting" | "running" | "finished" | "failed"
collect($t)         # runs the task to completion, gathering every yielded value into a list
collect($t, 5)       # ...but stops after 5 yields
```

## Running several tasks side by side

`run_all(list_of_tasks)` takes turns resuming every task in the list — each one runs
until its own next `yield` — until all of them have finished, then gives back a list of
their return values in the same order:

```wst
$a = new_task("counter", 2);
$b = new_task("counter", 2);
show run_all([$a, $b]);   # [the return value of $a, the return value of $b]
```

## Notes

- Tasks that are still paused when the program ends are unwound cleanly so their threads
  can exit.
- Tasks run with a smaller call-depth budget than the main program (200 nested calls
  instead of 1000), since each one gets its own native thread stack.
