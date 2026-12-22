# Decisions

What both of us agreed, with the reason and the date. Proposals live in SKETCH.md (or below, under Open) until
they're agreed.

## Decided

- **2026-12-22: Cx is a second syntax for C that compiles to C**, in the spirit of cpp2. Why: C covers a mutable
  machine and a smaller C isn't the point; what's worth changing is its defaults (simpler, better, safer), and
  compiling to C keeps every platform, compiler and library C has.
- **2026-12-22: the name is Cx**, and it's designed by both of us together (neither leads alone).
- **2026-12-22: a private repository, `yandroskaos/cx`**, set up like Pith's (design notes, then the code).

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
4. **Slices: `[]T` reads, `[^]T` writes.** Why: they compose with the element type better than a sigil in front
   (`[^]*Node`: a writable slice of read-only pointers).
5. **Fields have no mutability of their own**: they're part of whichever variable holds the struct, so a `var`
   struct's fields can all change and a `let` one's can't. A field's pointer type still says what it allows.
   Immutability is shallow, as in C: a `let` struct with a `^Node` field can still write that Node. Why: a field
   isn't a place of its own; deep immutability would need ownership, which Cx leaves out.
6. **Functions and types have their own keywords: `fn name(...) -> T {...}` and `type Name = ...`.** Why: easier
   to read than a uniform `name: type = value` for everything.
7. **Dereference is C's prefix `*p`, and `.` reaches through pointers** (`node.value` for a `*Node` or a `^Node`,
   C's `->`). Reading through `*p` works with either pointer; writing (`*q = 5`) needs a `^`. Why: the most
   readable, and the check comes from the type, as in C.

## Open

- Function types and function pointers (something like `fn(i32) -> i32`).
- Type inference: `x := value` (used in examples, not agreed), and the type of a bare literal such as `0`.
- Loops and the other statements.
- The rest of SKETCH.md: initialization, sum types, generics, modules, defer, conversions, uniform calls.
- The first milestone.
- Interop details: declaring C functions in Cx by hand, or reading C headers.
