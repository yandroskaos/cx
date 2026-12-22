# A first sketch (Claude's proposal, 2026-12-22: not discussed yet)

Each item says what it is, why, and what C it becomes. Everything here is open until both of us agree; agreed
items move to DECISIONS.md.

## Declarations read left to right: `name: type = value`

```
count: i32 = 0;                                   // immutable
var total: f64 = 0;                               // mutable, on request
add: (a: i32, b: i32) -> i32 = { return a + b; }
```

Why: C's declarations read inside out (`int (*f)(int)`), and `char* x, y` makes `y` a char. cpp2 uses this form,
and so does fun's redesign. C: `int32_t const count = 0;`, `int32_t add(int32_t const a, int32_t const b)`.

## Const by default, `var` for mutable

Parameters can't be changed; neither can what a pointer points to, unless the type says `*var T`. Why: the safe
choice should be the short one (fun's C VM needed ~300 consts added by hand). C: `const` everywhere it applies.

## Every variable is initialized

`x: i32;` is an error; `x: i32 = undefined;` says it on purpose. Why: reading an uninitialized variable is one of
C's quietest bugs.

## Slices: `[]T`, a pointer and a length

String literals are `[]u8`. Indexing checks the bounds; `unsafe` turns that off. C: a struct per element type,
`struct Slice_u8 { uint8_t const* items; size_t length; }`, and indexing through a checked inline function.
Why: most of C's memory bugs are a pointer that lost its length.

## Pointers that can't be null: `*T`, and `?*T` for those that can

A `?*T` must be checked before it's used (`if p { ... }`, where p is a `*T` inside). C: plain pointers; the check
is the compiler's, so it costs nothing at runtime.

## Sum types and an exhaustive match

```
Value: type = union { number: f64, string: *String, list: *List };
match value { number(n) => ..., string(s) => ..., list(l) => ... }
```

C: a struct with a tag enum and a union, and a switch. The compiler checks every case is handled and that no
field is read under the wrong tag. Why: tagged unions are everywhere in C, checked nowhere.

## Generics by copying: `Vector<T>`

C: one copy per type used, `Vector_Value`, `Vector_Clause`. Why: today it's macros, which neither the compiler nor
the tools understand.

## Modules instead of `#include`

A file is a module; `import` replaces `#include`. No headers to keep in step, no forward declarations, no order
of declarations, no prefixes to avoid clashes (names are qualified by module). C: a `.c` and a `.h` per module,
names prefixed with the module's.

## `defer`

`f: *FILE = fopen(...); defer fclose(f);`. C: the deferred code copied at every exit of the block. Why: cleanup
next to the acquisition can't be forgotten, and an early return can't skip it.

## No implicit conversions

`as` for casts; `bool` is its own type; integer overflow is checked in debug builds. C: explicit casts, and
`__builtin_add_overflow` and the like in debug.

## Calls: `x.f(y)` is `f(x, y)`

Uniform call syntax, as cpp2 has: code reads left to right without classes. C: the plain call.

## Left out on purpose

Classes, exceptions, overloading, the preprocessor in Cx code, implicit allocation.

## How to build it

- The transpiler in C first; maybe in Cx later, as cppfront did.
- C functions are declared in Cx by hand, starting with a small part of libc; reading C headers can come later.
- The real test: porting fun-lang's C VM (`c/vm.c`) to Cx, with the same output, the same speed and less code.

## A first milestone (proposed)

Declarations, functions, structs, slices, const by default, initialization and `defer`, compiling a small program
to C that builds with gcc and runs. Then sum types and match; then porting a piece of the VM.
