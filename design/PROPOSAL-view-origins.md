# Proposal: view origins (2026-12-30): declined, see DECISIONS.md "Views reached through pointers stay C's pointers"

Kept as a record. Declined because the views real programs keep point into heap memory one owner of the whole holds
(left unchecked here too), and the bug it catches is rare and local, for a pass over the whole program and errors far
from their cause.

From the review of pointers, views and owners (`REVIEW-memory.md`, 2.3 and 2.7): a view reached through a pointer, or
kept in a struct, isn't checked for dangling. This proposal checks it when compiling, with nothing written in
signatures and nothing added at runtime, by inferring where each view comes from and what each function can do to
the memory behind it. The idea is Blood's ([blood-lang.org](https://blood-lang.org), its `docs/features/ownership-spec.md`):
views without lifetimes, checked through summaries of functions. Cx needs less of it than Blood does, because Cx
keeps C's aliasing.

## The problem

```
fn grow(vector: ^Vector<i64>) -> i64
{
    let first = &vector.items[0];
    push(vector, 9);              // may resize vector.items: first now points into freed memory
    return *first;                // compiles today; reads freed memory
}

fn tokens(text: [*]u8) -> lexer.Lexer
{
    var buffer = new [64]u8;
    let scanner = lexer.start(buffer[..]);   // scanner keeps a view of buffer
    free(buffer);
    return scanner;                           // compiles today; the view dangles
}
```

What's checked today: a view of a **local owner**, kept in a local, dies when that owner is freed, moved or resized
(`which was resized`). What isn't: a view taken **through a pointer** (`vector.items` behind `^Vector`), and a view a
**call gives back** or **a struct keeps** (milestone 2's known gaps; the review's 2.3 and 2.7).

## What makes a view dangle in Cx

Blood, like Rust, enforces one writer or many readers: a live view blocks every write to its place. Cx deliberately
doesn't (a `*T` means "I can't write through this", not "nobody writes"), so writes never kill a view. Only four
things do, all of them on an owner:

1. `free(place)`, of the owner or of something that owns it;
2. `resize(&place, n)`, of the buffer;
3. moving the owner out of its place (which leaves it empty);
4. writing a new owner into the place (the old one was empty, or the program stopped: nothing it held is reachable).

So a view needs to know which owners it depends on, and a call needs to say which owners it may do these things to.

## The proposal

1. **Every view has origins: the owner places it may point into, inferred, never written.** A place is a local, a
   parameter, a global, or a path from one: `vector.items`, `tree.left.word`, `boxes[*]` (items aren't told apart).
   A view from a literal, from C, or from `unsafe` has no origins: it's never invalidated, as now.
2. **A view dies when one of its origins may be invalidated**: when a place it depends on, or one that owns it, is
   freed, resized, emptied or given a new owner. Freeing `vector` kills views of `vector.items[0]`; resizing
   `vector.items` kills views into the items; emptying `stack.top` kills views of `stack.top.value`. Using a dead view
   is an error: `first views vector.items, which push may resize (vector.cx:8)`.
3. **Every function has a summary, inferred over the whole program** (Cx checks every module together already):
   - **what a returned view may point into**: some of its parameters (paths through them), globals, or nothing;
   - **which owner places reached through its `^` parameters, and which globals, it may invalidate** (free, resize,
     empty or refill), directly or through the calls it makes.

   A call kills the caller's views whose origins meet what the callee's summary invalidates. A `*` parameter can't
   be invalidated through (it reads), and an owner passed in is moved, gone already. Recursive functions are summed
   up by a fixpoint: the sets only grow, so it ends.
4. **A struct kept in a local carries the origins of the views in its fields.** `lexer.start(buffer[..])` returns a
   `Lexer` whose origins are `buffer`'s (from `start`'s summary: its result keeps a view of its argument); after
   `free(buffer)`, using `scanner` is an error. The same goes for a struct literal built with a view in it.
5. **Views stored into memory reached through a pointer or an owner stay unchecked**, as decided for shared shapes:
   one owner of the whole, its nodes pointing at each other with views (the VM's `Name.global`, a tree's parent
   pointers). Those are C's pointers. Tracking them would need lifetimes in types.
6. **C and `unsafe` are trusted, as now**: a function in an `extern` block invalidates nothing unless its declaration
   takes an owner (`@T`); `adopt`, `leak` and `slice` make views with no origins.

## Examples

```
fn first(vector: *Vector<i64>) -> *i64              // summary: the result points into vector.items
{
    return &vector.items[0];
}

fn push<T>(vector: ^Vector<T>, item: T)             // summary: may resize vector.items
{
    ...
}

fn fine(vector: ^Vector<i64>) -> i64
{
    vector.length = 0;                               // a write: views live on (C's aliasing)
    let head = first(vector);                        // origins: vector.items
    let copy = *head;
    push(vector, copy);                              // head is dead from here: it isn't used again, so fine
    return copy;
}

fn wrong(vector: ^Vector<i64>) -> i64
{
    let head = first(vector);
    push(vector, 1);
    return *head;                                    // error: head views vector.items, which push may resize
}
```

## What changes, and what stays

- **Removed**: the review's 2.3 and 2.7 for views kept in locals, in struct values held in locals, and in results;
  milestone 2's gap "a view a call gives back isn't tied to its owner".
- **Possibly relaxed, later**: "a view of an owner is kept in a local only, not returned or stored" (milestone 2,
  detail 8), since a returned view now carries its origins to the caller.
- **Unchanged**: C's aliasing (writes don't kill views); linearity of owners; views stored into heap memory unchecked;
  no runtime cost, and the C is the same.

## What it costs

1. **The checker needs summaries**: a pass over every function before checking bodies against them, iterated to a
   fixpoint for recursion; copies of generics get their own. Places and their paths, which narrowing and linearity
   already follow, gain origin sets on the views.
2. **An error can appear far from its cause**: editing `push` so it may resize can make `wrong` fail in another
   module, with no change to `push`'s signature (Blood says the same of itself). The message must name the callee and
   the line inside it where the invalidation happens.
3. **It's conservative**: a call that *may* resize kills the views even on the paths where it doesn't. A view can be
   taken again after the call.
4. **Precision has a limit**: items are one place (`boxes[*]`), so freeing `boxes[3]` kills views of `boxes[0]` too.

## Alternatives

- **Leave it as now**: views through pointers are C's pointers, documented. Nothing to build; the bug stays possible.
- **Check within one function only**: a call that takes a `^` kills every view taken through it, with no summaries.
  Simple and local, but it refuses a view kept across a call that can't invalidate it (`count(vector)`, which only
  writes `vector.length`, kills a view of `vector.items`), and says nothing about returned views or structs.
- **Lifetimes in signatures** (Rust): precise and local to each function, but the annotations Cx chose to leave out.
- **Checks at runtime** (generations in fat pointers): breaks exact interop and "every feature lowers to obvious C".

## Questions for us

1. Origins and inferred summaries for views in locals, struct values in locals and results: yes?
2. Field-precise summaries (as Blood: `advance(mut g)` keeps a view of `g.name`), or one flag per `^` parameter ("may
   invalidate what's under it") to start, refined later?
3. Relax "a view of an owner can't be returned or stored" (milestone 2, detail 8) now, or keep it for a later step?
