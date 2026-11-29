# Valgrind Analysis — From Diagnostic to Memory Misuse

Programs analyzed: `heap_example.c` and `aliasing_example.c` (mandatory). `stack_example.c` was also run as a control.
Each finding below is linked to the memory maps in `memory_maps.md`.

## 0. Setup

| Item | Value |
|---|---|
| Valgrind | 3.22.0 (Memcheck), x86-64 Linux, glibc 2.39 |
| Build | Makefile flags (`-Wall -Wextra -Werror -pedantic -std=gnu89 -g`). `-g` is what lets Valgrind print `file.c:line` in its stack traces. |
| Note | With gcc ≥ 12, `aliasing_example.c` does not build under `-Werror` (`-Wuse-after-free`). For this analysis it was compiled with the same flags plus `-Wno-use-after-free`. The source is unchanged. |

Command used for every program:

```bash
valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes ./<program>
```

| Flag | Why |
|---|---|
| `--leak-check=full` | gives one detailed record per leaked block, with the allocation stack |
| `--show-leak-kinds=all` | also lists "still reachable" and "possibly lost" blocks, not only "definitely lost" |
| `--track-origins=yes` | if an uninitialised value were used, shows where it was created |

### Summary of all findings

| # | Program | Valgrind classification | Precise misuse | Object | Line of misuse |
|---|---|---|---|---|---|
| 1 | heap_example | `definitely lost` 6 bytes | **leak due to lost ownership**: the parent struct was freed while it held the only pointer to its child buffer | Alice's `name` buffer (`"Alice\0"`) | 41 (`free(p)`, reached from line 69) |
| 2 | aliasing_example | `Invalid read of size 4` | **use-after-free read through an alias** | `block#1`, offset 8 (`b[2]`) | 42 |
| 3 | aliasing_example | `Invalid write of size 4` | **use-after-free write through an alias** | `block#1`, offset 12 (`b[3]`) | 44 |
| 4 | aliasing_example | `Invalid read of size 4` | **use-after-free read** (re-reading the illegally written location) | `block#1`, offset 12 | 45 |
| — | all | no uninitialised-value errors | see §3 | — | — |
| — | stack_example | 0 errors, 0 leaks | control run: only stack memory, used correctly | — | — |

---

## 1. `heap_example.c`

### 1.1 Raw evidence

```
HEAP SUMMARY:
    in use at exit: 6 bytes in 1 blocks
  total heap usage: 5 allocs, 4 frees, 4,138 bytes allocated

6 bytes in 1 blocks are definitely lost in loss record 1 of 1
   at 0x4846828: malloc (vgpreload_memcheck-amd64-linux.so)
   by 0x109211: person_new (heap_example.c:21)
   by 0x1092FA: main (heap_example.c:51)

LEAK SUMMARY: definitely lost: 6 bytes in 1 blocks
              indirectly lost: 0 / possibly lost: 0 / still reachable: 0
ERROR SUMMARY: 1 errors from 1 contexts
```

### 1.2 Accounting first: which 5 allocations?

| # | Allocation | Size | Freed? |
|---|---|---|---|
| 1 | `person_new("Alice")` line 14: `Person` struct | 16 (`sizeof(Person)`: 8-byte pointer, 4-byte int, 4 bytes padding) | yes, line 41 via line 69 |
| 2 | line 21: Alice's `name` | 6 (`"Alice"` = 5 chars + `'\0'`) | **no** |
| 3 | `person_new("Bob")` line 14: struct | 16 | yes, line 67 |
| 4 | line 21: Bob's `name` | 4 (`"Bob"` + `'\0'`) | yes, line 66 |
| 5 | glibc stdout buffer (first `printf`) | 4096 | see §4, AI error 1 |

16 + 6 + 16 + 4 + 4096 = **4,138 bytes**, which matches Valgrind exactly. Only allocation 2 is still allocated at exit, and its 6 bytes match the leak record.

### 1.3 Finding 1 — `definitely lost` = leak due to lost ownership

**Classification.** Memory leak, kind **definitely lost**. At exit, no pointer to this block exists anywhere: not in registers, not on the stack, not in globals, not inside any other unfreed heap block.

