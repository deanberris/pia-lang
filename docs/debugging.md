# Debugging Pia in gdb and lldb

A Pia program is proved before it is compiled, so it does not overflow, read out of bounds or break a contract. It can still compute the wrong thing within its contracts, and then you step through it the way you would a C program. `piac -g` writes DWARF debug info, and gdb and lldb use it to stop at lines of the `.pia` file, list its source, step, watch a local change, walk the stack, and print parameters and locals with their Pia types. That includes records, variants, slices, arrays, `simd` vectors, boxes and buffers of records. The debug info also lists the proved facts the optimiser was given.

This page debugs one small program in gdb and then in lldb. The sessions are real output, recorded on x86_64 Linux with GNU gdb 15.1 and lldb 18.1.3; on macOS lldb shows the same values at other addresses. The program is `tests/debug/shapes.pia`, and CI runs the same commands on it in gdb on Linux and in lldb on macOS (`tests/debug/debugger_test.sh`), so these sessions stay true. For how the debug info is made, see [codegen.md](codegen.md#debug-info).

## The program

`shapes.pia` exports `run`. It calls `reach` on a variant and `sum_x` on a slice of records, and `sum_x` adds up the slice's `x` fields in a loop:

<!-- example: shapes.pia -->
<!-- source: tests/debug/shapes.pia -->
```ocaml
module Shapes : Run

interface Run @abi(c) = sig
  let point = type { x : int{0..999}; y : int{0..999} }
  let shape = type | Dot of point | Empty
  let run : (k : int{0..10}) -> u32
end

let reach (s : shape) : u32 =
  match s with
  | Dot p -> p.x + p.y
  | Empty -> 0

let sum_x (ps : [point]) : int{0..999000}
  requires len ps <= 1000 =
  let t : mutable int{0..999000} = 0 in
  for i in 0 .. len ps
    invariant t <= i * 999
  do
    t <- t + ps.[i].x
  done;
  t

let run (k : int{0..10}) : u32 =
  let pts : [point; 3] = [{ x = 1; y = 2 }; { x = 3; y = 4 }; { x = 5; y = 6 }] in
  let d = reach (Dot { x = 7; y = 8 }) in
  d + sum_x pts.[0 .. 3] + k
```

`shapes_main.c` calls it:

```c
// Calls shapes.pia's `run`, the program docs/debugging.md debugs.
#include <stdint.h>
#include <stdio.h>

// int{0..10} is a u8 in C (abi.md).
uint32_t run(uint8_t k);

int main(void) {
  printf("%u\n", run(2));
  return 0;
}
```

## Building with debug info

Compile with `-g`, and with `-O0` so every line and local stays as written:

```console
$ piac --emit=obj -g -O0 -o shapes.o shapes.pia
```

Then link it as you would a C object:

```sh
cc -g -o shapes shapes_main.c shapes.o
```

On macOS, run `dsymutil shapes` to collect the debug info into `shapes.dSYM`, which lldb finds beside the binary. In Bazel, `bazel build -c dbg` passes `-g -O0` to `pia_library`, `pia_link` and `pia_object`, as it does `-g` for C and C++. `-g` never changes the code: at `-O3` the instructions are the same with and without it.

## gdb

Start it with `gdb ./shapes`.

### Source listing

`list` shows the Pia source by line, so you can pick where to stop:

```text
(gdb) list shapes.pia:14,22
14	let sum_x (ps : [point]) : int{0..999000}
15	  requires len ps <= 1000 =
16	  let t : mutable int{0..999000} = 0 in
17	  for i in 0 .. len ps
18	    invariant t <= i * 999
19	  do
20	    t <- t + ps.[i].x
21	  done;
22	  t
```

### Breakpoints

A breakpoint goes on a function by its Pia name, or on a line of the `.pia` file. `run` starts the program and stops at the first one it reaches:

```text
(gdb) break reach
Breakpoint 1 at 0x118e: file shapes.pia, line 11.
(gdb) break shapes.pia:20
Breakpoint 2 at 0x1253: file shapes.pia, line 20.
(gdb) info breakpoints
Num     Type           Disp Enb Address            What
1       breakpoint     keep y   0x000000000000118e in reach at shapes.pia:11
2       breakpoint     keep y   0x0000000000001253 in sum_x at shapes.pia:20
(gdb) run

Breakpoint 1, reach (s=...) at shapes.pia:11
11	  | Dot p -> p.x + p.y
```

### Printing values

Values print with their Pia types. `reach`'s variant `s` shows its constructor as `tag` beside the payload. `sum_x`'s `ps` is a buffer of records, which Pia keeps as one buffer per field, so it prints as each field's data pointer and the slice's length, and `ps.x[2]` reads field `x` of element 2. `info locals` shows the loop index `i` and the mutable local `t`. `ptype` gives the types, named as in the source:

```text
(gdb) print s
$1 = {tag = Dot, Dot = {x = 7, y = 8}}
(gdb) print s.Dot.x
$2 = 7
(gdb) ptype s
type = struct shape {
    enum shape.tag tag;
    struct point Dot;
}
(gdb) continue

Breakpoint 2, sum_x (ps=...) at shapes.pia:20
20	    t <- t + ps.[i].x
(gdb) info args
ps = {x = 0x7fffffffb2ee, y = 0x7fffffffb2f4, len = 3}
(gdb) info locals
i = 0
t = 0
(gdb) print ps.x[2]
$3 = 5
(gdb) print ps.y[0] + ps.y[1]
$4 = 6
(gdb) ptype ps
type = struct [point] {
    int{0..999} *x;
    int{0..999} *y;
    usize len;
}
```

### Watchpoints

`watch t` stops whenever `t` changes and prints the old and new values. Here it is set at the top of the loop's first iteration, and breakpoint 2 is deleted, so each `continue` runs one more iteration:

```text
(gdb) watch t
Hardware watchpoint 3: t
(gdb) delete 2
(gdb) continue

Hardware watchpoint 3: t

Old value = 0
New value = 1
sum_x (ps=...) at shapes.pia:17
17	  for i in 0 .. len ps
(gdb) continue

Hardware watchpoint 3: t

Old value = 1
New value = 4
sum_x (ps=...) at shapes.pia:17
17	  for i in 0 .. len ps
```

### The stack

`backtrace` shows the Pia frames. `__pia$Shapes$run` is the body of the module's `run`, and the frame below it is the C entry point `run` that `main` calls. `up` moves to the caller, whose locals are then in scope:

```text
(gdb) backtrace
#0  sum_x (ps=...) at shapes.pia:17
#1  0x00005555555553ba in __pia$Shapes$run (k=2 '\002') at shapes.pia:27
#2  0x00005555555553ec in run () at shapes.pia:24
#3  0x000055555555514b in main () at shapes_main.c:9
(gdb) up
#1  0x00005555555553ba in __pia$Shapes$run (k=2 '\002') at shapes.pia:27
27	  d + sum_x pts.[0 .. 3] + k
(gdb) info locals
d = 15
(gdb) delete
(gdb) continue
26
```

`step`, `next` and `finish` work as they do in C. `step` goes into a Pia function a line calls, and `finish` returns from it.

## lldb

Start it with `lldb ./shapes`. The commands are lldb's, and the values are the same. lldb names a scalar by its C type (`unsigned short` for an `int{0..999}`) where gdb uses the Pia type's name.

### Source listing

```text
(lldb) source list -f shapes.pia -l 14 -c 9
   14  	let sum_x (ps : [point]) : int{0..999000}
   15  	  requires len ps <= 1000 =
   16  	  let t : mutable int{0..999000} = 0 in
   17  	  for i in 0 .. len ps
   18  	    invariant t <= i * 999
   19  	  do
   20  	    t <- t + ps.[i].x
   21  	  done;
   22  	  t
   23
```

### Breakpoints

```text
(lldb) breakpoint set -n reach
Breakpoint 1: where = shapes`reach + 30 at shapes.pia:11:5, address = 0x000000000000118e
(lldb) breakpoint set -f shapes.pia -l 20
Breakpoint 2: where = shapes`sum_x + 147 at shapes.pia:20:14, address = 0x0000000000001253
(lldb) breakpoint list
Current breakpoints:
1: name = 'reach', locations = 1
  1.1: where = shapes`reach + 30 at shapes.pia:11:5, address = shapes[0x000000000000118e], unresolved, hit count = 0

2: file = 'shapes.pia', line = 20, exact_match = 0, locations = 1
  2.1: where = shapes`sum_x + 147 at shapes.pia:20:14, address = shapes[0x0000000000001253], unresolved, hit count = 0

(lldb) run
Process 3592 launched: '/home/me/shapes/shapes' (x86_64)
Process 3592 stopped
* thread #1, name = 'shapes', stop reason = breakpoint 1.1
    frame #0: 0x000055555555518e shapes`reach(s=shape @ 0x00007fffffffb282) at shapes.pia:11:5
   8
   9   	let reach (s : shape) : u32 =
   10  	  match s with
-> 11  	  | Dot p -> p.x + p.y
    	    ^
   12  	  | Empty -> 0
   13
   14  	let sum_x (ps : [point]) : int{0..999000}
```

### Printing values

`frame variable` prints every parameter and local, and `expression` evaluates an expression with them:

```text
(lldb) frame variable s
(shape) s = {
  tag = Dot
  Dot = (x = 7, y = 8)
}
(lldb) expression -- s.Dot.x
(unsigned short) $0 = 7
(lldb) continue
Process 3592 resuming
Process 3592 stopped
* thread #1, name = 'shapes', stop reason = breakpoint 2.1
    frame #0: 0x0000555555555253 shapes`sum_x(ps=[point] @ 0x00007fffffffb260) at shapes.pia:20:14
   17  	  for i in 0 .. len ps
   18  	    invariant t <= i * 999
   19  	  do
-> 20  	    t <- t + ps.[i].x
    	             ^
   21  	  done;
   22  	  t
   23
(lldb) frame variable
([point]) ps = {
  x = 0x00007fffffffb30e
  y = 0x00007fffffffb314
  len = 3
}
(unsigned long) i = 0
(unsigned int) t = 0
(lldb) expression -- ps.x[2]
(unsigned short) $1 = 5
```

### Watchpoints

lldb reports the value when you set the watchpoint, then the old and new values at each change:

```text
(lldb) watchpoint set variable t
Watchpoint created: Watchpoint 1: addr = 0x7fffffffb27c size = 4 state = enabled type = m
    declare @ '/home/me/shapes/shapes.pia:16'
    watchpoint spec = 't'
Watchpoint 1 hit:

new value: 0
(lldb) breakpoint delete 2
1 breakpoints deleted; 0 breakpoint locations disabled.
(lldb) continue

Watchpoint 1 hit:
old value: 0
new value: 1
Process 3592 resuming
Process 3592 stopped
* thread #1, name = 'shapes', stop reason = watchpoint 1
    frame #0: 0x0000555555555263 shapes`sum_x(ps=[point] @ 0x00007fffffffb260) at shapes.pia:17:3
   14  	let sum_x (ps : [point]) : int{0..999000}
   15  	  requires len ps <= 1000 =
   16  	  let t : mutable int{0..999000} = 0 in
-> 17  	  for i in 0 .. len ps
    	  ^
   18  	    invariant t <= i * 999
   19  	  do
   20  	    t <- t + ps.[i].x
(lldb) continue

Watchpoint 1 hit:
old value: 1
new value: 4
Process 3592 resuming
Process 3592 stopped
* thread #1, name = 'shapes', stop reason = watchpoint 1
    frame #0: 0x0000555555555263 shapes`sum_x(ps=[point] @ 0x00007fffffffb260) at shapes.pia:17:3
   14  	let sum_x (ps : [point]) : int{0..999000}
   15  	  requires len ps <= 1000 =
   16  	  let t : mutable int{0..999000} = 0 in
-> 17  	  for i in 0 .. len ps
    	  ^
   18  	    invariant t <= i * 999
   19  	  do
   20  	    t <- t + ps.[i].x
```

### The stack

The frames in libc below `main` are left out here:

```text
(lldb) thread backtrace
* thread #1, name = 'shapes', stop reason = watchpoint 1
  * frame #0: 0x0000555555555263 shapes`sum_x(ps=[point] @ 0x00007fffffffb260) at shapes.pia:17:3
    frame #1: 0x00005555555553ba shapes`__pia$Shapes$run(k='\x02') at shapes.pia:27:7
    frame #2: 0x00005555555553ec shapes`run at shapes.pia:24:1
    frame #3: 0x000055555555514b shapes`main at shapes_main.c:9:3
(lldb) up
frame #1: 0x00005555555553ba shapes`__pia$Shapes$run(k='\x02') at shapes.pia:27:7
   24  	let run (k : int{0..10}) : u32 =
   25  	  let pts : [point; 3] = [{ x = 1; y = 2 }; { x = 3; y = 4 }; { x = 5; y = 6 }] in
   26  	  let d = reach (Dot { x = 7; y = 8 }) in
-> 27  	  d + sum_x pts.[0 .. 3] + k
    	      ^
(lldb) frame variable
(unsigned char) k = '\x02'
(unsigned int) d = 15
(lldb) watchpoint delete
All watchpoints removed. (1 watchpoints)
```

`thread step-in`, `thread step-over` and `thread step-out` (`s`, `n` and `finish`) step as they do in C.

## What each Pia type looks like

| Pia | In the debugger |
|---|---|
| A scalar such as `int{0..999}`, `u8`, `bool`, `f32` | its value. gdb names its type after the Pia type, `int{0..999}`. An 8-bit integer prints with a character beside it, as C's does, and `print/d` in gdb or `--format d` in lldb prints the number alone |
| A record | a struct of its fields, in order |
| A distinct type (`let metres = type int{0..10000}`) | a typedef named `metres` |
| A variant | a struct of its `tag`, which names the constructor, and each constructor's payload |
| A slice `[t]` | `{ptr, len}`, so `print s.ptr[1]` reads an element |
| An array `[t; n]` | its elements |
| A buffer of records `[point]` | each field's data pointer and the slice's `len`: `print ps.x[1]` |
| `simd f32 4` | `{lanes = {1, 2, 3, 4}}`, a vector, so `print v.lanes[2]` reads one lane |
| `box Shape` | the box's descriptor, which gdb names after the boxed type (`<pia$t$rect$Shape>`), and `object`, a union of the types the module boxes: `print b.object.rect` |

Spec values and contracts are erased before code is made, so they are not variables. A buffer of records whose fields are not all scalars is not described yet, nor is a slice whose data pointer gets an offset at run time in optimised code ([#658](https://github.com/pia-language/pia-lang/issues/658)).

## Optimised code

At `-O1` and above, debugging works as it does for optimised C. Lines move with the code, and a value LLVM removed shows as `<optimized out>`. Locals have no stack slot. Each value is described where it is computed, so a record's fields can live in different registers. Use `-O0` to step line by line.

## The proved facts in the binary

The optimiser is given facts the prover proved, such as "this addition does not overflow" or "this load is in range" ([ADR 0098](adr/0098-optimising-from-proved-facts.md)). With `-g`, each fact is in the debug info: those it gave LLVM and those it dropped, each with the goals that prove it, and for a dropped fact why. `pia-cert facts` lists them by source place:

```text
$ pia-cert facts shapes.o
shapes.pia:9 reach function at 0x0: ends; proved; kept; goals reach/0
shapes.pia:9:12 reach param s.tag: range; proved; kept; goals none
shapes.pia:9:12 reach param s.Dot.x: range; proved; kept; goals none
shapes.pia:9:12 reach param s.Dot.y: range; proved; kept; goals none
shapes.pia:11:18 reach op at 0x32: nowrap; proved; kept; goals reach/0
shapes.pia:14 sum_x function at 0x50: ends; proved; kept; goals sum_x/0 sum_x/1 sum_x/2
shapes.pia:14 sum_x function at 0x50: load_range; proved; kept; goals sum_x/0 sum_x/1 sum_x/2
shapes.pia:14 sum_x function at 0x50: range; proved; kept; goals sum_x/0 sum_x/1 sum_x/2
shapes.pia:15:19 sum_x op: assume; proved; kept; goals run/4
shapes.pia:18:22 sum_x op: nowrap; proved; kept; goals none
shapes.pia:20:12 sum_x op at 0xed: nowrap; proved; kept; goals sum_x/2
shapes.pia:24 __pia$Shapes$run param k at 0x110: range; proved; kept; goals none
shapes.pia:24 __pia$Shapes$run function at 0x110: ends; proved; kept; goals run/0 run/1 run/2 run/3 run/4 run/5 run/6
shapes.pia:27:5 __pia$Shapes$run op at 0x254: nowrap; proved; kept; goals run/5
shapes.pia:27:26 __pia$Shapes$run op at 0x259: nowrap; proved; kept; goals run/6
```

On macOS, pass the binary and its `.dSYM`'s DWARF file: `pia-cert facts shapes shapes.dSYM/Contents/Resources/DWARF/shapes`. The format is in [abi.md](abi.md#facts-in-debug-info).
