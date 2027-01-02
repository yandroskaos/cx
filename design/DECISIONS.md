# Decisions

What both of us agreed, with the reason and the date. Proposals live in SKETCH.md (or below, under Open) until
they're agreed.

## Decided

- **2026-12-22: Cx is a second syntax for C that compiles to C**, in the spirit of cpp2. Why: C covers a mutable
  machine and a smaller C isn't the point; what's worth changing is its defaults (simpler, better, safer), and
  compiling to C keeps every platform, compiler and library C has.
- **2026-12-22: the name is Cx**, and it's designed by both of us together (neither leads alone).
- **2026-12-22: a private repository, `yandroskaos/cx`**, set up like Pith's (design notes, then the code).

### Simple types (2026-12-22)

| Cx | C |
|---|---|
| `i8` `i16` `i32` `i64` | `int8_t` `int16_t` `int32_t` `int64_t` |
| `u8` `u16` `u32` `u64` | `uint8_t` `uint16_t` `uint32_t` `uint64_t` |
| `isize` | `ptrdiff_t` |
| `usize` | `size_t` |
| `f32` `f64` | `float` `double` |
| `bool` | `bool` |
| `void` (only behind a pointer: `*void`, `^void`) | `void` |

```
hash = (hash ^ byte) *% 1099511628211;     // wraps on purpose: FNV-1a
total += price;                            // overflow stops the program, in every build
```

1. **Integers have their size in their name**: `i8` to `i64`, `u8` to `u64`, and `isize`/`usize` for the machine's
   word (`isize` is the default for literals). **Floats are `f32` and `f64`**, **`bool` is its own type**. Why:
   `int`, `long` and `short` change size with the platform, and `char` is signed or not depending on the compiler.
2. **No `char`**: bytes are `u8`, and `'a'` is an untyped integer. **No `void` return type**: a function that returns
   nothing has no `-> T`; `void` only exists behind a pointer.
3. **C's own types, `c_int`, `c_long`, `c_char` and the rest, exist only to declare C functions**; values convert to
   and from them at the boundary. (Rust's FFI does the same.)
4. **Overflow is an error in every build, signed and unsigned**: the program stops. Why: in C, signed overflow is
   undefined and unsigned overflow wraps silently; either way a wrong number goes on. C: `__builtin_add_overflow`
   and the like, so the generated C never has undefined behaviour.
5. **`+%`, `-%` and `*%` wrap on purpose** (two's complement). Why: hashes and checksums need it, and the operator
   says it's intended. (Zig has the same operators.)
6. **Division by zero, and shifting by the type's width or more, are errors in every build.** Why: both are
   undefined in C.
7. **Converting between number types takes `as` and is checked**: `300 as u8` stops the program rather than giving
   44. Cutting bits on purpose gets its own spelling (with conversions). **`bool` converts to a number with `as`**
   (0 or 1); the other way is a comparison, `x != 0`.
8. **A failed check stops the program with a message saying where in the Cx source** (file and line). (Claude's
   addition when recording: to confirm.)

### Declarations and mutability (2026-12-22)

```
type Node = struct
{
    value: i32;
    next: ?^Node;                    // fields: no let/var, only what their pointers allow
}

fn push(var cursor: ^*Node, node: *Node)   // changes the caller's pointer
{
    *cursor = node;
}

limit: i32 = 10;                     // let left out: immutable
let other: i32 = 20;                 // the same, spelled out
var count: i32 = 0;                  // mutable
```

1. **Mutability belongs to places** (variables, and what pointers point to), not to values or types. Everything
   is immutable unless declared otherwise. Why: the safe choice should be the short one (fun-lang's C VM needed
   ~300 consts added by hand), and a place is the one thing that can change.
2. **Variables: `let` for immutable, `var` for mutable.** `let` can be left out anywhere it could go (locals,
   globals, parameters); `var` is always written. Why: symmetric and explicit, while the common case stays short.
   C: `let x: i32 = 0` is `int32_t const x = 0`; `var x: i32 = 0` is `int32_t x = 0`.
3. **Pointers: `*T` reads the T, `^T` reads and writes it.** Each level of a pointer to a pointer says it with one
   character: `^*Node` writes a pointer that only reads its Node (C: `Node const**`), `*^Node` reads a pointer that
   writes its Node (C: `Node* const*`). `?` makes a pointer nullable: `?*T`, `?^T`. Why: the access is part of
   the pointer you choose, so no parentheses are ever needed (an earlier `!` sigil after a type needed them for
   pointers to pointers).
4. **Slices: `[*]T` reads, `[^]T` writes** (first spelled `[*]T`; `[*]T` since Views and owners, for symmetry). Why: they compose with the element type better than a sigil in front
   (`[^]*Node`: a writable slice of read-only pointers).
5. **Fields have no mutability of their own**: they're part of whichever variable holds the struct, so a `var`
   struct's fields can all change and a `let` one's can't. A field's pointer type still says what it allows.
   Immutability is shallow, as in C: a `let` struct with a `^Node` field can still write that Node. Why: a field
   isn't a place of its own; deep immutability would need Rust's kind of ownership (who may write), which Cx leaves out.
6. **Functions and types have their own keywords: `fn name(...) -> T {...}` and `type Name = ...`.** Why: easier
   to read than a uniform `name: type = value` for everything.
7. **Dereference is C's prefix `*p`, and `.` reaches through pointers** (`node.value` for a `*Node` or a `^Node`,
   C's `->`). Reading through `*p` works with either pointer; writing (`*q = 5`) needs a `^`. Why: the most
   readable, and the check comes from the type, as in C.

### Type inference and literal types (2026-12-22)

```
let limit = 10;              // isize: no context, so the default
var count: u8 = 0;           // u8: the literal takes the declared type
var total := 0;              // error: a var with only a literal to go by must say its type
size := 1 << 40;             // isize, computed exactly before it gets its type
x: u8 = 300;                 // error: 300 doesn't fit a u8
ratio: f64 = 1;              // fine: an integer literal can become a float
whole: i32 = 2.0;            // error: a literal with a fraction never becomes an integer
p := &count;                 // ^u8: count is var
q: *u8 = &count;             // read-only on purpose: ^ converts to * on its own
```

1. **Inference leaves the type out**: `let x = v`, `var x = v`, and `x := v` when `let` is left out too (`:=`
   is `name: type = value` without the type; the `:` stays, since `x = v` is an assignment). Why: no new
   operator, only an optional part.
2. **Variables may infer their type; parameters, return types and fields never do.** Why: a signature or a
   struct is the interface you read to learn what something takes and holds, and C needs it written anyway.
3. **Literals are untyped until their use gives them a type** (a declared type, a parameter, the other operand),
   and must fit it, checked when compiling: no silent wrapping. Constant expressions are computed exactly
   before they get a type. Why: with no implicit conversions, a literal with a fixed type would need a cast
   for every variable of another type. (Go does the same.)
4. **With no context, an integer is `isize` and a number with a fraction is `f64`.** Why: the machine's word,
   as Go does, rather than C's `int`.
5. **Integers can become floats; a literal with a fraction never becomes an integer**, not even `2.0`. Why: an
   integer variable should only ever hold what was written as an integer.
6. **No suffixes** (`5u8`): the type comes from the declaration, or from `as` (`5 as u8`).
7. **`true` and `false` are `bool`; `'a'` is an untyped integer; `null` takes its type from its use** (so
   `x := null` is an error).
8. **`&x` gives the most the place allows: `^T` when `x` is `var`, `*T` when it's `let`.** Narrowing to `*T`
   is a conversion that's always allowed. Why: inference never invents a write access, and never loses one
   without saying so.
9. **A `var` whose type would come only from an untyped literal must say its type**: `var count := 0` is an
   error, `var count: usize = 0` isn't; `let limit := 10` is fine (an `isize`). Why: the default only matters
   where the value will change, and there the right type is the writer's call (a counter usually ends up
   compared with a length, a usize; a balance goes below zero, signed). With `isize` as the default for `let`s,
   nothing crashes on a subtraction and no inferred counter hides a mismatch. (Zig has a stricter version.)

Known rough edge: an inferred `isize` against a `usize` length (`i < values.length`) is an error, since there
are no implicit conversions. Loops infer their index from the range they walk, which covers the common case (see Loops).

### Loops (2026-12-22)

```
for i in 0..n { ... }                     // 0, 1, ..., n-1
for i in 0..n reversed { ... }            // n-1, ..., 1, 0: the same numbers, the other way
for value in values { ... }               // each item of a slice, a copy
for i, value in values { ... }            // with its index
for ^item in bytes { *item = 0; }         // writes each item of a [^]T: item is a ^T
while node != null { ... }
while i < n : i += 1 { ... }              // the step runs after each pass, after a continue too
loop { ... }                              // until a break or a return
for row in rows as outer
{
    for cell in row { if cell == 0 { continue outer; } }
}
```

1. **Three loops: `for` walks a range or a slice, `while` repeats while a condition holds, `loop` repeats until
   a `break` or `return`.** C's `for (init; cond; step)` and `do ... while` are gone. Why: almost every C loop
   is one of the three, and the general `for` is where loops go wrong.
2. **Ranges are half-open, `a..b`**: `a` up to `b`, `b` left out. **The index takes its type from the range**:
   in `0..values.length` the untyped `0` takes `usize` from the length, so the index is a `usize` (fixing the
   rough edge of literal types); two typed ends must agree. C: `for (size_t i = 0; i < n; i++)`.
3. **`a..b reversed` walks the same numbers backwards**: [a, b) from `b - 1` down to `a`; the ends stay where
   they are, only the direction changes. The word goes after the range, so the range reads first and isn't
   mistaken for one with swapped ends. Not `b..a`: which ends are in would get unclear (`n..0`
   reads as starting at `n`, which `0..n` leaves out), and the direction would depend on the values (a range
   meant to be empty, `start..end` with `end < start`, would silently run backwards). The direction comes from
   the code, never from the data. C: `for (size_t i = n; i-- > 0;)`.
4. **Loop variables are immutable** in the body. Why: an index that changes under the loop is a classic bug.
5. **Walking a slice gives copies; `for ^item in s` gives a `^T` to each item of a `[^]T`**, to write it. Why: the
   sigil already means "writes"; no reference type is needed, it's a plain pointer. C: `T* const item =
   &s.items[i];`. Items need no bounds checks inside: the loop stays inside the slice.
6. **`while` takes an optional step, `while cond : step`**, run after every pass, a `continue` included. Why: it's
   the one thing C's `for` does that a `while` can't, and a step written at the end of a body is skipped by
   `continue`. (Zig has the same form.)
7. **Labels: `as name` after a loop's head; `break name` and `continue name`.** Why: leaving two loops at once
   needs a flag or a `goto` in C; `name:` would look like a declaration in Cx.
8. **Braces are always required, and conditions take no parentheses.** Why: a body that only looks like it's
   inside the loop (or the if) is gone ("goto fail").

### Statements (2026-12-22)

```
if count > 0 { ... } else if count == 0 { ... } else { ... }
sign := if x < 0 { -1 } else { 1 };          // if as an expression: C's ?:
total += value;                               // no ++ or --
if (flags & MASK) == 0 { ... }               // parentheses required: & mixed with ==

var cursor: ?*Node = head;
while cursor != null
{
    total += cursor.value;                    // narrowed: checked, unchanged since
    cursor = cursor.next;                     // assigned: ?*Node again from here
}
```

1. **`if`: braces required, no parentheses, and the condition must be a `bool`** (`if count` is an error; write
   `if count != 0`). Why: no implicit conversions, so no truthiness either.
2. **`if` is also an expression**, `if c { a } else { b }`, and replaces `?:`. Why: reads better, nests without
   puzzles (`a ? 1 : b ? -1 : 0`), and leaves `?` meaning only "nullable". C: `?:`.
3. **Checking for null narrows the place checked, under its own name**, for as long as nothing could have changed
   it: a `let` or a parameter stays narrowed; a `var` until it's assigned or its address is taken; a field until
   it's assigned, or until any call or write through a pointer in between. Narrowing follows early exits (`if p ==
   null { return; }`), `&&`, and the `else` side of `== null`. Where the compiler can't keep it, the error says
   what may have changed it. Why: no second name for the same thing (Swift's `if let` fills code with them), and
   the rule is one sentence; structured control flow (no `goto`) makes it straightforward to follow. C: a plain
   `!= NULL`; the narrowing is the compiler's.
4. **`match` replaces `switch`**: no fallthrough, several values per case, exhaustive (every enum value, or an
   `else`), constants as cases. Its syntax is settled with sum types, which need it too. C: a `switch` with a
   `break` in every case.
5. **Assignment is a statement, not an expression**: no `if x = y`, no `a = b = c`, no comma operator. The
   compound assignments (`+= -= *= /= %= &= |= ^= <<= >>=`) stay.
6. **No `++` or `--`**: `i += 1`. Why: they're how two changes end up in one expression (`items[length++] =
   x`), and ranges took most of their uses.
7. **No `goto`.** Why: its uses are covered by labelled `break` and `continue`, `defer` (for cleanup) and `loop`
   with `match` (for state machines). It can come back if a real need shows up.
8. **Mixing bitwise operators (`& | ^ << >>`) with comparisons needs parentheses**: `x & mask == 0` is an error.
   Why: C's precedence makes it `x & (mask == 0)`; requiring parentheses keeps the meaning a C reader expects,
   rather than changing the precedence silently.
9. **`return`, `break`, `continue`, blocks and `;` are as in C.** Returning several values is for later.

### Function types (2026-12-22)

```
type NativeFunction = fn(arguments: *Value, out: ^Value, data: *void) -> i32;
type Compare = fn(*Node, *Node) -> i32;          // parameter names optional in a type

var handler: fn(i32) -> i32 = first;
handler = second;                                // naming a function gives its pointer: no &
result := handler(1);

fn fail(message: [*]u8) -> never { ... }
if node == null { fail("no node"); }
use(node.value);                                 // narrowed: fail doesn't come back
```

1. **A function type is written as a declaration without a name or a body: `fn(i32, i32) -> i32`.** Parameter
   names are optional and don't change the type. C: `int32_t (*)(int32_t, int32_t)`.
2. **A function type already is a pointer**: no `*` or `^` in front (`^` would mean writing the code, and C only
   ever handles pointers to functions). `?fn(...)` is nullable, checked like any nullable. Naming a function gives
   its pointer; calling one is `f(x)`; a `var` of a function type can be reassigned.
3. **A `fn` type can't capture local variables**: it's exactly a C function pointer, so it can be handed to C
   (`qsort`). Context goes in an explicit pointer, as in C, or in a lambda (see Lambdas).
4. **`-> never` marks a function that doesn't return**, checked by the compiler. Why: narrowing needs to know the
   path past `fail(...)` is only reached when the check passed. C: `_Noreturn`.
5. **No variadic Cx functions** (pass a slice; `...` only declares C functions such as `printf`), **no default or
   named arguments, no overloading.**

### Lambdas (2026-12-22)

```
fn count_if(values: [*]i32, keep: closure(i32) -> bool) -> usize { ... }

fn count_above(values: [*]i32, limit: i32) -> usize
{
    return count_if(values, fn(value: i32) -> bool { return value > limit; });
}
```

C:

```c
struct count_above_lambda_1 { int32_t const* limit; };          // what it captures

static bool count_above_lambda_1_run(void const* context, int32_t const value)
{
    struct count_above_lambda_1 const* captured = context;
    return value > *captured->limit;
}

size_t count_above(Slice_i32 const values, int32_t const limit)
{
    struct count_above_lambda_1 context = {.limit = &limit};      // on the stack
    return count_if(values, (Closure_bool_i32){.run = count_above_lambda_1_run, .context = &context});
}
```

1. **A lambda is a function written in place, in the long form**: `fn(value: i32) -> bool { ... }`, parameters and
   result type written, as in a declaration. Why: predictable, and the same rule as signatures (they never infer).
   A shorter form can come later if real code asks for it.
2. **It's lifted into a named function** (`<function>_lambda_<n>`) **that takes a context: a struct of what it
   captures**, built on the stack where the lambda is written. Why: plain C, no runtime, nothing hidden.
3. **Captures are found by the compiler and taken by reference**, with our mutability: capturing a `var` lets the
   lambda change it (a `^` in the context), a `let` only read it (a `*`).
4. **Closures don't escape**: a closure can be passed to a function, kept in a local, and called; it can't be
   stored in a field or a global, or returned, and a closure parameter can only be called or passed on. Why: the
   context lives on the stack, so a closure must not outlive what it captures; that's checked locally, with no
   allocation. What must be stored (handlers registered for later) keeps C's pattern: a `fn` and an explicit
   context pointer, whose memory someone visibly owns. (Swift's non-escaping closures and D's scope delegates
   work this way.)
5. **The type is `closure(i32) -> bool`**: two words, the function and its context. C: `struct { bool
   (*run)(void const*, int32_t); void const* context; }`. **A lambda that captures nothing converts to a plain `fn`**,
   so it can still go to C (`qsort`).

### String literals (2026-12-22)

```
greeting := "hello";              // [*]u8, length 5
size := "é".length;               // 2: UTF-8 bytes
puts("hello");                    // the same kind of literal as a C string: *c_char, zero-terminated
var buffer: [16]u8 = "hello";     // a writable copy; the rest is zeros
newline: u8 = '\n';

usage :=
    \\usage: fun FILE
    \\  runs FILE's main
;
```

1. **A string literal is its UTF-8 bytes, stored statically, and untyped**: it becomes a read-only `[*]u8` (the
   default) or a `*c_char` when that's what its use expects. Every literal ends in a zero byte, so the C string is
   always safe. Why: the same rule as numeric literals (the use decides), and C functions take literals with no
   conversion. Only literals: a `[*]u8` from anywhere else needs an explicit step to become a C string (interop).
   C: `(Slice_u8){.items = (uint8_t const*)"hello", .length = 5}`, or the plain `"hello"`.
2. **Literals are read-only**: no `[^]u8` comes from one (writing a literal is undefined in C). A writable copy is
   an array initialized from it, `var buffer: [16]u8 = "hello"`: zeros after it, an error if it doesn't fit.
3. **Escapes: `\n \t \r \\ \" \' \0`, `\xFF` for a byte, `\u{1F600}` for a code point** (written as its UTF-8
   bytes). No octal escapes (`\012` reads like a decimal number).