**Object.** Alice's name buffer, 6 bytes, allocated at line 21 when `person_new` was called from line 51.

**Ownership chain (from memory_maps §3):**
```
[S] main: alice ──► [H] Person#A { name ──► [H] "Alice\0" , age=30 }
```
The only reference to `"Alice\0"` is the field `alice->name`, which lives **inside the heap block Person#A**. No stack variable ever holds it: the local `p` in `person_new` died at line 33.

**The exact moment ownership is lost.** `person_free_partial(alice)` at line 69 executes `free(p)` at **line 41**. That ends Person#A's lifetime, and the `name` field dies with it. Reading `alice->name` after this point would itself be a use-after-free. From line 41 on, the child block is alive but unreachable, so no correct code can ever free it. That is what "leak due to lost ownership" means.

**Why the trace points at line 21, not line 41.** For a leak, Valgrind reports **where the block was allocated**, because that is the only thing it recorded about it. It cannot know which line "should" have freed it. So the trace (line 21 ← line 51) answers "which object leaked". The question "where was ownership dropped" is answered by reasoning about the code: lines 41/69.

**Why "definitely" and not "indirectly" lost.** "Indirectly lost" means the only pointer to a block lives inside **another block that was leaked**. Here the parent Person#A was **freed**, not leaked. A freed block counts as no memory at all, so nothing points to the name buffer: it is *definitely* lost.
> Counter-example for contrast: if `main` had never freed Alice at all, Person#A (16 bytes) would be **definitely lost** and `"Alice\0"` (6 bytes) would be **indirectly lost**, because it would be reachable only from a leaked block.

**Why Bob does not leak.** Lines 66–67 free the child first (`bob->name`), then the parent (`bob`). Reversing them would be a use-after-free, since line 66 would read `bob->name` from freed memory.

**Root cause in one sentence.** `person_free_partial` frees a `Person` without first releasing the memory the `Person` owns, which breaks the rule *"whoever frees the owner must free what it owns first"*.

---

## 2. `aliasing_example.c`

### 2.1 Raw evidence (all three errors share the same "free'd" and "alloc'd" stacks)

```
Invalid read of size 4
   at 0x1092F5: main (aliasing_example.c:42)
 Address 0x4a7f088 is 8 bytes inside a block of size 20 free'd
   at 0x484988F: free
   by 0x1092D1: main (aliasing_example.c:38)
 Block was alloc'd at
   at 0x4846828: malloc
   by 0x1091E4: make_numbers (aliasing_example.c:12)
   by 0x109272: main (aliasing_example.c:30)

Invalid write of size 4
   at 0x109315: main (aliasing_example.c:44)
 Address 0x4a7f08c is 12 bytes inside a block of size 20 free'd   [same stacks]

Invalid read of size 4
   at 0x109323: main (aliasing_example.c:45)
 Address 0x4a7f08c is 12 bytes inside a block of size 20 free'd   [same stacks]

All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 3 errors from 3 contexts
```

### 2.2 How to read one report, part by part

| Part of the report | What it tells us | Mapped to code/memory |
|---|---|---|
| `Invalid read of size 4` | a 4-byte load from memory the program may not access | one `int` |
| `at … main (aliasing_example.c:42)` | the instruction doing the access | `b[2]` in line 42 |
| `Address 0x4a7f088` | the exact address read | block start + 8 |
| `8 bytes inside a block of size 20` | offset into which heap block | 8 / sizeof(int) = **index 2**; 20 = 5 × 4 = `block#1` |
| `free'd at … line 38` | when that block's lifetime ended | `free(a)` |
| `alloc'd at … line 12 ← line 30` | when it began | `malloc` in `make_numbers` |

**The block start is `0x4a7f080`**. Line 36 printed it (under Valgrind) as both `a` and `b`. Offsets therefore check out: `0x…088 − 0x…080 = 8` gives `b[2]`, and `0x…08c − 0x…080 = 12` gives `b[3]`.

### 2.3 Memory state that makes these errors happen (from memory_maps §2)

