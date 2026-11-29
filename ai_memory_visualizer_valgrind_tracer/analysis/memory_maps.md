# Memory Maps — Stack, Heap, Lifetimes and Aliasing

Programs analyzed: `stack_example.c` (mandatory), `aliasing_example.c` (mandatory), `heap_example.c` (optional).

## 0. Method and environment

| Item | Value |
|---|---|
| Platform | x86-64 Linux (Ubuntu 24.04), glibc 2.39 |
| Compiler | gcc 13.3.0, flags from the Makefile: `-Wall -Wextra -Werror -pedantic -std=gnu89 -g` (no `-O`, so `-O0`) |
| Tools | `make`, normal runs, `gdb` (frame addresses, `$sp`, CFA), `valgrind` 3.22 (only to cross-check heap facts) |

Steps followed:

1. `cd programs && make`, then ran each program normally.
2. Marked every line where memory state changes (function entry/exit, recursion, `malloc`/`free`, pointer assignment).
3. Asked an AI assistant for step-by-step memory maps of `stack_example.c` and `aliasing_example.c` (prompt in §4).
4. Checked every AI claim against the source code, the real program output, and gdb/Valgrind evidence.
5. Wrote the corrected maps below. The AI errors I found are in §4.

> **Note on addresses:** ASLR changes absolute addresses on every run. The *differences* between addresses (frame sizes, offsets inside a block) are stable, and those are what this analysis relies on. Addresses below come from my normal (non-gdb) runs unless marked otherwise.

**Legend:** **[S]** = stack (automatic storage, lifetime = the enclosing function call). **[H]** = heap (allocated storage, lifetime = `malloc` to `free`). **[R]** = read-only data (string literals, static lifetime, whole program).

---

## 1. `stack_example.c` — recursion and stack frames

### 1.1 Build and real output

Builds cleanly. Output (trimmed to the address lines):

```
[enter] depth=0  &local_int=0x7ffe03d1b1b4  local_buf=0x7ffe03d1b1c0  &marker=0x7ffe03d1b204  marker=0
[enter] depth=1  &local_int=0x7ffe03d1b184  local_buf=0x7ffe03d1b190  &marker=0x7ffe03d1b1d4  marker=10
[enter] depth=2  &local_int=0x7ffe03d1b154  local_buf=0x7ffe03d1b160  &marker=0x7ffe03d1b1a4  marker=20
[enter] depth=3  &local_int=0x7ffe03d1b124  local_buf=0x7ffe03d1b130  &marker=0x7ffe03d1b174  marker=30
[exit]  depth=3  ... identical addresses/values to [enter] depth=3 ...
[exit]  depth=2  ... identical to [enter] depth=2 ...
[exit]  depth=1  ... identical to [enter] depth=1 ...
[exit]  depth=0  ... identical to [enter] depth=0 ...
```

`p_local` always equals `&local_int` (it is assigned `&local_int` at line 7).

### 1.2 Frame sizes measured in gdb

Measured as CFA − `$sp` at each breakpoint (gdb run, ASLR disabled, so the absolute values differ from §1.1):

