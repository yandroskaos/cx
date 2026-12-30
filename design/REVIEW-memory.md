# Review: pointers, views and owners (2026-12-28)

2.1, 2.2 and 2.6 are answered by deep free (DECISIONS.md, "Deep free, owners as items, moves that empty a place");
2.3 and 2.7 by "Views reached through pointers stay C's pointers" (unchecked, as C's); the others are still open.

A fresh look at the memory rules as decided and as the checker enforces them, after seven milestones and two real
ports. Part 1 restates the model in one place. Part 2 lists the corner cases: what happens today, and what could
change. Nothing here is decided: each point in part 2 ends with a question for us.

## 1. The model, as it stands

| | one item | many items |
|---|---|---|
| read view | `*T` | `[*]T` |
| read-write view | `^T` | `[^]T` |
| owner | `@T` | `[@]T` |

- **`?` makes a pointer nullable** (`?*T`, `?^T`, `?@T`); slices aren't nullable, `[]` is the empty one.
- **A view never frees, and is copied freely.** Read-only means "I can't write through this", not "nobody writes".
- **An owner points to the heap, moves when assigned or passed, and is used up exactly once on every path**
  (moved, returned, freed, or `leak`ed). Linearity is checked by name, per local, following paths.
- **An owner is lent where a view is expected** (`@T` to `*T` or `^T`); the view can't outlive the owner's use-up,
  and can be kept in a local only (not a field, not returned).
- **Marks narrow on their own only if every mark outside is `*` afterwards** (C++'s rule: `^^T` to `**T`, never
  `^^T` to `^*T`).
- **A pointer or slice into a local can't escape its function** (returned, or stored in a field or global). What a
  callee does with a view it's given isn't checked.
- **Fields can own**; moving one out of an owner you hold leaves a shell (freed, or filled again). Through a view
  the struct stays whole: `take(&p.next)` leaves `null`, `replace(&p.next, other)` leaves `other`, and now
  `resize(&p.items, n)` changes a buffer where it is.
- **`free(x)` of a struct needs its owning fields known empty.**
- **Owners can't be items of arrays or slices** (no `[@]@T`): a collection of nodes has one owner of the whole.
- **Zeros** (`..` in literals, `new [n]T`, a vector's spare room) only for types where zero is a value: numbers,
  `bool`, `?` pointers, slices (owners' too: empty), arrays and structs of those. Not enums, not `*T`/`^T`/`@T`.
- **Narrowing** (`p != null`) holds until something could change the place: for places reached through a pointer,
  any call.
- **`unsafe`**: `adopt(p)` makes a view an owner; `slice(p, n)`, casts, `unchecked`. **`leak(x)`** is safe.

## 2. Corner cases

### 2.1 Leaking a struct that owns through its fields

```
type Node = struct { kind: Kind; children: Vector<?^Node>; };
let node = leak(new Node { kind = ..., children = vector.make() });   // accepted
vector.push(&node.children, child);                                     // grows memory nobody will free
```

Today `leak` uses up the outer owner and says nothing about the owners inside; `free` refuses the same struct.
What's inside is lost to linearity, and later grown through the view. With `-DCX_COUNT_ALLOCATIONS` the program
then ends with "N allocations never freed": that's why `funparse` can't use a `Vector` for its children yet.

- **a.** `leak` follows `free`'s rule: a struct's owning fields must be known empty. Then a leaked tree can't hold
  vectors; fun's tree keeps its hand-grown `[^]?^Node` (with `adopt`, `resize`, `leak`).
- **b.** `leak` is deep: everything the struct owns is given up too. Honest about intent, but the count can't see
  buffers grown after the leak; tests would need a way to say "leaked on purpose" for them.
- **c.** The real answer for a tree that lives until exit is an arena: nodes and their vectors from one block,
  freed at once (decision 9 of allocation). That needs allocators in generics (`Vector<T>` taking where its memory
  comes from), which is a design of its own, wanted by the VM too.

Which: a now (and c later), or b?

### 2.2 Moving an owner out of a field through a view

```
fn swap_out(vector: ^Vector<u8>) -> [@]u8 { return take(&vector.items); }   // refused: take wants a ?@
```

`take` and `replace` cover `?@T` fields; `resize` now covers growing a `[@]T`. But an owner slice field can't be
taken out, although `[]` is already a valid empty owner (zero-valid, freeing it does nothing).

- **a.** `take(&place)` on a `[@]T` leaves `[]`, as it leaves `null` for a `?@T`.
- **b.** Leave it: `replace(&place, [])` already does it, spelled out.

Is `replace(&place, [])` enough, or should `take` cover slices?

### 2.3 Views into memory that changes through a pointer

```
let first = &vector.items[0];
vector.push(&vector, 9);            // may move the buffer
let value = *first;                 // dangling: not caught
```

A view of a *local* owner dies when the owner is used up or resized ("which was resized"). A view taken through a
pointer (`vector.items` behind `^Vector`) isn't tied to anything: the checker can't know the call changed it.
The same gap as milestone 2's "a view a call gives back isn't tied to its owner", and as C's raw pointers.

- **a.** Accept it, and say so: views reached through pointers are C's pointers, unchecked for dangling (as
  decided for shared shapes). Cheap, honest.
- **b.** Tie views to the pointer they came through: after any call given that pointer as `^`, views derived from
  it are dead. Catches this case; it's a first step toward Rust's borrows, and would refuse code that's fine.

Accept (a), or try (b)?

### 2.4 Narrowing through pointers is lost across calls

```
if node.parameters != null
{
    fputs(" <", out);                    // a call: node.parameters may have changed
    print_children(out, node.parameters); // refused: may be null
}
```

Sound (a `*Node` is read-only for us, not for others), and found in the parser port; the fix is a local
(`let parameters = node.parameters;`). It will come up often in the VM.

- **a.** Keep it; the local is one line and says what's meant.
- **b.** Let a call keep facts about places behind `*` views (only `^` views may change them): unsound when someone
  else holds a `^` to the same memory, which is exactly what read-only doesn't promise.

Keep (a)?

### 2.5 Zeros and enums

`[2]Token` couldn't be `[..]` in the parser port because `Token` has an enum field (the record said it was the
views: it wasn't, slices are zero-valid). No enum is zero-valid today, though a plain enum whose first case is 0,
and an enum with data whose first case's data is zero-valid, have a perfectly good zero (C's `{0}`).

- **a.** Zero is valid for a plain enum with a case numbered 0, and for an enum with data whose first case's data
  is zero-valid (or has none).
- **b.** Leave enums out: a zero that silently means "the first case" is the kind of default Cx avoids.

Which?

### 2.6 Owners in collections

`Vector<@Node>` is refused inside the copy ("owners can't be items"), so a vector can't own what it holds. Trees
hold owners in fields (`?@Node`), never in vectors; the VM's heap will have one owner of the whole. A vector of
owners would need a rule like "freed only when empty" (a check at runtime, or popping each item first).

Leave it out until the VM shows whether it's needed?

### 2.7 Views kept in structs

`funlex`'s `Lexer` holds `source: [*]u8`, a view of `main`'s buffer, and tokens hold views of it too. That's
allowed: the view came through a call (`lexer.start(buffer[..length])`), and the rule only stops a view of a
local or of an owner from being stored directly. Nothing ties the lexer to the buffer: freeing the buffer, then
using the lexer, isn't caught. The same family as 2.3.

Fine as part of 2.3's answer?

### 2.8 Generics and owners

A copy is checked with its types, so `Vector<T>` with `T = @Node` meets every owner rule inside the copy (which is
how 2.6 is refused), and a generic that copies a `T` twice is refused for owners only. Messages say which copy.
This works as intended; the cost is that a generic's author learns of owner problems from its users' copies.

Nothing to change now?

## 3. In short

The model holds up: the ports needed `take`, `replace`, the new `resize(&place, n)` and a few locals, and found no
hole in linearity itself. The open questions are at its edges: what `leak` means for what a struct owns (2.1),
how far views are tracked (2.3, 2.7), and small conveniences (2.2, 2.5). My suggestions: 2.1 a (with arenas later),
2.2 b, 2.3 a, 2.4 a, 2.5 a, 2.6 later, 2.7 with 2.3, 2.8 nothing.
