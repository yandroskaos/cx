# Proposal: deep free (2026-12-28): agreed, see DECISIONS.md "Deep free, owners as items, moves that empty a place"

From the review of pointers, views and owners (`REVIEW-memory.md`): most of the memory rules exist because owners
stored inside other values have no name for linearity to follow, and Cx has neither destructors nor moves that
leave something behind. C++ needs none of these rules: its destructors are deep, and its moves leave an empty
object. This proposal takes those two ideas into Cx without hidden calls: `free` stays written, once, by whoever
holds the owner; what it frees is everything the owner owns.

Three parts, each usable without the next: **A** deep `free`; **B** owners as items, once A can free them; **C** a
move out of a place leaves its empty value, and owner places are always `?@T` or `[@]T`. At the end, which rules each removes, and what it costs.

## A. `free` is deep

```
type Node = struct { word: [@]u8; count: i32; left: ?@Node; right: ?@Node; };

fn forget(tree: ?@Node)
{
    free(tree);              // frees word, left and right (all the way down), then the node
}
```

1. **`free(x)` frees what `x` owns, then `x`**: its owning fields (`@T`, `?@T`, `[@]T`), a case's owned data in an
   enum, recursively. Views in fields (`*T`, `^T`, `[*]T`) are never followed: they don't own.
2. **The types say what to free, so the C is generated**: one function per type that owns, made when it's freed.

```c
static void cx_free_Node(Node* node)
{
    while (node != NULL)                 // the last owning field is a loop: a long list doesn't recurse
    {
        Node* const next = node->right;
        cx_free(node->word.items);
        cx_free_Node(node->left);
        cx_free(node);
        node = next;
    }
}
```

3. **The last owning field is freed by a loop**, so a linked list of a million nodes uses no stack; a tree recurses
   to its height (as any walk of it does).
4. **Ownership can't form cycles** (an owner has one holder, by linearity), so a deep free always ends. Shared
   shapes keep their rule: one owner of the whole, nodes pointing at each other with views, never followed.
5. **`leak(x)` is deep too**: everything `x` owns is given up with it (and taken off the count of allocations).
6. **Linearity is unchanged for locals**: each owner is still used up once on every path; `free` is one way.

**Removes**: "free needs a struct's owning fields known empty" (milestone 2's checker detail 1; the tracking of
which are known empty stays, for assigning a new owner into a field), and the question of leaking a struct that owns (review
2.1). Shells stay only as "a field moved out of an owner you hold", and a shell is freed deeply like any value
(its moved fields known gone).

## B. Owners as items, when their type has an empty value

```
type Node = struct { kind: Kind; children: Vector<?@Node>; };   // the tree owns its nodes

let program = try parse(source);       // @Node
defer free(program);                   // the whole tree, its vectors and their nodes
```

1. **A slice or array may hold owners whose type has an empty value: `[@]?@T`, `[N]?@T`** (not `[@]@T`). Its
   spare room is that empty value already (zeros are `null`), so a deep free frees every item that isn't `null`.
2. **An item is a place, like a field**: moved out with `take(&items[i])` or `replace(&items[i], other)`, which leave
   an empty value behind; read through views (`*T` of it) without moving.
3. **A generic container gets this for free**: `Vector<?@Node>` is a struct with a `[@]?@Node`, so freeing the vector
   frees its nodes; `Vector<@Node>` stays refused (inside its copy) until there's a reason.

**Removes**: "owners can't be items of arrays or slices" (fixes after review 4) for `?@` items, and with it the
need to leak fun's tree: `funparse` owns its tree, frees it once at the end of `main`, and has no `unsafe` left.

## C. A move out of a place leaves its empty value

```
fn pop(list: ^List) -> ?@Node
{
    let head = list.head;                  // moved out: list.head is null now
    if head != null
    {
        list.head = head.next;             // moved out of head: head.next is null now
    }
    return head;
}
```

1. **Moving an owner out of a field or an item, through a view or not, leaves its type's empty value**: `null` for
   `?@T`, `[]` for `[@]T`. That's C++'s move (the source left valid and empty), and Rust's `take`, written as an
   assignment. The struct stays whole, so it works through a view.
2. **What's left is safe to read**: a `?@T` must be checked for `null` before use anyway, and `[]` is an empty slice.
3. **A field or an item that owns is `?@T`, or a `[@]T`: never `@T`.** A place is where "nothing here" happens (a
   missing child, a list's end, a vector's spare room, a field moved out of), so every owner place has an empty
   value. `@T`, never null, is for locals, parameters and results, where linearity follows it by name and "certainly
   there" is worth saying: `new` gives an `@T`, `fn insert(tree: ^Tree, node: @Node)` takes one, a function that
   makes an image returns `@Image`. Why: every pointer keeps the same rule (never null; `?` adds null), and every
   place an owner is stored in can be emptied.
4. **In C, the move is two lines**: `Node* const head = list->head; list->head = NULL;`.

**Removes**: `take` (an assignment does it), "an owner can't be moved out through a view", and shells: every
owner place can be emptied, so moving out of one never leaves a hole.

## What stays

- Linearity for local owners: used up once on every path (moved, returned, freed, leaked).
- Lending: an owner where a view is expected; a lent view dies with the owner's use-up (or its resize).
- Views of locals don't leave their function; other views are C's pointers, unchecked for dangling.
- `replace(&place, value)`, to put a value in and get the old one out in one step.
- `resize(&place, n)`, for a buffer where it is.

## The rules before and after

| Today | With A | With A + B | With A + B + C |
|---|---|---|---|
| free needs owning fields known empty | gone | gone | gone |
| which fields are known empty (tracked) | stays, for assignments only | the same | the same |
| leaking a struct that owns (open) | deep leak | deep leak | deep leak |
| owners can't be items | stays | `?@T` items allowed | `?@T` items allowed |
| shells | moved fields only | moved fields only | gone (owner places are `?@T` or `[@]T`) |
| `take` | stays | stays (fields, items) | gone (assignment) |
| no move out through a view | stays | stays | gone |
| `@T` fields and items | allowed | allowed | refused: `?@T` |

## What it costs

1. **`free` does more than one `free()`**: a walk of what's owned. It's written where it happens, and it's what a
   correct program does anyway, by hand (`free_tree`); the C shows the generated function.
2. **A tree's depth is stack**: a degenerate tree recurses deeply (lists don't, by rule A3). A hand-written free is
   still possible, freeing fields before the node.
3. **With C, a moved-from field holds `null` or `[]` quietly**: reading it is no error (C++'s "use after move", for
   places only; locals are still linear). The `?` check makes it safe, not wrong.
4. **Owners from C** (`?@c_char` from `strdup`) are freed deeply by their declared type: an extern struct's owning
   fields must say truly what C allocated (as the declaration already must).
5. **Not a destructor**: only memory. A file or a lock still has its own function to close it, called by hand
   (or by `defer`).

## Questions for us

1. Deep `free` (A): yes?
2. Owners as items of `?@T` (B): now, so `funparse` owns its tree, or later?
3. Moves that leave the empty value, with owner fields and items always `?@T` or `[@]T` (C): yes, and drop `take`?