| Function | Frame size | Locals (offset from the frame's CFA) |
|---|---|---|
| `walk_stack` | **48 bytes (0x30)** = return address (8) + saved `rbp` (8) + 0x20 of locals | `marker` at CFA−0x1c, stack canary at CFA−0x18, spilled params `depth`, `max_depth` |
| `dump_frame` | **80 bytes (0x50)** = return address (8) + saved `rbp` (8) + 0x40 of locals | `local_int` CFA−0x3c, `p_local` CFA−0x38 (8 bytes), `local_buf[16]` CFA−0x30 … CFA−0x21, canary, spilled params `label`, `depth` |

Both functions get a stack canary because `-fstack-protector-strong` (Ubuntu's default) adds one to any function that has a local array **or a local whose address is taken** (`&marker`, `&local_int`).

Consequences you can see directly in the real output:

- `&marker` drops by exactly **0x30 = 48** per recursion level (`…204 → …1d4 → …1a4 → …174`). One `walk_stack` frame is pushed per level, and the stack grows toward lower addresses.
- `local_buf` sits **above** `local_int` (`…1c0` > `…1b4`). The stack protector places character arrays closest to the canary, so an overflow of the array hits the canary before anything else. The layout is the compiler's choice, not something the C language specifies.

### 1.3 Key execution points

**P1 — `main` entered (line 32).** [S] `main` frame, no locals. [R] format strings and the literals `"enter"`/`"exit"` live in `.rodata` for the whole program.
Heap: the first `printf` makes glibc allocate stdout's buffer (Valgrind's totals show it is 4096 bytes). This is the only heap activity in the program and the program code never touches it.

**P2 — `walk_stack(0, 3)` entered (line 35 → 19).**
```
[S] main
[S] walk_stack#0   depth=0  max_depth=3  marker=0   (&marker = …204)
```
Lifetime of `marker#0` begins now and lasts until `walk_stack#0` returns (P9). That covers the entire recursion.

**P3 — `dump_frame("enter", 0)` running (line 22 → 3).**
```
[S] main
[S] walk_stack#0   marker=0                         (…204)
[S] dump_frame     label → [R]"enter"   depth=0
                   local_int=100                    (…1b4)
                   p_local=0x…1b4  ──► local_int     (alias of local_int)
                   local_buf = {'A','\0', ?×14}      (…1c0)
```
- `p_local` and `&local_int` are two names for one 4-byte object, so `*p_local` and `local_int` always read the same value.
- `local_buf[2..15]` are **indeterminate** (never written). They are also never read, so there is no undefined behavior. `%c` prints only `local_buf[0]`.
- `label` is a pointer **on the stack** that points to a literal in **read-only data**. When the pointer variable dies, the literal does not.

**P4 — `dump_frame` returns (line 17).** The 80-byte frame is popped. `local_int`, `p_local` and `local_buf` **all end their lifetime at the same instant**. `p_local` does not become a dangling pointer, because it no longer exists at all. The bytes stay in memory, but they belong to no object.

**P5 — `walk_stack(1, 3)` entered (line 26).** Its frame **starts at the same CFA** as the dead `dump_frame("enter",0)` frame, as gdb shows, so its 48 bytes reuse the upper 48 of those 80 bytes. `marker#1` (…1d4) lies inside the 80 bytes the dead `dump_frame` frame occupied (…1a0–…1ef).
```
[S] main
[S] walk_stack#0   marker=0    (…204)   ← still alive, suspended at line 26
[S] walk_stack#1   marker=10   (…1d4)   ← reuses dump_frame(0)'s old bytes
```

**P6 — depths 2 and 3.** The same pattern repeats. Each level adds one 48-byte `walk_stack` frame, and its `dump_frame("enter")` frame comes and goes below it. At the deepest point (inside `dump_frame("enter",3)`):
```
[S] main
[S] walk_stack#0   marker=0    …204
[S] walk_stack#1   marker=10   …1d4
[S] walk_stack#2   marker=20   …1a4
[S] walk_stack#3   marker=30   …174
[S] dump_frame     local_int=103 …124, local_buf[0]='D' …130
```
Four `marker` objects exist **at the same time**, one per frame. They are different objects that share a name.

**P7 — base case.** `depth < max_depth` is `3 < 3`, which is false, so there is no fifth frame. `walk_stack#3` calls `dump_frame("exit", 3)`.

**P8 — the exit dumps (line 28).** `dump_frame("exit", d)` is called from the **same** `walk_stack#d` frame with the same stack pointer, so its frame lands on exactly the same addresses as `dump_frame("enter", d)`. **It is a new object at an old address**:
- `local_int` is re-initialized to `100 + depth` at line 5, which is why it prints the same value. It did **not** survive from the enter call.
- `local_buf[0]` is re-assigned at line 9.

**P9 — unwinding.** `walk_stack#3` returns, then #2, #1, #0. Each `marker#d` prints its original value because **its frame stayed alive the whole time** and no code ever wrote to it again. Nothing was saved and restored. Then `main` returns 0.

### 1.4 Lifetime summary

| Object | Storage | Begins | Ends |
|---|---|---|---|
| `marker#d` | [S] `walk_stack#d` | entry of `walk_stack(d)` | return of `walk_stack(d)` (after all deeper calls) |
| `local_int`, `p_local`, `local_buf` | [S] `dump_frame` | each `dump_frame` call | that call's return (8 separate incarnations in total) |
| `"enter"`, `"exit"` | [R] | program start | program end |
| stdout buffer | [H] (glibc-owned) | first `printf` | process exit |

No heap memory is owned by user code, so there is nothing to free and no leak.

---

## 2. `aliasing_example.c` — aliasing and use-after-free

### 2.1 Build result (important)

With gcc 13, **`make` fails** for this file. Output below is trimmed and reordered by line; gcc prints 45, 44, 42, 40, and every line carries the `[-Werror=use-after-free]` tag:

```
aliasing_example.c:40: error: pointer 'b' used after 'free' [-Werror=use-after-free]
aliasing_example.c:42: error: pointer 'b' used after 'free'
aliasing_example.c:44: error: pointer 'b' used after 'free'
aliasing_example.c:45: error: pointer 'b' used after 'free'
```

GCC ≥ 12 enables `-Wuse-after-free` through `-Wall`, and `-Werror` turns it into an error. Older compilers (gcc ≤ 11) build it without complaint. To run it for analysis I compiled it with the same flags plus `-Wno-use-after-free`, and changed nothing in the source.

GCC follows the alias: `free(a)` is reported for uses of `b`, because the compiler tracked `b = a`.

### 2.2 Real output (normal run)

```
a=0x555819a712b0 b=0x555819a712b0 a[2]=22 b[2]=22
after free(a): b=0x555819a712b0 (dangling)
reading b[2]=-1196148362
wrote b[3]=1234
exit status 0 (no crash)
```

### 2.3 Key execution points

Let **H** = `0x555819a712b0`, the start of the heap block.

**P1 — `main` entered (lines 24–26).**
```
[S] main   a=NULL   b=NULL   n=5
```

**P2 — inside `make_numbers(5)`, after the loop (line 19).**
```
[S] main           a=NULL  b=NULL  n=5
[S] make_numbers   n=5 (copy)  i=5  arr=H ──┐
[H] block#1 (20 bytes = 5 × sizeof(int))  ◄─┘
     H+0   H+4   H+8   H+12  H+16
    [  0 ][ 11 ][ 22 ][ 33 ][ 44 ]
```
`malloc((size_t)5 * 4)` requests 20 bytes. glibc serves it from a 32-byte chunk: an 8-byte size header plus 24 usable bytes. **Only the 20 requested bytes belong to the program.**

**P3 — `make_numbers` returns (line 19 → 30).** Its frame dies, so the locals `i`, `n` (the copy) and `arr` end their lifetime. **The heap block does not die.** Its lifetime is independent of any stack frame. Ownership moves through the return value: `a = H`. `a` is now the **owner** of block#1, because it holds the value that must eventually go to `free`.

**P4 — `b = a` (line 34): an alias is created.**
```
[S] main   a=H ──┐
           b=H ──┤   (two pointer variables, one block)
[H] block#1  ◄───┘   [0][11][22][33][44]   live
```
`a` and `b` are **separate 8-byte variables on the stack** that hold the **same value**. No new memory was allocated and nothing was copied except the 8-byte address. `a[2]` and `b[2]` both read H+8, which gives `22 22`.

**P5 — `free(a)` (line 38): the block's lifetime ends.**
```
[S] main   a=H  (dangling)
           b=H  (dangling)
[H] block#1  FREED — returned to glibc's allocator (tcache), not to the OS
```
- `free` receives a **copy** of `a`'s value and cannot change `a` or `b`. Both still contain H, exactly as line 40 prints.
- Because `b` aliases `a`, **freeing through one name kills the memory for both names**. "Who owns it" was `a`, but after the free, nobody owns it.
- glibc reuses the freed chunk's first 16 bytes for its own bookkeeping: a mangled "next" pointer at H+0..H+7 and a random "key" at H+8..H+15. That overwrites the old `0, 11, 22, 33`.

**P6 — line 40, printing `b`.** No dereference happens, so Valgrind is silent here. Still, the C standard says a pointer's value becomes **indeterminate** once the object it points to is freed, which is why GCC flags this line too. In practice, on this platform it just prints the address.

**P7 — line 42, `b[2]`: use-after-free read.** It reads 4 bytes at H+8. In the normal run this printed **−1196148362, not 22**, because H+8 now holds the low half of glibc's tcache key. That key is picked at random once per process (glibc ≥ 2.34), so the printed value **changes on every run**. A separate run printed −555742307. This is undefined behavior: the result depends on the allocator's internal state, not on the program.

**P8 — line 44, `b[3] = 1234`: use-after-free write.** It writes 4 bytes into H+12, which is the high half of the allocator's key. This corrupts allocator metadata. Nothing crashes, because the chunk is never reused before exit, but in a larger program this kind of write can corrupt later allocations.

**P9 — line 45, `b[3]`: a second use-after-free read.** It prints 1234 only because the program's own illegal write just put it there.

**P10 — `return 0`.** No leak, since block#1 was freed. The process ends without a crash. **"No crash" does not mean correct.**

### 2.4 Cross-check with Valgrind

Valgrind reports **3 errors**:

| Line | Valgrind | Meaning |
|---|---|---|
| 42 | `Invalid read of size 4` — "8 bytes inside a block of size 20 free'd" | `b[2]` → H+8 (index 2 × 4 bytes) |
| 44 | `Invalid write of size 4` — "12 bytes inside a block of size 20 free'd" | `b[3] = 1234` → H+12 |
| 45 | `Invalid read of size 4` — "12 bytes inside …" | reading `b[3]` back in `printf` |

All three point back to `free` at line 38 and `malloc` at line 12, called from line 30. Under Valgrind, line 42 prints **22**, because Valgrind's allocator keeps freed blocks in quarantine and does not write into them. **The same program shows a different "value" depending on the allocator**, which is a direct demonstration of undefined behavior.

### 2.5 Lifetime and ownership summary

| Object | Storage | Begins | Ends | Owner |
|---|---|---|---|---|
| `a`, `b`, `n` (main) | [S] main | main entry | main return | — |
| `i`, `arr`, `n` (copy) | [S] make_numbers | call | return (line 19) | — |
| block#1 (20 bytes) | [H] | `malloc`, line 12 | `free(a)`, line 38 | `arr` → `a` (via return); `b` is a non-owning alias |

**Correct fix:** after `free(a);`, never use `b` again. Set both to NULL (`a = NULL; b = NULL;`) so that any later mistake becomes a deterministic NULL dereference instead of silent corruption.

---

## 3. `heap_example.c` (optional) — struct with a nested allocation

Real output: `alice=0x561ff5d2f2b0 name=0x561ff5d2f2d0`, `bob=0x561ff5d2f2f0 name=0x561ff5d2f310`. Consecutive blocks sit **0x20 = 32 bytes** apart, because each request (16, 6, 16 and 4 bytes) fits glibc's minimum 32-byte chunk.

`sizeof(Person)` = 16: `char *name` at offset 0 (8 bytes), `int age` at offset 8 (4 bytes), then 4 bytes of padding.

After line 52:
```
[S] main   alice=0x…2b0 ──► [H] Person#A {name=0x…2d0, age=30}
                                   └──► [H] "Alice\0" (6 bytes)
           bob  =0x…2f0 ──► [H] Person#B {name=0x…310, age=41}
                                   └──► [H] "Bob\0"   (4 bytes)
```
Inside `person_new`, the local `p` dies at return. Ownership of both blocks passes to `alice` (or `bob`) through the return value. The **only** pointer to each name block is stored **inside** its Person block, on the heap, not on the stack.

**Who must free what.** `main` owns each Person through `alice`/`bob`, and each Person owns its `name` block. The function that destroys a Person must therefore free `name` first and the struct second. `person_free_partial` breaks this rule: it frees only the struct, so Alice's name leaks.

- Lines 66–67 free Bob in the correct order: the inner block first, then the struct. Freeing the struct first would make `bob->name` unreadable.
- Line 69, `person_free_partial(alice)`, frees only Person#A. The only pointer to `"Alice\0"` lived inside Person#A, so once that block is freed, no live memory anywhere refers to the 6-byte name block. Valgrind confirms it: **"6 bytes in 1 blocks are definitely lost"**, allocated at line 21 and called from line 51.
- Why "definitely" and not "indirectly" lost: "indirectly lost" means the only pointer to a block lives inside **another leaked** block. Here the parent block was **freed**, not leaked, so no unfreed block points to the name at all.

---

## 4. AI review — what the AI got wrong, and how I corrected it

**AI usage** (exact prompts and raw output: `ai_usage_log.md`). I gave a separate AI assistant both source files and the build flags, with this prompt: *"Generate a step-by-step memory map for each of these two C programs. For each key execution point, show stack frames and local variables, heap blocks, every pointer's value and what it aliases, and when each object's lifetime begins and ends. Also predict exactly what each program prints."* The AI did not run anything. I treated every claim as a hypothesis and checked it against the code, the real output, gdb and Valgrind.

Much of the AI output was right and I kept it after verifying it: about 48 bytes per recursion level, `local_buf` placed above `local_int`, tcache overwriting the first 16 bytes of the freed block, and `b[2]` printing garbage natively but 22 under Valgrind. The errors were the following.

### Error 1 — Incomplete: Valgrind error count (aliasing_example)
- **AI claim:** *"Reports 'Invalid read of size 4' for `b[2]` … and 'Invalid write of size 4' for `b[3]`."* (two errors)
- **Why it is wrong:** Line 45, `printf("… %d\n", b[3])`, **reads** freed memory again. Valgrind reports **3** errors: an invalid read at line 42, an invalid write at line 44, and an **invalid read at line 45** (§2.4). The AI counted line 45 as if the write had made the location valid again. Writing to freed memory never makes it valid. Every access after `free` is invalid, reads and writes alike.
- **Correction:** three invalid accesses at lines 42, 44 and 45, all into block#1 freed at line 38.

### Error 2 — Misleading: what triggers the compiler error, and whether `make` succeeds
- **AI claim:** *"Both files should compile cleanly … Whether [-Wuse-after-free] fires on `b[2]`, where `b` is a copy of `a`, depends on the compiler version."*
- **Why it is wrong:** I ran it. With gcc 13, `make` **fails** with 4 errors. GCC tracks the alias `b = a`, and it flags **line 40**, which only prints the pointer's **value** and never dereferences it. The AI tied the problem to dereferencing (`b[2]`). The real rule is stronger: after `free`, even *reading the pointer's value* is indeterminate in standard C. This is also why Valgrind (3 errors, dereferences only) and GCC (4 lines) report different counts: they check different things.
- **Correction:** documented in §2.1, with the workaround used for analysis (`-Wno-use-after-free`, source unchanged).

### Error 3 — Incorrect model: "marker is restored"
- **AI claim:** *"`marker` at each depth is restored to its original value when walk_stack returns."*
- **Why it is wrong:** "Restored" implies the value was changed or overwritten, then saved somewhere and put back. Neither happens. `marker#d` lives in `walk_stack#d`'s frame, which stays alive (suspended at line 26) during every deeper call, and deeper calls get **new** frames at **lower** addresses (…204, …1d4, …1a4, …174). No code writes to `marker#d` after line 21, so it never changed.
- **Correction:** P9 in §1.3. The value is the same because the object persisted untouched, not because anything restored it.

### Error 4 — Contradictory diagram and imprecise lifetime wording (stack_example)
- **AI claim (diagram):** it showed `dump_frame` nested between `walk_stack(0)` and `walk_stack(1)`, as if all three frames existed at once. It also said *"p_local now dangles"* after `dump_frame` returns.
- **Why it is wrong:** `dump_frame("enter", d)` **returns before** `walk_stack(d+1)` is called. gdb shows `walk_stack#1`'s frame has the **same CFA** as the dead `dump_frame(0)` frame, so they occupy the same bytes and never coexist. As for `p_local`: it is itself a local of `dump_frame`, so its lifetime ends **at the same instant** as `local_int`'s. A pointer that no longer exists cannot dangle. Dangling happens only when the pointer outlives its target, as `b` does in §2.
- **Correction:** P4 and P5 in §1.3.

### Lesson
The AI output was plausible and mostly right, and that made the wrong parts easy to miss. Each error was caught only by checking against **evidence**: the real compiler output (Error 2), the real Valgrind log (Error 1), gdb frame addresses (Error 4), and reading the exact lines that write to a variable (Error 3).