4. **A character literal is one ASCII character or one escape**, an untyped integer. `'é'` is an error: its value
   (233) isn't the bytes `"é"` holds; write `'\u{E9}'` (the code point) or `0xC3` (a byte).
5. **No implicit joining of adjacent literals** (C's `"a" "b"`). Why: a missing comma in a list of strings silently
   joins two of them.
6. **Multi-line text is a run of lines each starting with `\\`** (as in Zig): each line gives what follows its
   `\\`, raw (no escapes), and the lines are joined with `\n` (none after the last; an empty `\\` line adds one).
   What's before the `\\` is the code's indentation, not the text's. Why: no rule for stripping indentation, and
   no closing delimiter that the text could contain. C: one literal per line, `"usage: fun FILE\n" "  runs..."`.

### Slices and arrays (2026-12-22)

```
fn sum(values: [*]i32) -> i64 { ... }

var buffer: [16]u8 = "hello";
total := sum(numbers[..]);       // an array becomes a slice only by slicing it
head := buffer[0..5];            // [^]u8: buffer is var
tail := head[2..];               // from 2 to the end
head[0] = 'H';                   // checked: 0 < head.length
same := equal(head, "Hello");    // contents; == isn't defined on slices
```

C:

```c
struct Slice_u8    { uint8_t const* items; size_t length; };
struct SliceMut_u8 { uint8_t* items; size_t length; };
```

1. **A slice is a pointer and a length, passed by value**: `[*]T` is `Slice_T` (`T const* items`), `[^]T` is
   `SliceMut_T` (`T* items`), one struct per element type, made when used; compound types are mangled
   (`[*]*Node` is `Slice_Node_const_ptr`). `[^]T` converts to `[*]T` on its own. `s.length` is a `usize`, `s.items` a
   `*T` or `^T`. Why: most of C's memory bugs are a pointer that lost its length.
2. **Indexing is checked in every build**, like overflow: `s[i]` with `i >= s.length` stops the program. C: a small
   `static inline` function. **The index is a `usize`** (a literal fits; an `isize` takes `as`, checked). Writing
   `s[i] = x` needs a `[^]T`. Loops over a slice need no checks.
3. **Slicing takes a range: `s[a..b]`, `s[a..]`, `s[..b]`, `s[..]`**, half-open as in loops, checked once (`a <= b <=
   length`), and keeps the slice's kind.
4. **`[N]T` is a fixed array, and a value**: assigning copies it (C: `memcpy`); as a field it's a plain C array, so
   layouts match C. **Arrays aren't passed or returned by value** (pass a slice): C can't without wrapping, and a
   big copy shouldn't be invisible. `a.length` is a constant; indexing is checked (when compiling, for a literal).
5. **An array becomes a slice only by slicing it, `buffer[..]`**: a `[^]T` for a `var` array, a `[*]T` for a `let`
   (as with `&x`). Why: no implicit conversion apart from narrowing mutability.
6. **No pointer arithmetic**: `p[i]`, `p + 1` and `p - q` are gone; a pointer is one item, memory is walked with
   slices. Making a slice from a pointer and a length is the one unsafe step (with unsafe and interop).
7. **Slices aren't nullable**: the empty slice is `[]` (C: `{NULL, 0}`); no `?[*]T`.
8. **`==` isn't defined on slices; `equal(a, b)` compares contents** (C: a loop, `memcmp` for bytes). Why: `==` stays
   a single comparison everywhere; identity is `a.items == b.items`.
9. **A slice is a view: it never owns what it shows** (a literal, an array, C's memory, another slice). Copying it
   copies the view, never the items, and freeing is never its job. **Read-only means "I can't write through this",
   not "nobody writes it"**: a `[*]T` and a `[^]T` may show the same memory, as with `*T` and `^T` (a view says nothing about who else sees the memory).
10. **A pointer or a slice into a local can't escape its function**: `return &count`, `return buffer[..]`, or
   storing one in a global or a field, is an error; passing it to a call is fine. Why: the common dangling
   pointer, caught by a check local to one function, as for closures. What a callee does with it isn't checked
   (that would need lifetimes in signatures, which Cx leaves out).

### Views and owners (2026-12-22)

| | one item (length known when compiling) | many items (length at runtime) |
|---|---|---|
| **read view** | `*T` | `[*]T` |
| **read-write view** | `^T` | `[^]T` |
| **owner** | `@T` | `[@]T` |

1. **Pointers and slices are one family**: a pointer is a view of exactly one item, a slice a view of a length
   known at runtime. **The same marks mean the same in both columns**: `*` reads, `^` writes, `@` owns; the
   brackets say a length comes with it. So the read-only slice is `[*]T`, not `[*]T`. Why: the rules (`^` narrows to
   `*`, views never free, owners move, views don't escape their function) then hold for both columns at once.
   (yandroskaos's framing: a pointer is a slice of size 1.)
2. **Both columns stay separate types**, rather than pointers being slices of length 1. Why: the length known
   when compiling is what makes a pointer one word, laid out as C's `T*` (exact interop), non-null with no runtime
   check, and readable in C (`Config const* config`, `node.value`, not `node[0].value`).
3. **The columns connect**: `&s[i]` gives a `*T` or `^T` to one item (checked like any index), and `p[..]` makes a
   pointer a slice of length 1.
4. **Views point anywhere** (the heap, the stack, statics, C's memory), **are copied freely and never free.**
   Pointers to locals are views: out-parameters (`remainder: ^i32`), structs lent rather than copied, slices of
   stack arrays.
5. **Owners point to the heap only, and moving is the only way they're copied**: assigning one, passing it to an
   owner parameter or returning it moves it, and the old name can't be used after. A real copy is explicit
   (`copy(x)`, a new allocation). **Whoever holds an owner frees it**, explicitly (no destructors; `defer` pairs
   with it). In C an owner is a plain `T*`: all of it is checked when compiling. A view taken from an owner follows
   rule 10 of slices (it can't escape the function).
6. **Fields can own** (`next: ?@Node`): a struct with an owning field must be used up as an owner. Trees are owners
   all the way down (`left: ?@Node`). **Shared or cyclic shapes** (parent pointers, doubly linked lists, graphs, a
   VM heap) **have one owner of the whole** (an arena, a pool, a collector), and their nodes point at each other
   with views kept in fields. Those are C's raw pointers: no separate raw type, and unchecked for dangling, as in C.
7. **Owners are linear: every owner is used up exactly once on every path** (moved, returned, or freed), so a
   forgotten free is a compile error, as are using it after a move and freeing it twice. Where paths join, each
   has used it up or none has. Why: moving is mandatory, and a leak is the bug linearity catches that affine types
   don't; `defer` keeps the free written once. Checked by following paths, as narrowing does.

### Allocation and freeing (2026-12-22)

```
node := new Node { value = 5, next = null };    // @Node, initialized; out of memory stops the program
spare := try new Node { value = 6, next = null }; // @Node, or out_of_memory passed up (see Errors)
bytes := new [4096]u8;                          // [@]u8, all zeros
resize(&bytes, 8192);                           // grown where it is; new items are zeros
free(bytes);

fn free_list(head: ?@Node)
{
    if head != null
    {
        next := head.next;                      // moved out of a field: head is now a shell
        free(head);                             // a shell can only be freed
        free_list(next);
    }
}
```

C:

```c
Node* const node = cx_allocate(sizeof(Node));   // malloc, stopping the program on null
*node = (Node){.value = 5, .next = NULL};
```

1. **`new`, `free`, `resize`, `take`, `replace` and `copy` are built in** (until generics can write them). They map
   to `malloc`, `calloc`, `realloc` and `free`.
2. **`new T {...}` makes one item from a value**: no uninitialized memory, as for every variable.
3. **`new [n]T` makes a buffer filled with zeros**, a `[@]T`. C: `calloc`, which also catches `n * size` overflowing.
   Any other fill is a loop (`for ^item in bytes`).
4. **Running out of memory stops the program** (with the usual message), so `new` gives an `@T`. **`try new` passes
   the built-in error `out_of_memory` up, and `new ... catch` handles it**, for code that can recover; the same for
   `resize`. (First decided as `try new` giving a `?@T`; changed with Errors, so `?` means absent, never failed.)
5. **`free(p)` uses an owner up.** Freeing a struct that still owns its fields is an error: move or free them first.
6. **Moving a field out of an owner you hold is allowed**: the owner becomes a shell, which can only be freed or
   have an owner put back. **Through a view the struct stays whole**: `take(&node.next)` leaves `null`,
   `replace(&node.next, other)` leaves `other`. (Rust allows the same partial moves out of a `Box`.)
7. **`resize(&place, n)` changes an owner's buffer where it is** (`realloc`); new items are zeros. (First decided as
   `x = resize(x, n)`, using the old owner up; changed 2026-12-28, see the seventh milestone's checker details.)
8. **`copy(x)` is a new allocation of the same items, only when they own nothing**: a shallow copy of owners would
   end in a double free; a deep copy is a function of your own, kept honest by linearity.
9. **Owners are `malloc`/`free` memory only. Other allocators (arenas, pools) hold a `[@]u8` block and hand out
   views**, freeing everything when the arena is freed. Why: an `@T` always goes to `free`, so nothing is freed by
   the wrong allocator.
10. **Owners from C** (`strdup`, a library's `create`) are declared `?@T`, and go to `free` or to the library's
   own `destroy` declared as taking an `@T` (with interop).

### Struct literals (2026-12-22)

```
origin := Point { x = 0, y = 0 };               // C: (Point){.x = 0, .y = 0}
config := Config { size = 64, .. };             // the rest are zeros, on purpose
var table: [256]u8 = [1, 2, ..];                // array literal, then zeros
list := new List { head = node, .. };           // node is moved in
```

1. **`Type { field = value, ... }`, with `=`** (`:` means "has the type"), fields in any order. C: a compound literal
   with designated initializers, in the order written.
2. **Every field must be written; `..` zeroes the rest on purpose**, and only when zero is valid for all of them
   (numbers, `bool`, `?` pointers, empty slices, arrays of those). Why: C's silent zeros would make a non-null
   pointer or an owner null, and a new field would get a zero everywhere without anyone noticing.
3. **The type name is always written**, for now: `{` also opens blocks; leaving it out can come once the parser
   shows it isn't ambiguous.
4. **Array literals: `[1, 2, 3]`**, the length matching the type's, or ended with `..` for zeros.
5. **An owner written into a literal is moved in.**
6. **No default values in struct declarations** for now (C has none; with initialization).

### Defer (2026-12-22)

```
fn read() -> i32
{
    buffer := new [4096]u8;
    defer free(buffer);
    if fill(buffer[..]) == 0 { return -1; }
    return parse(buffer[..]);
}
```

C:

```c
int32_t read(void)
{
    uint8_t* const buffer = ...;
    if (fill(...) == 0) { free(buffer); return -1; }
    int32_t const result = parse(...);    // the value is computed before the cleanup
    free(buffer);
    return result;
}
```

1. **`defer statement;` or `defer { ... }` runs when its block exits**, in reverse order of the defers. The block,
   not the function (Zig, not Go): a defer in a loop runs on every pass.
2. **In C, the deferred code is copied before every way out of the block** (its end, each `return`, `break` and
   `continue`), a returned value computed first. Why: what you'd write by hand; a `goto cleanup` is shorter but
   harder to follow.
3. **A defer body can't leave**: no `return`, `break` or `continue` in it.
4. **`defer free(x)` is `x`'s use-up on every path**: `x` can still be viewed after it, not moved or freed again.
5. **A call to a `-> never` function doesn't run the defers**: it doesn't return (C's `exit`).

### Errors (2026-12-22)

```
type ReadError = error { end_of_file, too_long };
type LoadError = error { ..ReadError, bad_magic };    // includes all of ReadError

fn read_header(file: ^File) -> Header fails ReadError { ... return end_of_file; ... }

fn load(path: [*]u8) -> @Image fails LoadError
{
    image := new Image { .. };
    errdefer free(image);                       // on the error paths only
    header := try read_header(file);            // on error: free(image), then return it
    size := parse(text) catch 0;                // a value instead
    data := read_body(file) catch error
    {
        log(error);
        return bad_magic;
    };
    return image;                               // on success: moved out
}
```

C:

```c
ReadError read_header(File* const file, Header* const result);
```

1. **An error type is a set of names, `error { ... }`; one can include another (`..ReadError`).** In C every name
   gets one number for the whole program (0 is success), so a smaller set converts to a larger one on its own,
   for free. Why: passing errors up across functions with different sets needs no conversion code. (Zig.)
2. **A function that can fail says so: `-> T fails E`**, and returns either a value or an error name. C: the error
   is the return value, the result goes out through a pointer: the convention C programmers write by hand.
3. **The caller must deal with it: `try` passes the error up** (the caller's set must include it), **`catch` handles
   it** (`catch value`, or `catch error { ... }` whose block gives a value or leaves). **Ignoring it is a compile
   error**, and a value only exists on the success path. C: `if (error != 0) { /* defers */ return error; }`, no
   exceptions, no unwinding. Why: Go's `if err != nil` everywhere is one word; `std::expected` can be ignored and
   read on failure; neither here. (Zig; `try` marking the call as in Swift.)
4. **`errdefer` runs only when its block is left with an error.** With linearity, `errdefer free(x)` uses `x` up on the
   error paths; on the success path it must still be used up (returned, moved, freed).
5. **Errors carry no data**, only their name: details go through an out-parameter or a log, until sum types.
6. **Bugs aren't errors**: a failed check (an index, overflow) stops the program; `fails` is for expected failures
   (a missing file, bad input). (Joe Duffy, "The Error Model".)

### Sum types and match (2026-12-22)

```
type Color = enum { red; green; blue; };
type Value = enum
{
    number: f64;
    string: @String;
    list: ^List;
    pair: struct { first: i32; second: i32; };
    nothing;
};

v := Value.number(3.5);
match value
{
    number { total += value.number; }          // value.number only exists in this arm
    string, list { count += 1; }
    nothing { }
}
match token := next_token() { ... }            // an expression gets a name once
if value is number { use(value.number); }
name := match color { red { "red" } green { "green" } blue { "blue" } };
```

C:

```c
enum ValueKind { Value_number, Value_string, Value_list, Value_pair, Value_nothing };
struct Value
{
    enum ValueKind kind;
    union { double number; String* string; List* list; struct { int32_t first; int32_t second; } pair; };
};
```

1. **`enum` is both the plain enum and the sum type**: a case is a name, or a name with a type (written like a
   field). A plain enum is a C `enum` (values can be set for interop: `red = 1`); one with data is a tag and a C11
   anonymous union. **C's untagged `union` exists only for interop.** Why: one concept, not two; reading the wrong
   member is the bug a sum type removes.
2. **Values are made with the type's name: `Value.number(3.5)`, `Value.nothing`, `Color.red`** (as struct literals).
3. **`match` narrows the matched name itself; there are no bindings**: in the `number` arm `value.number` is
   allowed, elsewhere it's a compile error. An expression is named once, `match name := expression`; one case
   alone is `if value is number`. The narrowing ends when something could change the value, by the rules of null
   checks. Why: no second name for the same thing, as with null checks.
4. **Arms are `pattern { block }`, as in `if`**, so `match` is an expression the same way. Several cases share an
   arm (`string, list`); `else` takes the rest; every case must be handled; no fallthrough. On integers, constants
   and ranges (`'0'..'9'`).
5. **A case holding an owner makes the value own it** (it must be used up). Matching through a view lends it (in
   the arm, `value.string` is a view); moving it out of a value you hold leaves a shell, as with fields.
6. **Later**: `?T` for values that aren't pointers (generics), errors with data (a sum type after `fails`), nested
   patterns (`pair { first = 0 }`).

### Fixes after a review of the whole (2026-12-23)

```
for i in 0..(n as usize) as outer { ... }     // the label is the as after the range; a cast there takes ()
if p == (Point { x = 0, y = 0 }) { ... }      // a struct literal in a head takes ()
let limit := 10;                              // an untyped constant: an isize, a usize, a u8... where used
first := values[limit];                       // fine: limit takes usize here
```

1. **In a loop head, an `as` after the range is the label; a cast there needs parentheses.** Why: `0..n as outer`
   would also read as casting `n` to a type `outer`.
2. **A struct literal directly in the head of an `if`, `while`, `for` or `match` needs parentheses.** Why: the
   parser can't tell which `{` starts the body. (Rust's rule.)
3. **A mark narrows on its own (`^` to `*`) only if every mark outside it is `*` after the conversion**: `^^T` to
   `*^T`, `^^T` to `**T`, `*^T` to `**T`, `[^]T` to `[*]T`; never `^^T` to `^*T`, or `[^]^T` to `[^]*T`. Why: with a
   `^` left outside, a read-only pointer could be stored into a slot that others see as holding a `^`, and then
   written through (`*q = &constant; *p = 7;`). C refuses `T**` to `T const**` for this reason; this is C++'s rule.
4. **Owners can't be items of arrays or slices** (no `[@]@T`, no `[N]@T`), for now. Why: linearity tracks owners by
   name, and items have none; collections of nodes have one owner of the whole and hand out views.
5. **A `let` initialized by a constant expression is an untyped constant**: it takes its type where it's used,
   as a literal does (so `values[limit]` works). A `let` from anything else has its type. (Go's `const`.)
6. **Evaluation is left to right** (operands and arguments), stricter than C, which leaves it unspecified. A `try`,
   or an `if` or `match` expression with statements in its arms, is lowered to temporaries in that order; other
   expressions stay C expressions (an `if` with single values in its arms is a `?:`).

### Unsafe (2026-12-23)

```
unsafe
{
    bytes := slice(pointer, length);          // [*]u8 from C's pointer and length
    node := data as *Node;                    // a *void from a callback, reinterpreted
    total += unchecked(values[i]);            // no bounds check, here only
}
leak(table);                                  // an owner used up on purpose, never freed: safe
```

1. **`unsafe { ... }` blocks, and `unsafe fn` for functions callable only inside one.** What they allow is a closed
   list: `slice(pointer, length)`; reinterpreting a pointer (`p as *u8`, `*void` to `*T`); integers to and from
   pointers; `adopt(p)`, making a view an owner (memory C allocated); reading a member of a C `union`;
   `unchecked(s[i])`, an index with no bounds check.
2. **Every other check stays on inside `unsafe`**: overflow, null narrowing, linearity, views not escaping. **No
   compiler flag turns checks off.** Why: unsafe widens what you can do, it doesn't switch the language off; a hot
   loop marks the exact place with `unchecked`.
3. **`leak(x)` uses an owner up without freeing it, and is safe**: a leak can't corrupt memory, but linearity wants
   it written.

### Interop (2026-12-23)

```
extern "stdio.h"
{
    type FILE;                                // opaque: only behind pointers
    let stdin: ^FILE;                         // a macro works too: the name is emitted as it is
    let EOF: c_int;
    fn puts(text: *c_char) -> c_int;
    fn printf(format: *c_char, ...) -> c_int;
    fn fgets(buffer: ^c_char, size: c_int, stream: ^FILE) -> ?^c_char;
}
extern "stdlib.h"
{
    fn strdup(text: *c_char) -> ?@c_char;     // the declaration says: the caller owns the result
}
extern "time.h"
{
    type tm = struct { tm_year: c_int; tm_mon: c_int; };   // the header's struct: only the fields used
}
export fn checksum(data: [*]u8) -> u32 { ... }             // in the generated header, for C callers
```

1. **C is declared by hand in `extern "header" { ... }` blocks.** The transpiler emits `#include <header>` and no
   prototypes of its own, **so the C compiler checks every call against the real prototype** (a declaration that
   lies about a type fails the C build). Types, constants (macros too) and structs (only the fields used, the
   header's definition kept) are declared the same way.
2. **The declaration is the contract, and calling a declared C function is safe**: the declaration says what C
   can't (`*` or `^`, nullable or not, view or owner), and the trust lies there, in one visible block, not at every
   call. (Rust makes every C call unsafe instead.)
3. **Strings across the boundary**: a literal goes to `*c_char` as it is; `from_c_string(p)` makes a `[*]u8` with
   `strlen` and is unsafe (nothing promises the zero); `to_c_string(s)` makes an `@c_char` copy with the zero, safe.
4. **`export fn` puts a function in a generated header** for C callers, with the types it uses (`Slice_u8`, error
   enums).
5. **Reading C headers automatically comes later**, as a tool (like Zig's `translate-c`); hand declarations first,
   since they also say what C doesn't.

### Modules and main (2026-12-23)

```
use lexer;                                    // lexer.cx, next to this file
use vm.heap;                                  // vm/heap.cx

pub fn parse(source: [*]u8) -> @Tree fails ParseError
{
    token := lexer.next(source);              // C: lexer_next(source)
    ...
}
fn skip_spaces(text: [*]u8) -> usize { ... } // C: static skip_spaces(...)

fn main(arguments: [*][*]u8) fails Error { ... }
```

1. **A file is a module**; folders only group files. Each `.cx` becomes one `.c` and one `.h`. Why: the unit C
   already has.
2. **`use name;` brings in every `pub` name of a module, always qualified: `lexer.next`.** No importing a subset.
   Why: names can't collide (adding a `pub` name never breaks another module), a use says where it comes from,
   and it reads as the C name with `.` for `_`. (An alias, `use p = compiler.parser;`, only if real code asks.)
3. **Names are private by default; `pub` makes them visible to other modules.** A private name is `static` in C.
   Why: C's default (everything visible to the whole program) is the wrong one. `export fn` is for C callers.
4. **In C, a `pub` name gets its module's path as a prefix** (`lexer_next`, `vm_heap_collect`); a private one keeps
   its bare name; an `export fn` keeps the name C asked for.
5. **Declaration order doesn't matter, and modules may import each other in a cycle**: the transpiler emits the
   prototypes and forward declarations C needs.
6. **The transpiler sees the whole program at once**: error numbers are assigned once for the program (by name),
   generated types and the runtime support (checks, `cx_allocate`, overflow fallbacks) go once into a shared
   `cx.h`, and generics will see every use. It only rewrites a `.c` whose content changed, so `make` still
   recompiles only what changed. Libraries are used as source (Go, Zig); binaries go through `export fn`.
7. **`main` has three forms**: `fn main()` (exits with 0), `fn main(arguments: [*][*]u8) -> u8` (the exit code), and
   `... fails Error` (an escaping error prints `error: <name>` to stderr and exits with 1). Arguments are optional.
   The generated C `main(argc, argv)` builds the slices, one allocation at startup.
8. **Globals are initialized only by constant expressions** (what C allows for statics): no initialization-order
   problems; what needs computing goes at the start of `main`.
9. **A failed check prints its message and calls `abort()`**: a core dump, and the debugger stops there.

### Expressions: precedence (2026-12-23)

1. **C's precedence, with two changes: `as` binds tighter than any binary operator** (`a + b as u64` is
   `a + (b as u64)`, as in Rust), **and mixing `&&` with `||` needs parentheses** (like bitwise operators with
   comparisons). Why: the same kind of bug hides in `a || b && c`.
2. **`!` is logical not, `~` bitwise not**, as in C (`~` is free again, owners being `@`).

### The first milestone (2026-12-23)

A small, real program in Cx (`wc` with a hash: reading stdin, counting lines, words and bytes, and printing them
with the input's FNV-1a hash) that transpiles to readable C, builds with `gcc -std=c11 -Wall -Werror`, and runs,
every check of what it covers in place.

| Area | In milestone 1 |
|---|---|
| Program | one file, no `use`; `fn main()` and `-> u8` |
| Types | integers, `bool`, `*T`/`^T`, `[*]T`/`[^]T`, `[N]T`, structs, `c_` types |
| Declarations | `let`/`var`/`:=`, inference, untyped literals that must fit, untyped constant `let`s |
| Functions | declarations and calls, `var` parameters |
| Statements | `if`/`else`, `while` with a step, `for` over ranges (`reversed`) and slices, `for ^item`, `loop`, labelled `break`/`continue`, `return`, assignment and compound assignment |
| Expressions | arithmetic and `+% -% *%`, comparisons, `&& \|\| !`, bitwise with the parentheses rule, checked `as`, `&x`, `*p`, `.` through pointers, checked indexing, slicing |
| Literals | numbers, characters, strings (`[*]u8`, `*c_char`), struct and array literals with `..` |
| Interop | `extern "header"` blocks: functions, opaque types, constants |
| Checks | overflow, division, shifts, bounds, `as`: `abort()` with the file and line |

1. **Then**: milestone 2, memory and failure (`?` pointers and narrowing, owners and linearity, `defer`/`errdefer`,
   errors); milestone 3, the rest (`enum` and `match`, `if`/`match` expressions, function types and lambdas,
   `-> never`, modules and `pub`, `unsafe`); milestone 4, porting fun-lang's lexer, the first real program.
2. **The transpiler, in C (the style in CLAUDE.md), has four stages**: lexer, parser, checker (types, mutability,
   literals that fit, views not escaping), emitter. Errors give file, line and column; the first one stops it, for
   now.
3. **Tests in `tests/`, named after what they cover**: `name.cx` with `name.out` (transpiled, built with `-Werror`,
   run, output compared); with `name.c` (the generated C compared exactly, where its shape is a promise: slices,
   loops, checks); with `name.error` (the expected error, for every rule the checker enforces). `test.sh` runs them.

### Lexical details, found writing the lexer (2026-12-23)

1. **Comments are `//` only**: no `/* */`, nested or not. Why: every line says on its own whether it's code or a
   comment (editors, `grep`, diffs); commenting out a block is an editor command; C's non-nesting `/* */` breaks on
   the first inner `*/`. (Zig's choice.)
2. **Number literals are decimal, `0x` and `0b`; no octal, and `012` is an error** (C reads it as octal: ten).
   No `_` separators, for now. Digits right after a number are an error (`5u8`: no suffixes).
3. **`\0` followed by a digit is an error**: C reads `"\012"` as a newline, and Cx would otherwise read it as a zero
   byte then `12`, silently something else.
4. **A source file is valid UTF-8, and only ASCII is allowed outside strings and comments** (so names are ASCII).
   Columns in messages count characters, not bytes.
5. **`error` isn't a keyword**: `catch error { log(error); }` uses it as a name; the parser reads `error { ... }` as
   an error set only where a type is expected.

### Details settled writing the checker (2026-12-23)

1. **No shadowing**: a name can't be declared where another of the same name is visible, a global included. (Zig.)
2. **`^T` and `*T` convert to `*void` on their own** (`^T` to `^void` too), at the outermost level only: C's `void*`
   parameters take Cx pointers; going back is unsafe.
3. **A bare number passed to C's `...` is an error**: give it its type (`5 as c_int`), since C can't tell. A float
   literal goes as `f64`, a string literal as `*c_char`; only numbers and pointers go through `...`.
4. **`let s := "text"` is an untyped constant**, like a number: it becomes `[*]u8` or `*c_char` where it's used.
5. **`as` from a float to an integer truncates toward zero**, its range checked.
6. **`-x` on an unsigned integer is an error.**
7. **`.` reaches through one pointer, not more; indexing goes through a pointer to an array.** Arrays' `.length` is a
   constant; slices have `.length` and `.items`.
8. **Only a call stands alone as a statement**, and its result may be dropped (`printf`).
9. **A `loop` with no `break` out of it counts as returning**: `fn f() -> i32 { loop { } }` is fine.

### Details settled writing the emitter (2026-12-23)

1. **Generated names**: `Slice_u8`, `SliceMut_u8`, `Array4096_u8`, `Fn_i32_to_bool`; helpers `Slice_u8_of`,
   `Slice_u8_at`, and conversions like `Slice_i32_from_SliceMut_i32`.
2. **`[N]T` is a struct holding the C array** (`buffer.items[i]`): arrays are values, assigned, passed and returned.
3. **Overflow checks use gcc/clang's `__builtin_*_overflow`** (in `cx.h`); other compilers have no fallback yet.
4. **Left to right**: an operand with a call in it goes into a temporary when a later operand has a call too
   (`f() + g()`, arguments, `a && f() + g()` keeping the short circuit). Known gaps: a plain read beside a call
   isn't held (`x + f()`, with `f` changing `x` through a pointer), and a failed check may stop the program
   before a call to its left has run.
5. **Untyped constants have no C declaration**: each use gets the value (a string constant, its literal).
6. **C keywords and the headers' macros get a trailing `_`** (`int_`, `errno_`); names starting with `cx_` are
   the generated ones, so a program's `cx_value` becomes `cx_value_`.
7. **Cx's `main` is C's `main`**, with `return 0` added to the form without a result.
8. **`pub` is like a private name for now** (`static`, bare), until there are modules.
9. **Loops evaluate a range's ends, or the slice, once**; an array is walked in place, not copied.
10. **No `#line` directives**: the C stays easy to read (debuggers show the C).

### The second milestone (2026-12-23)

`wordfreq`: the words of stdin counted in a binary tree owned all the way down (`left: ?@Node`), printed in
order, the tree freed; a word too long for the buffer is an error that reaches `main ... fails`. Transpiled to
readable C, built with `-Werror`, run, and shown to free everything.

| Area | In milestone 2 |
|---|---|
| `?` pointers | `?*T`, `?^T`, `?@T`, `?fn`, `null`; narrowing as decided (`!= null`, `== null` with an early exit, `&&`, the `else` side) |
| Owners | `@T`, `[@]T`; moves (assignment, arguments, `return`, struct literals); linear on every path; shells; owning fields |
| Built-ins | `new T {...}`, `new [n]T`, `free`, `resize`, `take`, `replace`, `copy` |
| Cleanup | `defer`, `errdefer` |
| Errors | `error { ... }` with `..`, `fails E`, `try`, `catch value`, `catch e { ... }`, `out_of_memory` with `try new`, `main ... fails` |
| Checks | a missing free, a use after a move, a double free and an ignored error are compile errors |

1. **An owner is lent where a view is expected**: `@T` to `*T` or `^T`, `[@]T` to `[*]T` or `[^]T`, `?@T` to
   `?*T`; it isn't moved and stays usable. A view from an owner can't leave the function (rule 10 of slices), and
   one kept in a local can't be used after its owner is used up.
2. **An owner writes like a `^`**: you own it, you change it. `let` or `var` only says whether the name can be
   bound to a new owner (after a move, or to fill a shell).
3. **Loops and linearity**: an owner from outside a loop can be used up inside only on a path that leaves the
   loop; at the end of the body and at each `continue`, every owner is as it was when the loop started.
4. **`catch e { ... }` leaves** (`return`, `break`, `continue`) until blocks can give a value (milestone 3); errors
   compare with `==` (`if e == too_long`).
5. **`copy(x)` takes a view or an owner** and gives a new owner of the same items (`copy(word)` keeps a word).
6. **Errors in C**: one `enum` for the program (`cx_error_too_long`, 0 for success); each error set a `typedef` of
   it (`static ReadError read_word(SliceMut_u8 const buffer, size_t* const cx_result)`); a function that fails and
   returns nothing returns only the error.
7. **`try` in C**: the call, then `if (error != 0) { defers; errdefers; return error; }`; inside an expression the
   call goes first into a temporary, keeping left to right.
8. **Narrowing and linearity are one pass of the checker that follows paths**, with a state per local: narrowed
   or not; an owner live, moved, a shell, or used up by a `defer`.
9. **The tests prove everything is freed**: built with `-DCX_COUNT_ALLOCATIONS`, `cx.h` counts live allocations
   and reports what's left at exit; normal builds don't pay for it.

### Checker details for the second milestone (2026-12-23)

Taken while writing the path-following pass, then agreed:

1. **`free(x)` of a struct with owning fields needs each of them known empty**: moved out, `null` in its literal
   (or left out after `..`), `take`n, set `= null`, or checked `== null`. Lending `x` as `^` forgets what was
   known. Freeing such a struct that isn't in a variable (`free(take(&n.next))`) is an error.
2. **No owning globals for now**: an owner lives in a function and is lent from there. (Replaced by milestone 8:
   a global may own, as a place.)
3. **A call that gives an owner can't be dropped as a statement**: it would be lost.
4. **`try f();` and `f() catch e { ... };` stand as statements.**
5. **A defer body**: no `return`, `break`, `continue`, `try` or nested defer; what's known about `?` places doesn't
   carry into it; it uses up whole variables, not fields.
6. **A function that can fail isn't a value yet** (that's `fails` in function types, milestone 3), and an error set
   is a type only after `fails` and for the name `catch` binds.
7. **An outer `?@` owner that a loop's body assigns or takes `&` of counts as owning from the loop's start.**
8. **A view of an owner is kept in a local only**: stored in a field or returned, it's an error.
9. **`take(&local)` leaves the local empty; `replace(&local, v)` leaves it owning `v`.**

Known gaps: an owner written into a field through a `^` view kept in a local, after the checker knew the field
empty; a view a call gives back (`fn first(n: *Node) -> *Node`) isn't tied to its owner.

### Emitter details for the second milestone (2026-12-23)

Taken while writing the emitter for errors, owners and defers, then agreed:

1. **One enum for every error**: `cx_success` is 0, then `cx_error_NAME` (`out_of_memory` first, as 1); each named
   set is a `typedef` of `cx_error`, and a set without a name is `cx_error`.
2. **`main ... fails` stays C's `main`**: an error out of it is `return cx_report(e);`, a generated function that
   prints `error: <name>` and returns 1.
3. **A failing call writes into a temporary**: `R cx_value_N = 0;`, then `E const cx_error_M = f(..., &cx_value_N);`.
4. **`new` allocates first, then works out its value**: a field's `try` that fails frees the allocation.
5. **In C an `@T` is a `T*`, and a `[@]T` is a `[^]T`'s struct.**
6. **`cx.h` allocates**: `cx_allocate`, `cx_try_allocate` (`NULL` when out of memory), their `_items`, `resize` and
   `duplicate` forms, and `cx_free`. A `try resize` that fails leaves the old items in their place (revised with `resize(&place, n)`); a request
   for 0 bytes asks for 1. With `-DCX_COUNT_ALLOCATIONS` a program that ends with live allocations says how many
   and exits with 1; every program test is built so.
7. **A `return` with defers to run computes its value into a temporary first.**
8. **A defer's block is copied without its braces**, unless it declares a variable.
9. **A program test has one input**: a failing run of the same program is a copy of it (`fail-wordfreq-long.cx`).

And three checker rules the emitter showed were missing:

10. **An owner an errdefer covers still owns at every error exit**: used up already, the errdefer would free it twice.
11. **No `try` (or `catch` block that leaves) after an owner made earlier in the same statement** and not yet in a
    variable: it would be lost. (`new`'s own allocation is freed by the emitted C.)
12. **What's reached through a `*` is read only**: an owner there is seen as a `*` view (`@T` as `*T`, `[@]T` as
    `[*]T`, `?@T` as `?*T`).

### The third milestone (2026-12-23)

A calculator, `calc`: each line of stdin is an arithmetic expression (`1 + 2 * (3 - -4)`), printed with its value
or its error's name. It changes the plan of the first milestone: **modules become milestone 4** (several files,
a `.c` and a `.h` each, their own tests), and **porting fun-lang's lexer becomes milestone 5**, so it can be more
than one file, as it is in fun-lang.

| Area | In milestone 3 |
|---|---|
| Sum types | `enum` plain and with data, owners in cases; `match` (statement and expression), `is`, narrowing the name |
| Expressions | `if` and `match` as expressions, blocks that give a value |
| Errors | `match` on errors, `catch e { ... }` giving a value, `fails` in function and closure types |
| Functions | lambdas and `closure(...) -> T`, `-> never` |
| Unsafe | `unsafe { }` and `unsafe fn`, the closed list (`from_c_string` for `fgets`'s buffer) |

1. **A block gives a value with its last expression, written without `;`**: `if c { a } else { b }`. A block can
   leave instead (`return`, `break`, `continue`, a call that returns `never`). So a `catch e { ... }` block may
   give a value now. (Rust.)
2. **`match` works on errors**: the cases are the set's names, every one handled or an `else`.
3. **`fails` is part of function and closure types**: `fn(i32) -> i32 fails E`, `closure([*]u8) fails E`.
4. **An arm that never ends** (it leaves, or calls a `-> never` function) **has the type `never`**, which fits any type
   expected.
5. **Later**: nested patterns, errors with data, C `union`s; the two known gaps of the second milestone.

### Parser details for the third milestone (2026-12-23)

1. **`unsafe { ... }` is also an expression**, giving its block's value: `text := unsafe { from_c_string(p) };`.
2. **A bare `{ ... }` isn't an expression**: only the blocks of `if`, `match`, `catch` and `unsafe` give values.
3. **`is` binds like `==`**, with a case's name on the right.
4. **`fails` after a function type that is a result binds to that type**: in `fn f() -> fn(i32) -> i32 fails E` the
   returned type fails; to make the outer function fail, name the inner type with `type`.
5. **A block's last expression without `;` is its value**, also where no value is wanted: there only a call that
   gives nothing is accepted (`if c { g() }`).
6. **A function's body needs `return`**: its last expression isn't returned implicitly.
7. **A range in a match pattern includes its end** (`'0'..'9'` takes `'9'`), while a `for` range stops before it.
   Why: a pattern names the values it takes, a loop counts up to a length.

### Checker details for the third milestone (2026-12-23)

1. **A case's value:** `Color.red` (plain), `Value.number(3.5)` (one value of data), and for data with fields a struct
   literal, `Expr.binary { operation = '+', left = a, right = b }` (the struct is `Expr.binary`, `Expr_binary` in C).
2. **A case's data is read only where the value is known to be that case:** an arm for that one case, or after
   `value is case` (also through `&&`). An arm for several cases reads no data.
3. **An `if` or `match` value with nothing to go by takes the literal defaults** (`isize`, `f64`, `[*]u8`), like `x := 1`.
4. **Owners in cases:** in a match over an owner, an arm whose cases own nothing holds nothing to free; an arm whose
   case owns uses its data up (moving `tree.node` out uses up the whole value). An owning value that isn't a variable
   is matched with a name (`match t := make() { ... }`). Freeing an `@` of such an enum waits for milestone 4.
5. **Plain enums compare with `==` and convert to integers with `as`;** enums with data have no `==` (`is`, `match`).
   Case numbers fit a C `int` and differ.
6. **An integer match needs `else` unless its ranges cover the type;** an `else` after every case is matched is an error.
7. **A match gets an error from `catch e`:** error sets aren't value types yet.
8. **A catch block gives the value in place of the failed one, or leaves;** after a call that gives nothing it may end.
9. **An `if` with `else`, a `match` or an `unsafe` block written last in a block that gives a value is that value**, so
   nested matches need no parentheses.
10. **Closures:** a closure type only goes on a parameter (no variables, fields, results or pointers); a lambda that
    captures goes straight to a closure parameter; one that captures nothing is a plain `fn` (it can go in a `let`);
    a named function doesn't convert to a closure, for now.
11. **A lambda's captures:** it can't move, free or reassign a captured owner; captured locals count as exposed (any
    call may change them); what's known of them outside doesn't hold inside; `break` and `continue` don't leave it.
12. **Unsafe:** an `unsafe fn` is only called, inside `unsafe` (a lambda written inside `unsafe` is unsafe too).
    `slice(p, n)` keeps `p`'s mark; `from_c_string` takes `*c_char` or `*u8` and gives `[*]u8`; `unchecked(s[i])` takes an
    index; `adopt` makes a view an owner; pointer casts (to pointers and integers, and back) never apply to owners.
    `leak(owner)` is safe and gives a `^` view. `to_c_string` is left out for now.
13. **`never` is a built-in type name**, only a function's result; a call to a `-> never` function ends the path.

### Emitter details for the third milestone (2026-12-23)

1. **Enums:** a plain one is a C enum of `Color_red` constants (`= n` only where the Cx has one); one with data is a
   kind enum (`TokenKind`: `Token_number`, ...) and `struct Token { TokenKind kind; union { ... }; }`, a case without
   data having no member. Enums come first in the C, which can't declare them ahead.
2. **A case's data with fields is the struct `Token_pair_data`** (not `Token_pair`, the kind's constant): this replaces
   the C name in the checker's first decision.
3. **Case values:** `(Token){.kind = Token_number, .number = 5}`, `{.kind = Token_pair, .pair = {...}}`; `x is pair` is
   `x.kind == Token_pair`.
4. **`match` is an `if`/`else if` chain, not a `switch`** (a `break` in a switch would leave it, not the loop; ranges
   are conditions). An exhaustive match ends in `else // Token_word, Token_end`, so gcc sees every path; a range leaves
   out a bound its type has anyway; `match name := value` is a C block with a `const`.
5. **An `if` value is `c ? a : b` when both arms are plain values without calls;** otherwise, and for `match` and `unsafe`
   values with statements, a zeroed temporary that the arms assign.
6. **A catch block that gives a value assigns it;** a caught error no one reads isn't declared.
7. **Lambdas** are static functions `<function>_lambda_<n>` (`main_lambda_<n>`), written before the program's functions.
   A closure's context is a struct of pointers to its captures (`T*` for a `var`, `T const*` for the rest), passed as
   `&(context){.sum = &sum}`, alive for the call; inside, a capture is `*cx_captured->sum`, and a nested lambda passes
   on the pointer it has.
8. **A closure type is `struct Closure_... { R (*run)(void const*, ...); void const* context; }`**, called as
   `visit.run(visit.context, ...)`; a lambda that captures nothing, given to a closure, has `.context = NULL`.
9. **A failing function type returns its error and gives its result through a pointer**, like a failing function;
   `-> never` is `_Noreturn`.
10. **The unsafe list:** `slice` is a compound literal, `from_c_string` takes its length with `strlen`, `unchecked` indexes
    without the check, pointer casts are C casts, and `adopt` and `leak` call `cx_adopt` and `cx_leak` in `cx.h`, which
    keep the count of allocations right.
11. **A block's last call without `;` in a statement is emitted as a statement**, before the block's defers.

### The fourth milestone (2026-12-23)

Modules: `calc` split into files, with the same input and output, so only the split is new.

```
tests/programs/calc/main.cx             // reads lines, prints values or errors' names; use parser;
tests/programs/calc/lexer.cx            // pub type Token, Lexer, fn next; pub type LexError = error { syntax, overflow }
tests/programs/calc/numbers/checked.cx  // pub fn add, subtract, multiply, divide; pub type ArithmeticError
tests/programs/calc/parser.cx           // pub fn calculate; pub type Problem = error { ..lexer.LexError, ..checked.ArithmeticError }
```

| Area | In milestone 4 |
|---|---|
| Parser | qualified names in types and literals: `lexer.Token`, `lexer.Token.number(5)`, `lexer.Lexer { ... }` |
| Checker | a global scope per module; `use` declares the module's name; only `pub` names through it; cycles; `main` only in the root |
| Emitter | a `.c` and a `.h` per module; `pub` names with their module's prefix; one shared header for the program's types |
| Driver | `cx main.cx [-o DIR]` follows the uses, writes every module, rewrites only what changed |
| Tests | folder programs in `tests/programs/NAME/`; checker tests of several files in `tests/modules/NAME/` |

1. **Paths start at the root's folder** (the file given to `cx`): `use numbers.checked;` is `numbers/checked.cx` there,
   whoever writes it. Why: a module has one name in the whole program (`numbers_checked` in C).
2. **A module is reached by its last name, or by its full path**: after `use numbers.checked;`, both `checked.add(...)`
   and `numbers.checked.add(...)`; the C name keeps the full path (`numbers_checked_add`). Two uses with the same last
   name are an error (aliases later). Why: the short form for every day, the long one where it reads better.
3. **One shared header, `cx.h`, has every type of the program**: the runtime, the error enum, every module's structs and
   enums, and the generated slices, arrays, closures and function types. A module's `.h` has its `pub` functions'
   prototypes and `pub` globals (`extern`). Why: generated types are shared between modules and need the structs
   first, and cycles cost nothing. The cost: changing a type recompiles everything (decision 6 of the modules).
4. **Every type outside the root module has its module's prefix in C, `pub` or not** (`lexer_Token`), so two modules
   can each have a private `State`; functions are as decided (a private one `static` with its bare name). The root
   module's names stay bare.
5. **No field privacy yet**: a `pub` struct shows all its fields.
6. **Output**: `cx main.cx -o DIR` writes `DIR/main.c`, `DIR/lexer.c`, `DIR/lexer.h`, `DIR/numbers/checked.c`, ... and
   `cx.h`, keeping the source's folders; without `-o`, next to each source. A file whose content is the same isn't
   written again, so `make` recompiles only what changed.
7. **`--tree`, `--check` and `--c` print every module**, each after a `// module lexer` line. A single file is a
   program of one module: every test so far stays as it is.
8. **Later**: aliases (`use p = compiler.parser;`), libraries outside the root's folder, field privacy, and the port of
   fun-lang's lexer (milestone 5).

### Parser details for the fourth milestone (2026-12-23)

1. **A struct literal keeps its whole path of names, and the checker reads it**: the parser can't tell `lexer.Lexer { }`
   (module and type) from `Expr.binary { }` (type and case).
2. **Qualified values need no syntax of their own**: `lexer.next(x)`, `numbers.checked.largest` and `lexer.Token.end` are
   field accesses, and the checker tells a module from a value.
3. **In a type, every name before the last is a module's**: `a.b.T` is the type `T` of the module `a.b`.

### Checker details for the fourth milestone (2026-12-23)

1. **`--tree` parses the file it's given alone**: a parser test doesn't need its modules there. `--check` and `--c` take
   every module.
2. **A use's path reserves its first name too** (`numbers` for `use numbers.checked;`): with no shadowing, a local
   `numbers` is an error, so `numbers.checked.add` can't mean two things.
3. **Messages name another module's types with their module** (`lexer.Token`, `tree.State`), in that module too.
4. **A `pub` function may have a private type in its signature, for now**: it compiles (every type is in the shared
   `cx.h`); a rule waits until it matters.

### Emitter details for the fourth milestone (2026-12-23)

1. **The root module has no `.h`**: nothing uses it, so its `pub` names stay `static`, as in a single file.
2. **One count of allocations for the program**: the root's `.c` defines it; every other module puts
   `#define CX_MODULE` before `cx.h`, which then declares it `extern`. Otherwise memory made in one module and freed in
   another would look leaked.
3. **Only the root's `.c` has the errors' names** that a failing `main` prints.
4. **`cx.h` includes every module's extern headers** (types may hold C's, like `FILE`); each `.c` also includes its
   own, so it shows where `printf` comes from.
5. **`--c` on a program of several files prints every `.h` and `.c`**, each after a `// file lexer.c` line, without
   `cx.h` (as for a single file).
6. **Programs of several files are tested in `tests/programs/NAME/`** (`main.cx`, `main.in`, `main.out`), built into
   `build/programs/NAME/`.

### A fn where a closure is expected (2026-12-23)

**A `fn` fits where a `closure` of the same parameters, result and `fails` is expected**, without a cast:
`each_line(show)` for a named `fn show(text: [*]u8)`, and a `fn` value (a parameter, a variable) too. Why: a closure
parameter is the more general one, and a function outlives any call. Not the other way: a closure may hold
captures, which a function pointer can't carry. In C, a named function gets an adapter that takes the context
(and ignores it), `show_as_closure`; a `fn` value, one adapter per `fn` type, whose context points to the variable
holding the pointer (C doesn't turn function pointers into `void*`).

1. **Adapters are named `<function>_as_closure` and `<FnType>_as_closure`** (`positive_as_closure`, `Fn_i32_as_closure`),
   each after a comment line; `static`, written in each module that needs one, and `_2` when the name is taken.
2. **A fn value's context is its variable's address**, or a temporary's for any other value (`each(pick(true))`),
   which lasts as long as the call.

### The fifth milestone (2026-12-23)

A port of fun-lang's lexer (`c/lexer.c`, `lexer.h`), the first real program: `tests/programs/funlex/`, with
`lexer.cx` (`pub type TokenKind`, `Token`, `Lexer`; `pub fn start`, `next`, `restart`, `kind_name`) and `main.cx`
(a fun source on stdin, one token a line: `line:column kind text`, and an error's message). It must print what
fun-lang's C lexer prints: a small C driver of the original, run once, gives the expected output, so the Cx
repository doesn't depend on fun-lang. The inputs: fun-lang's `prelude.fun` as it is, and `edges.fun` for every
corner (`-1` and `- 1`, `3.5` and `3.`, `.x` `.` `...`, quoted names, tags, nested comments, every error).

1. **A faithful port**: the same tokens, order of tests, messages and laziness (a copyable `Lexer` is a bookmark), so
   the outputs compare; it shows how hand-written C reads in Cx, and what Cx lacks.
2. **Positions are indices**: `at: usize` into a `[*]u8` source; a token's text is a `[*]u8` of it; line and column
   are `i32`; `restart` takes an index.
3. **C's `position[1]` is `peek(lexer, 1)`**: 0 past the end, as C's terminating zero, with every read checked.
4. **`<ctype.h>` and `strchr` become `match` on `u8`** (`'a'..'z', 'A'..'Z'`): the same for ASCII, which fun's sources are.
5. **An error stays a token** (`TokenKind.error`, with a `message: [*]u8`), not a Cx error: fun's parser reports it with
   its position, and decides when to stop.
6. **`main` reads stdin whole into an owned buffer** that grows with `resize`, freed at the end (counted, as every
   program test).
7. **What Cx lacks for the port is proposed then, one point at a time**: a fix in the transpiler (with its tests) or a
   way around it in the port, as agreed.
8. **Later**: more of fun-lang's C (its parser, its VM).

### Found porting the lexer (2026-12-23)

1. **`buffer = resize(buffer, buffer.length * 2)` stays an error**: arguments go left to right, so `buffer` is moved
   before `buffer.length` is read. One more line (`let size = buffer.length * 2;`) says it.
2. **No shadowing covers a module's functions too**: a parameter can't be `start` beside `pub fn start` (renamed
   `begin`). That's what the rule is for.
3. **A `match` value with one arm and `else`, both plain values, is `condition ? a : b`** in C, as an `if` value is;
   and `? true : false` is the condition alone. So a character's class (`match c { 'a'..'z' { true } else { false } }`)
   reads as C's `c >= 'a' && c <= 'z'`.
4. **Later**: leaving out a check the code has made already (`at < length` before `source[at]`), which needs facts about
   indices in the checker.

### The sixth milestone (2026-12-28)

A port of fun-lang's parser (`c/parser.c`, `ast.c`, `ast.h`, and `main.c` as fun-parse): `tests/programs/funparse/`
with `lexer.cx`, `ast.cx`, `parser.cx` and `main.cx`, as fun-lang splits it. It must print what fun-parse prints: on
fun-lang's 23 parser tests (`tests/*.fun` and their `.out`, the `error-` ones too) and on every design sketch
(`design/*.fun`, the expected output made once by fun-parse).

1. **The tree is never freed, as in fun's C, and Cx says so**: `node_new` is `leak(new Node { ... })` (a `^Node`; `leak`
   is safe), and `node_add` grows the children by adopting, resizing and leaking them again: `adopt` in one `unsafe`,
   the port's only one (the count of allocations still meets, as `leak` takes them off it). Why: a faithful port; a
   pool with indices would change the code's shape. It's the evidence for a generic list and owners in collections.
2. **`longjmp` becomes `fails SyntaxError`**, with `try` on every parse call; the message is printed where the error is
   found, as in the C.
3. **`error_at(parser, token, expected)` takes the message without its `found '...'` part**, which callers build from
   pieces (`expect_char` passes its character as a one-byte slice): no variadic Cx functions, no formatting.
4. **The ported `Token` has the index it starts at, `at: usize`**: what C's pointer arithmetic becomes.
5. **A node's text is a view of the source**, which lives as long as the tree; an empty one is C's NULL.
6. **`main` reads stdin**, as funlex does, and prints the tree, or the syntax error and exits with 1 (`-> u8`). A folder
   program's `error-*.in` must exit with 1.
7. **`lexer.cx` is copied into `funparse/` for now**: the first need for libraries outside the root's folder.
8. **Later**: generics (a list that grows), owners in collections, formatting; the port shows what their lack costs.

### Found porting the parser (2026-12-28)

1. **An opaque type C declares is the same type in every module that declares it**, by its C name: `main`'s
   `type FILE;` and `ast`'s are one type, so `ast.print(out, node)` takes its stream as fun's C does
   (`tests/modules/extern-types`). An extern `struct` or `enum` in two modules would need their fields compared:
   later, when it's needed.
2. **`equal(a, b)`, decided with slices, is written**: slices of integers, bools, pointers or plain enums, compared with
   `memcmp` (`cx_equal` in `cx.h`); not floats, which `memcmp` gets wrong (`-0.0`, NaN). A string literal works on
   either side; each slice is used once, by its name or a temporary's.
3. **A `try` whose value isn't used is only its call and its check**: the emitter wrote the temporary as a statement
   with no effect, which gcc refuses.
4. **As decided, and fine in real code**: a `[2]Token` can't be zeros (its `kind` is an enum, and no enum is zero-valid: first written here as "a token holds
   views", which was wrong, see `REVIEW-memory.md`), so its tokens are given; a
   null check through a pointer is lost across a call, so the field goes in a local first; `type` is a keyword, so
   C's parameter `type` is `written`.
5. **Later**: an error site takes two lines (`report(...); return syntax;`), as an error set isn't a value's type yet;
   and the lexer is still a copy of funlex's, until libraries outside the root's folder.

### The seventh milestone (2026-12-28)

Generics, so a vector that grows is code a programmer writes once: `funparse` gets its own `vector.cx` (`Vector<T>`,
`make`, `push`, `pop`, `last`, `items`, `free`, in plain Cx), and `ast.add` becomes `vector.push(&parent.children, child)`:
the port's one `unsafe` goes. With generic tests in the parser, checker and emitter.

1. **Generics by copying**: `type Vector<T> = struct { ... }`, `fn push<T>(list: ^Vector<T>, item: T)`, used as `Vector<i32>`;
   each set of type arguments is a copy in C (as C++'s templates, Zig). Why: plain, readable C; no `void*`, no macros.
2. **Type arguments are written wherever a type is named, and only calls infer them**: in types, struct literals
   (`Vector<i32> { ... }`), `new Vector<i32> { ... }` and case values (`Option<i32>.some(5)`, `Expr<T>.binary { ... }`), a
   generic type is written whole; a call to a generic function infers them from its arguments and the type expected
   (`let names: Vector<Token> = vector.make();`). Why: what's written there is the type; after a `>`, `{` and `.` can't
   continue a comparison, but `f<i32>(x)` would read as one. (First decided as types only; revised the same day.)
   When nothing tells `T`, the call is an error that says to give a type (a typed `let`, `as` on an argument, or a
   `fn` type for a generic function as a value). An explicit form (`make::<i32>()`: Cx has no `::`) only if real
   code needs it.
3. **Each copy is checked with its types; no constraints for now**: an error says where the copy is used ("in
   push<f64>, used at main.cx:3:5: ..."). Why: the least design that works; constraints when real code shows which.
4. **C names**: a copy is named with its arguments (`Vector_i32`, `vector_push_lexer_Token`); generic types are in `cx.h`;
   a generic function's copies are written in the module that declares it (the whole program says which), with
   prototypes in its header for the other modules.
5. **A vector's spare room is zeros, as `resize` gives**: its items are a type zeros are a value of (a vector of nodes holds
   `?^Node`, as the port's children do).
6. **Later**: a standard library (`Vector<T>` among others), constraints, `x.f()` as `f(x)`, owners as a vector's items,
   maps; fun-lang's VM as milestone 8.

### Parser details for the seventh milestone (2026-12-28)

1. **A `>>` that closes type arguments closes two** (as C++11 splits it): the parser keeps its second `>` as the next
   token. `>=` and `>>=` aren't split: `Vector<i32>= x` needs a space.
2. **Type parameters are names, with commas, one at least; an extern declaration has none** (C has no generics).
3. **In an expression, a name with `<` is a type only when its `>` is followed by `{` (a literal) or `.name` (a
   case)**, and what's between could be type arguments; otherwise it's a comparison (`a < b && b > a`).
4. **Until the checker is written, generics are "not yet (milestone 7)"**: refused, not misread.

### Checker details for the seventh milestone (2026-12-28)

1. **A copy is its generic declaration parsed again** (from its first token), its type parameters bound to the
   arguments; one copy for each set of arguments. A generic that's never used isn't checked (decision 3).
2. **Inference**: the arguments must agree on each type parameter (two types are an error); the type expected only
   fills in what they leave; an untyped literal's default only when nothing else tells. An argument whose parameter
   type has no type parameter is checked as in any call (literals and lambdas keep their expected type).
3. **Copies without end stop at 32 levels of nesting** (copies, pointers, slices), with one message.
4. **Copies are named `push<i32>` in messages and trees** (`vector.make<i32>` from another module); an error inside one
   says which and where it's used; `--check` prints each module's copies after it, each after `// copy ...`.
5. **A generic `fn` as a value needs the `fn` type expected**; `main` and `export fn` aren't generic; an error set has no
   type parameters.
6. **`resize(&place, n)`: an owner's buffer changes where it is** (allocation decision 7, revised). Why: a vector held
   behind a pointer (`^Vector<T>`, a node's children) must grow, and moving an owner out through a view is refused;
   the place is never left empty, so it works through a view, as `take` and `replace` do. Under `try`, a failure leaves
   the old buffer in its place, still owned (`cx_try_resize` no longer frees it); views of a local owner's old buffer
   are dead after it ("which was resized"). `x = resize(x, n)` is gone (`tests/programs/resize.cx`).
7. **The growable vector is `Vector<T>`** (it was called a list in the plan).

### Deep free, owners as items, moves that empty a place (2026-12-28)

From the review of pointers, views and owners (`REVIEW-memory.md`) and its proposal (`PROPOSAL-deep-free.md`):
most memory rules came from owners stored inside other values, which linearity can't follow by name. C++ needs
none of them (deep destructors, moves that leave an empty object); Cx takes both ideas without hidden calls.

1. **`free(x)` is deep**: it frees what `x` owns (owning fields, a case's owned data, a slice's owning items),
   recursively, then `x`. The C is generated, one function per type that owns (`cx_free_Node`); a field of the
   type's own type (the last one: a list's `next`, a tree's `right`) is a loop, so a long list doesn't recurse. Ownership can't form cycles, so it ends. **`leak(x)` is deep too.**
2. **Owners can be items of slices when their type has an empty value**: `[@]?@T` (and `[@][@]T`); not `@T` items,
   and not an array's items for now (`[N]?@T`: its free isn't written yet).
   A vector's spare room is zeros, `null`, so `Vector<?@Node>` frees its nodes when it's freed.
3. **Moving an owner out of a field or an item leaves its empty value** (`null`, `[]`), through a view too: C++'s move,
   written as an assignment. **`take` is gone** (an assignment does it); `replace(&place, value)` stays.
4. **An owner stored in a field or an item is `?@T` or `[@]T`, never `@T`**: every place an owner is kept can be
   emptied. `@T`, never null, is for locals, parameters and results, where linearity follows it by name. (A case's
   data may still be `@T`: the enum's other cases are its "nothing".)
5. **Removed**: "free needs a struct's owning fields known empty", the question of leaking a struct that owns,
   "owners can't be items" for `?@T`, shells, `take`, and "no move out through a view". **Kept**: linearity for
   locals; lending; views of locals not escaping; `replace`; `resize(&place, n)`; and an owner place must be known
   empty before it's assigned a new owner (no hidden free), as before.

6. **An owner written into a place not known empty is checked when the program runs**: a field through a view,
   an item (`vector.items[i] = item`), `*p`. If the place still owns, the program stops ("this place still owns
   memory"), as a failed bounds check does: nothing is freed for you, nothing leaks. Known empty: no check; a local
   owner known to own: a compile error, as before. Why: the checker can't know an item's emptiness (it depends on
   the index), and a hidden free is what Cx avoids.
7. **`cx --assign-frees` chooses C++'s behavior instead**: the old value is freed (deeply) before the new one goes in,
   where the default would check. For code that wants it; the default stays the check.
Settled while writing it:

8. **`free` also takes a value that owns** (a struct or an enum): it frees what the value owns. A struct value whose
   owning fields are all known empty owns nothing, and needs no free.
9. **`free(place)` of a field empties it first**, as any move out does, so a deep free of the whole after it can't
   free it twice.
10. **A deep leak writes nothing** into what it gives up (the program still reads it): its walk only counts.
11. **Inference takes the wider type**: an `@Box` argument where `T` is `?@Box` (`push(&boxes, boxed(1))`) fits.
12. **`funparse` keeps its leaked tree until generics are emitted**; then its children become a `Vector<?@Node>`
    and `main` frees the tree once (milestone 7).

This answers the review's 2.1, 2.2 and 2.6; its other points are still open.

### Emitter details for the seventh milestone (2026-12-28)

1. **A module's C is its declarations without the generic ones, and with the copies the checker made**; an alias's
   copy is only the type it names, so it writes nothing.
2. **A copy's C name is the generic's, then its arguments mangled**: `make_i32`, `vector_push_Opt_Own_ast_Node`,
   `Vector_i32`, `Option_Slice_u8`; static unless pub outside the root (then in its module's header), as any function.
3. **`funparse` owns its tree**: `vector.cx` (`Vector<T>`: `make`, `push`, `items`) is the children of a `Node`
   (`Vector<?@Node>`), `ast.add` is `vector.push`, and `main` frees the tree once (`defer free(program)`). No `unsafe`,
   no `leak`, no `adopt` is left; its output is still fun-parse's, on all 103 `.fun` files of fun-lang. Freeing on
   errors took 23 `errdefer`s, and three places that filled a node after moving it into its parent now fill it first.
4. **Found on the way**: a `cx_resize` from no buffer (`[]`) is a new allocation, and is counted now; an `if` or
   `match` value counts the owners made by each arm from where it starts (only one arm runs), so `try` in both arms
   is no longer refused.

### The eighth milestone (2026-12-28)

A port of fun-lang's VM (`c/vm.c`, the prelude and `c/fun.c`): `tests/programs/funvm/`, with funparse's lexer, tree and
parser, and the VM in modules (values and the heap, names, compiling, matching and types, natives, running). It
must print what fun's VM prints on fun-lang's 23 VM tests (`c/tests/vm/*.fun` and their `.out`, the `error-` ones
exiting with 1) and on the tic-tac-toe sketch with its input.

1. **A global may own, as a place**: `?@T` or `[@]T`, as a field; moving out of it empties it, writing into it is
   checked as any place, and `main` frees it or it lives until the program ends. Why: it follows from places (deep
   free), and the port keeps fun's globals; a `Vm` passed everywhere would bend the port. (Milestone 2's "no owning
   globals" was "for now".)
2. **A heap object is one `Cell`**: the header's fields and a sum type for what it is (string, list, object, function,
   environment); `match` instead of casts. A string's characters are a `[@]u8` (two allocations where C has one).
3. **The heap owns every cell** (a list of owners); values hold views (`^Cell`), unchecked for dangling, as decided for
   shared shapes. The sweep unlinks a dead cell and frees it, deeply; permanent cells are leaked.
4. **The free lists hold owners** (`?@Cell`); a reused cell is filled again.
5. **Messages are built from pieces** by a small text module; the error functions take the finished message. No
   variadic Cx functions yet.
6. **Natives are typed**: `fn(arguments: [*]Value, out: ^Value, key: ?*Name) -> NativeResult`; the eight from macros
   are written out.
7. **`qsort` becomes a generic `sort<T>` in Cx**: keys are interned and unique, so the order is the same.
8. **`test.sh` gives a folder program `X.fun` as its argument when there is one**, and `X.in` as stdin.
9. **Staged, with the comparison at the end** (the VM runs only whole); what Cx lacks is proposed as it's found.
10. **Later**: variadic functions and formatting, a standard library, fun-lang's newer VM features.

Settled in its first stage (values, names, the heap, printing):

11. **Each kind of heap object is a struct of its own, with a `Header`** (revising point 2): `String`, `List`, `Object`,
    `Function`, `Environment`; the heap keeps a list of owners for each kind, and a value points to a typed one
    (`string: ^String`), so `value.string.length` reads as C's. The collector walks mixed objects through a small
    `Reference` enum. Why: one `Cell` sum type would need a `match` at every access.
12. **A buffer's spare room isn't a value until it's written, for now**: `new [n]T` and `resize` give zeros whatever
    `T` is (a `*Name` there is null, an enum has no zero), and reading it is a bug, unchecked, like uninitialized
    memory in C. Enforcing "zeros are a value of `T`" would put null checks on memory never read.
13. **Found, and kept as decided**: built-in names (`slice`) can't name a module's functions (`heap.sublist`); no
    shadowing between a module's functions and parameters (three renames); a typed `let` isn't a constant (globals
    start from untyped ones); after writing an item, reading it back takes a null check ending in `abort()`.
14. **Fixed in the transpiler**: an alias of a `fn` type crashed the emitter; `x[..]` of an owner field read through a
    `*` view had the owner's C type.
15. **A struct that owns can be an item, when everything it owns can be emptied**: its owning fields are `?@T`,
    `[@]T` or such structs, all the way down (not an enum that owns). A slice's spare room is then empty structs; moving
    an item out leaves an empty one (zeros); writing one into a place not known empty checks each owning field is
    empty when the program runs (or frees them, with `--assign-frees`); freeing the slice frees each item's fields
    (`cx_drop_`). Why: the VM's compiled code is vectors of structs that own vectors (`Vector<Clause>`,
    `Vector<Pattern>`); boxing each item would cost a null check at every use, and leaking the code would lose the
    count of allocations (some of it grows while running). Extends "owners as items" of deep free. A struct value that
    owns isn't `const` in C, `let` or `var` (moving a field out writes it): an owner writes like a `^`, as decided
    with owners (`tests/programs/struct-items.cx`).

### Found finishing the VM's port (2026-12-28)

1. **fun's VM runs in Cx**: `tests/programs/funvm/` (about 4,700 lines in 13 modules, against 3,443 of C) prints what
   fun's VM prints on its 23 tests (13 programs, 9 errors with exit code 1, tic-tac-toe with its input), each run
   with allocations counted and freeing everything. Compiled code is owned (vectors of clauses and patterns) and freed
   at the end; a frame owns its Environment until a closure captures it, then the heap does and the frame keeps a
   view; the trees and the source are kept until the end. Seven `unsafe`, each a buffer for C or a pointer hashed.
2. **A parameter the body never reads is `(void)name;` in C**: `-Werror` asks it; in Cx it's fine (a native's
   signature is its `fn` type's).
3. **Fixed in the transpiler**: `for` and indexing over a `[*]` slice of owners give views; an alias of an enum or a
   struct isn't emitted as its declaration; a `fn` where a `?fn` is expected is the same pointer (no adapter); names
   from `extern` blocks stay as C has them (`EOF`).
4. **Later, a checker imprecision**: a struct whose owning fields are all empty, lent as `^` inside a loop, is seen
   owning on the next pass (the loop's rule); lending as `^` should only count as a new value where the callee could
   write one. The port keeps its chosen match in a global (checked when it runs) meanwhile.

### Views reached through pointers stay C's pointers (2026-12-30)

The review of pointers, views and owners left open (its 2.3 and 2.7) whether to check views taken through a pointer,
given back by a call, or kept in a struct. A proposal (`PROPOSAL-view-origins.md`, after Blood's views without
lifetimes) inferred each view's origins and a summary of every function; it's declined.

1. **A view reached through a pointer, given back by a call, or stored in a struct or in heap memory is C's pointer**:
   unchecked for dangling, and said so. Cx checks what's cheap and local: views of local owners, which die when the
   owner is freed, moved, resized or refilled. Why: in the ports (about 7,000 lines) views pointed into heap memory
   that one owner of the whole holds, or into a source that lives to the end; the bug origins would catch (a view used
   after a call that resizes) didn't come up once, and is local when it does. Origins would cost a pass over the whole
   program and errors far from their cause, for little, which isn't Cx's spirit.
2. **Arenas or generation handles, if ever, are library code**, not rules of the language.

This answers the review's 2.3 and 2.7; 2.4, 2.5 and 2.8 are still open.

### Version 0.0.1 (2026-12-30)

**What's above is Cx 0.0.1**, tagged `v0.0.1`: the whole language as eight milestones and three ports of fun-lang's C
built it (the lexer, the parser, the VM), with the page and the tour. **0.0.2 starts from the beginning**: each
mechanism and its syntax revisited in a logical order, to polish and prune, asking of each whether another choice
would be simpler to implement, or friendlier and more enjoyable to use. The ports and the tests keep it honest: every
change keeps them passing, or changes them on purpose.

## 0.0.2: revisiting the language

### Lexical (2026-12-30)

1. **`type`, `closure`, `reversed` and `export` are contextual**, as `error` is: a keyword only where it starts a
   declaration (`type`), where a type is expected (`closure(`), after a `for`'s range (`reversed`), before `fn`
   (`export`); a name anywhere else (`node.type`, `let type = ...`). Why: `type` is one of C's most common names (the
   parser port renamed it `written`), and the VM renamed `closure`. 31 keywords are left.
2. **Built-in names are reserved only for functions**: a local, a parameter, a field or a type can be `copy`, `slice`,
   `equal`...; a function can't take a built-in's name (an unqualified call would be ambiguous). A call to a name that's
   a local or a parameter is a call to it, not to the built-in.
3. **`_` separates digits in numbers**: `9_223_372_036_854_775_807`, `0xFFFF_FFFF`, `0b1010_0101`, `1_000.5`; only
   between two digits (`1__0`, `1_`, `_1` aren't numbers, `0x_F` is an error).
4. **`new`, `use`, `in` and `fails` are contextual too**: `new` before a name, a `[` or a literal (`new 5` is
   still refused as `new`); `use` starting a declaration, before a name; `in` after a `for`'s names; `fails` after a
   result's type. Why: `new`, `in` and `fails` are common C names (a new node, an input stream, a count). 27 keywords
   are left; `loop` stays one, and the core statements, `true`/`false`/`null`, `match` and `try` (which start
   expressions, and would be ambiguous with calls) aren't worth freeing.
5. **The rest stays**: `//` comments only; no octal (`012` is an error); no suffixes; the string rules and `\\` lines;
   ASCII names.

### Declarations (2027-01-01)

1. **Every declaration starts with `let` or `var`**: `let x = v`, `let x: T = v`, `var x = v`, `var x: T = v`, globals
   included (`let limit: i32 = 10;`). `:=` is gone, and so are `x: T = v` and `x := v` without a keyword; a
   parameter is a `let` unless it's `var`, and `let` isn't written on it. `match` names its value with `let`:
   `match let token = next(text) { ... }`. Why: one form to read and teach; the ports already wrote it (636 of about
   800 declarations were `let x = v` or `var x = v`, 11 left `let` out); the parser no longer guesses at `name :`.
2. **A `let` of a constant number or `bool` is a constant, typed or not**: `let size: usize = 64;` sizes an array and
   is a case, as `let limit = 10;` is (which still takes its type where it's used). A typed one is still a variable:
   its address can be taken (`&size`), and then it has storage in C; only an untyped one has no address. A lambda
   doesn't capture a constant (so one using only constants is a `fn`). Why: the VM had to start its globals from
   untyped constants to size arrays.
3. **In C, a global constant is a `#define`, named in capitals**: `LIMIT` in the root module, `LEXER_MAX_TOKENS`
   (its module's path first) in others, in the header if it's shared; a typed one carries its type
   (`#define WIDTH ((size_t)4)`). Numbers, `bool`s and strings. Its uses write its name (a whole constant expression,
   `limit * 2`, is still folded). Its name is reserved: a Cx name that is one gets a `_` in C (`LIMIT_`), and one
   that may be C's own (`INT64_MAX`, `SEEK_SET`, `CX_...`) gets a `_` itself (`INT64_MAX_`). A typed constant whose
   address is taken has storage too, under its own name: `static int32_t const scale = SCALE;`. Local constants are
   folded (a name in C for them needs the emitter to stop folding what's built from them: topic 15). Why: capitals
   are how C writes constants; a `#define` is a constant everywhere in C (case labels, static initializers) and for
   every type. (First decided as `enum` constants for `int`s; revised the next day.)
   - Small choices while implementing, agreed: `match` names its value with `let` (`match let tree = make(value)`);
     a typed constant keeps its address; local constants are folded; a lambda that uses only constants is a `fn`.
4. **A local or a parameter may take the name of a global or a function of its module, as in C**; locals still
   can't hide locals (the shadowing that causes bugs), and globals can't repeat. Calling a function a local hides
   says so: "start is a local here (line 2), hiding the module's fn start: rename one". Why: no shadowing of globals
   cost three renames in the VM and is a common complaint about Zig; C programmers expect it. (Revises "No shadowing
   covers a module's functions too", found porting the lexer.)
5. **Kept**: a `var` whose type would come only from a literal must say it (`var count: usize = 0`); mutability
   belongs to places, shallow, with no mutability of fields; no inference for parameters, results or fields; globals
   start from constant values.

### Simple types and conversions (2027-01-02)

1. **An integer widens on its own where every value fits, on every platform**: to a bigger type of the same sign
   (`i8` to `i32`, `u8` to `u64`), or unsigned to a bigger signed one (`u8` to `i16`); `isize` and `usize` count
   as between 32 and 64 bits (`i32` to `isize` and `usize` to `u64` widen; `u32` to `isize` and `usize` to `u32`
   don't). **`f32` widens to `f64`.** Wherever a value is expected (a declared type, a parameter, a result, a field)
   and between the operands of arithmetic and comparisons (the result has the wider type). Signed to unsigned,
   narrowing and integers to floats still take `as`. Why: a conversion that can't fail only adds noise; an implicit
   one that could (signed to a bigger unsigned) would be a check no one sees.
2. **A constant converts on its own to any number type its value fits**, checked when compiling: a typed constant
   (`let count: i32 = 5;`) is a `u64` where one is expected. **`as` of a constant is a constant**, checked when
   compiling (`300 as u8` is an error there) and folded in C.
3. **`as%` cuts bits on purpose**: `300 as% u8` is 44, `-1 as% u32` is `0xFFFF_FFFF`, `hash as% u32` keeps the low
   bits; integers only, two's complement, never checked. C: a cast, `(uint8_t)x`. Why: `%` already means "wraps, on
   purpose" (`+%`); this settles "cutting bits on purpose gets its own spelling".
4. **A range whose ends are untyped constants counts in `usize` when its start isn't negative** (`for index in
   0..limit` indexes with no `as`); `-5..5` counts in `isize`. Why: ranges of literals mostly index.
5. **Kept**: sized names, no `char`, `c_` types only for C; overflow, division by zero and too wide shifts stop the
   program in every build; `+% -% *%`; checked `as`, floats to integers truncating; `bool` as 0 or 1 with `as`; no
   suffixes; `isize` and `f64` as the defaults elsewhere. Later: formatting (most `as c_int` are `printf`'s), and
   what checks cost C's readability (topic 15); narrowing on a sign test (`if found >= 0`) is for topic 5.
6. **Settled implementing, agreed**: C's types have the sizes of the platforms Cx targets (32- and 64-bit, `int` of 32
   bits): `c_int` and `i32` convert both ways, `c_long` counts as 32 to 64 bits, `c_char` converts to nothing on its
   own; a `let` of a typed constant with no type written is a constant too (`let cut = 300 as% u8`); a number that
   doesn't convert says why ("not every i32 fits in u64, so convert it with as"); the ports keep their `as`.

### Expressions and operators (2027-01-02)

1. **Comparisons don't chain**: `a == b == c`, `a < b < c` and `a < b == c` (or an `is` with a comparison) need
   parentheses: `(a == b) == c`. Why: `true == false == false` is `true`, which no reader means; and it lets topic
   12 read `f<i32>(x)` as a call.
2. **A shift mixed with arithmetic (`+ - * / %` and the wrapping ones) needs parentheses**: `a << 1 + 2` is an error,
   `a << (1 + 2)` or `(a << 1) + 2` isn't. Why: C reads it as `a << 3`; like a bitwise operator with a comparison,
   Cx keeps C's precedence and refuses what a reader gets wrong.
3. **`+%=`, `-%=` and `*%=`**, the wrapping operators' assignments.
4. **`>>` of a negative number is arithmetic**: the sign comes in (`-8 >> 1` is `-4`), as every compiler Cx targets
   does it (C leaves it to the implementation).
5. **`==` compares values, wherever that means one thing** (Go's rule, with slices as Rust's): numbers, `bool`s,
   errors, enums without data and `fn`s as before; pointers and owners by address (`@T`, `^T` and `*T` with one
   another: `owner == view` asks whether the view points at the owned memory); **arrays item by item; slices by
   contents** (`word == "quit"`; their identity is `a.items == b.items && a.length == b.length`), `[@]T` too; **structs
   field by field**, each field by its own `==` (a pointer field by address, a slice field by contents). There's none
   for enums with data (`is` or `match`) and closures, nor for a struct with such a field (the error names it).
   **`equal` is gone.** C: an inline `a.x == b.x && ...` in a generated `static inline bool cx_equal_Point(...)` per
   type compared, `memcmp` where the items are plain (integers, `bool`s, pointers, plain enums), a loop where they
   aren't (floats: NaN isn't itself, -0 is 0). Why: `if position == origin` and `if word == "quit"` are what people
   reach for, and `equal` only did the second; `==` may now loop, but only where a slice or an array is, which the
   types show.
6. **Kept**: C's precedence with `as` tighter than every binary operator; parentheses between `&&` and `||`, and
   between a bitwise operator and a comparison; `!` and `~`; no `++` or `--`; assignment a statement; `/` and `%`
   truncating as C's, with division by zero and `MIN / -1` stopping the program; an unsigned `<<` dropping the bits
   shifted out (a bit operation, not arithmetic); `is`; left-to-right evaluation.

### Control flow (2027-01-02)

```
for i in 0..<n { }                       // n left out
for i in 1..=n reversed { }              // n taken: n, n - 1, ..., 1
let inner = items[1..=3];
match c { '0'..='9' { } 'a'..<'n' { } else { } }
return match wanted { "core.add" { native_add } "core.sub" { native_subtract } else { null } };
if found >= 0 { total += items[found]; } // found: i32, no as
```

1. **A range says whether its end is in: `a..<b` leaves `b` out, `a..=b` takes it**, in loops, slices and patterns
   (Odin's pair; Swift has `..<`). A bare `..` is only for what has one end or none (`s[a..]`, `s[..]`, zeros,
   `..Other`); `0..n` is an error saying which to write. Why: `..` meant half open in a loop and closed in a pattern
   (`'0'..'9'` took `'9'`); a reader shouldn't have to know which default applies where. C: `i <= n`, and a loop
   whose end may be its type's last value stops at it before stepping past (`if (i == n) { break; }`).
2. **`match` on text**: a slice of `u8` against string literals, several to an arm, always with an `else`, none
   twice. C: `word.length == 3 && memcmp(word.items, "add", 3) == 0` for each. Why: `==` on slices made chains of
   `if word == "..."` the way to write it; the VM's natives were 24 of them.
3. **Narrowing on the sign**: after `x >= 0` (`x > 0`, `0 <= x`, or the other side of `x < 0`, early exits
   included), a signed integer converts on its own to an unsigned type its positive values fit (`isize` to
   `usize`), by the rules of null narrowing (it ends where `x` may change, a `x += 1` included). A range's index
   starting at a constant `>= 0` is known not negative. The conversion error says so: "..., or test it's >= 0
   first". C: `(size_t)found`. Why: the `if found >= 0` and then `found as usize` of the ports; topic 3 left it here.
4. **`while cond : step` is gone.** Why: no port used it; a step goes at the end of the body, or the loop is a `for`
   over a range. The error says so.
5. **Kept**: `if` as an expression and braces always; `for` over ranges and slices, `reversed`, `for ^item`,
   `for i, value`; `while`; `loop`; labels with `as`; `match` exhaustive without fallthrough, narrowing the name,
   `match let`; `is`; blocks giving values; narrowing on null.

## Open

- Implementation: a fallback for overflow checks where there are no gcc/clang builtins (C23's `ckd_add`, or emitted
  code); generated types (`Slice_T`, closures) are in the shared `cx.h` for programs of several modules (in the file's C for one).
- The rest of SKETCH.md: generics, conversions, uniform calls.
- Found 2027-01-02, for topic 9: an array initialized from a string literal (`var buffer: [16]u8 = "hello"`, decided
  in String literals) isn't implemented: the checker refuses it.
- For 0.0.2's topic 10 (owners and memory), raised 2026-12-30:
  - **`new` is syntax (`new Box { ... }`, `new [n]T`) but `free` a function**, like the rest of the family (`copy`,
    `resize`, `leak`, `replace`). `new` is syntax because it takes a type, and no call can take one. Candidates:
    `new(value)` for one item; a function form for buffers once a call can be given a type (below).
  - **More than one heap** (Windows' `HeapCreate`, pools, mimalloc): owners are `malloc` memory only, and other
    allocators hand out views, so deep free never calls the wrong `free`. Candidates: the owner's type names its heap,
    a type with allocate and free functions (Rust's `Box<T, A>`), with `@T` the default heap; an owner of a heap made
    at runtime carries a pointer to it (C++'s `pmr`); the heap passed to `new` and `free` (Zig's way: the wrong `free`
    goes unchecked).
  - **Typed memory from a raw allocator** (`fn allocate(size: usize) -> ?*void`): a generic wrapper with an `unsafe`
    body needs the size and alignment of a type parameter, a way to adopt raw memory as an owner of a heap, and a way
    for its caller to say which `T` (the expected type does it already: `let node: @Node = heap.create();`).
- For topic 12 (generics), raised 2026-12-30: **revisiting `f<i32>(x)`**. It was ruled out as two comparisons. If
  comparisons don't chain (`a < b > c` is an error, as in Rust), `f < i32 > (x)` can only be type arguments; the one
  case left (`g(a < b, c > (d))`) takes C#'s rule: a `<` after a name, then types, a `>` and a `(`, is a generic call
  (the comparisons are written `(c > d)`). It would give `heap.create<Node>()`, `size_of<T>()`, `vector.make<i64>()`,
  and perhaps `new` as a function (`buffer<i64>(n)`, `heap.new(value)`).