```
line 34  b = a        [S] a = 0x…080 ─┐
                      [S] b = 0x…080 ─┴─► [H] block#1 (20 B) [0][11][22][33][44]  LIVE
line 38  free(a)      [S] a = 0x…080 ─┐
                      [S] b = 0x…080 ─┴─► [H] block#1  FREED — lifetime over
```
`b` is a **non-owning alias** of `a`. `free(a)` ends the lifetime of the **block**, not of the variable `a`, and certainly not of `b`. Both still hold `0x…080`, so both are **dangling pointers**. Memcheck marks every byte of the freed block as *inaccessible* (and Valgrind does not hand the block out again soon, see "freed-blocks queue" in the manual). Any later load or store into those 20 bytes is reported.

### 2.4 Finding 2 — line 42: use-after-free **read**

- **Type:** invalid read, specifically **use-after-free** ("inside a block … free'd" is Valgrind's signature for this. An out-of-bounds access would say "after a block … alloc'd").
- **Object:** `block#1`, element `[2]` (offset 8).
- **Lifetime violation:** the object's lifetime ended at line 38. Line 42 dereferences the dangling alias `b`.
- **Consequence:** undefined behavior. Under Valgrind it printed `22`, because Valgrind does not overwrite freed memory. In the native run it printed `-1196148362`, because glibc's tcache reused bytes 8–15 of the freed chunk for its internal key (memory_maps §2.3, P7). **The value is not trustworthy either way.**

### 2.5 Finding 3 — line 44: use-after-free **write**

- **Type:** invalid write, **use-after-free write**.
- **Object:** `block#1`, element `[3]` (offset 12).
- **Lifetime violation:** storing into an object whose lifetime ended at line 38.
- **Why it is the most dangerous of the three:** a read only produces a wrong value. A write **modifies memory the allocator now owns**. Natively, offset 12 is the upper half of the tcache key of the freed chunk, so this write corrupts allocator metadata. In a longer program that later calls `malloc`, this kind of write can corrupt other live objects or be exploited (CWE-416).

### 2.6 Finding 4 — line 45: use-after-free **read** again

- **Type:** invalid read, use-after-free.
- **Object:** `block#1`, element `[3]` (offset 12), the location written at line 44.
- **Key point:** writing to freed memory does **not** make it valid again. The program reads back `1234` only because its own illegal write put it there.

### 2.7 What Valgrind did **not** report, and why

| Not reported | Reason |
|---|---|
| Line 36 (`a[2]`, `b[2]`) | the block is still live; reading through an alias of live memory is legal |
| Line 40 (`printf` of `b`'s value) | Memcheck checks **accesses to memory**. Line 40 loads the 8-byte variable `b` from main's stack frame, which is valid, and never touches the heap block. **This does not make it correct C:** after `free`, the pointer's value is indeterminate by the standard, and gcc 13 flags this line. Valgrind and the compiler check different things. |
| A leak | the single allocation was freed exactly once (`free(a)`). "2 allocs, 2 frees, 4,116 bytes" = 20 + 4096 (stdout buffer). |
| Invalid / double free | `free` was called once, on a valid pointer. Calling `free(b)` as well would have produced "Invalid free()", because `b` aliases the same block. |

---

## 3. Uninitialised memory — why no reports

`--track-origins=yes` was on and no "Conditional jump … uninitialised" or "Use of uninitialised value" message appeared in any program. This is correct, not a missed bug:

1. **Memcheck does not complain when uninitialised bytes are merely copied.** It reports only when such a value is *used* in a way that changes behavior: a conditional jump, an address computation, a system call argument (for example, data sent to `write` by `printf`), or a value passed to `free`/`malloc`.
2. **`heap_example`:** every heap byte that is read was written first. `name` and `age` are set in `person_new`, the chars are copied by the loop at lines 28–29, and the terminator is written separately at line 30. The 4 padding bytes of `Person` are never read.
3. **`aliasing_example`:** all 5 ints are written by the loop at lines 16–17 before any read. The post-free reads are classified as *invalid* (lifetime), not *uninitialised* (definedness). Memcheck tracks these as two separate properties.
4. **`stack_example` (control):** `local_buf[2..15]` really are uninitialised, but they are never read: `%c` prints only `local_buf[0]`. Uninitialised but unused is not an error. (Note also that Memcheck is weak at stack *bounds* errors, so a clean stack report is not proof of correct stack code. Here the code was verified by reading it.)

---

## 4. AI review — where the AI interpretation was wrong

**AI usage.** I gave a separate AI assistant both source files and the Valgrind output, and asked it to classify each report, identify the object, explain the lifetime violation, and explain what was not reported. I then verified every claim against the code, the memory maps, and additional Valgrind runs. Its classifications of findings 1–4 were correct. These parts were wrong or incomplete:

### AI error 1 — Incorrect: who frees the stdout buffer
- **AI claim:** *"…and a 4,096-byte stdio buffer. The buffer is freed by libc at exit, so the only unfreed block is Alice's name."*
- **Why it is wrong:** glibc normally **does not** free stdout's buffer at exit. The process ends and the OS reclaims everything. The buffer appears as freed only because Valgrind, by default (`--run-libc-freeres=yes`), calls glibc's internal cleanup routine `__libc_freeres` at the end of the run, precisely so that this buffer does not clutter leak reports.
- **Verification:** I re-ran with `--run-libc-freeres=no`:
  ```
  in use at exit: 4,102 bytes in 2 blocks
  total heap usage: 5 allocs, 3 frees
  4,096 bytes in 1 blocks are still reachable … _IO_file_doallocate (filedoalloc.c:101)
  ```
  The buffer is still allocated at exit (and classified *still reachable*, because glibc's `stdout` structure still points to it). So "4 frees" in the original run = 3 frees by the program + 1 by Valgrind's cleanup hook.

### AI error 2 — Partially incorrect: "Line 40 is not an error"
- **AI claim:** *"Line 40 is not an error. It prints the pointer value and never dereferences it."*
- **Why it is wrong:** it is **not a Valgrind error**, and that part is true. But "not an error" mixes up *"Valgrind didn't detect it"* with *"the code is correct"*. In C, once an object's lifetime ends, the value of any pointer to it becomes indeterminate, so using it, even only to print it, is undefined behavior. The compiler confirms this: gcc 13 rejects line 40 with `pointer 'b' used after 'free' [-Werror=use-after-free]`.
- **Correction:** §2.7. Line 40 is invisible to Memcheck, because the only memory it touches is the valid stack variable `b`, but it is still a lifetime misuse.

### AI error 3 — Inaccurate detail about initialisation
- **AI claim:** *"…and the NUL terminator is copied."*
- **Why it is wrong:** the copy loop runs `for (i = 0; i < len; i++)`, which copies only the 5 visible characters. The terminator is **not** copied from the source. It is written separately at line 30 (`p->name[len] = '\0'`). The conclusion ("no uninitialised read") still holds, but the justification was wrong. If line 30 were missing, byte 5 of the buffer would be uninitialised, and printing the name with `%s` would trigger a "Conditional jump … uninitialised value" report inside `printf`/`strlen`.
- **Correction:** §3, item 2.

### AI error 4 — Incomplete: "where the bug happens" for the leak
- **AI claim:** *"Line 69 is where the omission occurs."*
- **Why it is incomplete:** line 69 is only the call. The reference is actually destroyed at **line 41** (`free(p)`) inside `person_free_partial`, which is also where the fix belongs (free `p->name` before `p`). Fixing it only in `main` would leave the same leak in the error path at lines 57/59, which also call `person_free_partial`.
- **Correction:** §1.3.

### Lesson
The AI classified every Valgrind message correctly, which is the easy part because the message text says it. Its mistakes were in the **reasoning around** the messages: who owns the stdio buffer, what "not reported" means, and exactly which line drops ownership. Each one was caught by checking against the source line by line or by running one extra Valgrind experiment.

---

## References
- Valgrind User Manual, *Memcheck: a memory error detector* (error messages, leak kinds, `--track-origins`, freed-blocks queue `--freelist-vol`): https://valgrind.org/docs/manual/mc-manual.html
- Valgrind User Manual, *Using and understanding the Valgrind core* (`--run-libc-freeres`): https://valgrind.org/docs/manual/manual-core.html
- SEI CERT C, *MEM30-C. Do not access freed memory*: https://cmu-sei.github.io/secure-coding-standards/sei-cert-c-coding-standard/rules/memory-management-mem/mem30-c
- SEI CERT C, *MEM31-C. Free dynamically allocated memory when no longer needed* (leaks)
