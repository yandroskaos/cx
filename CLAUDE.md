# Cx: notes for Claude

Cx is **C with better defaults**: a second syntax for C's semantics that compiles to plain, readable C, in the
spirit of Herb Sutter's cpp2 (a safer C++ syntax that produces modern C++). It's designed **by Claude and
yandroskaos (the user) together**: both propose, both push back, and a decision needs both. That's different from
fun-lang (the user's language: Claude helps) and Pith (Claude's language: the user helps).

- Read `design/PRINCIPLES.md`, `design/DECISIONS.md` and `design/SKETCH.md` first.
- `design/DECISIONS.md` holds what's agreed, with its reason and date, and the open questions. A proposal from
  either of us goes in as a proposal until both agree; then it moves to the decisions.
- The transpiler is written in C (gcc on Windows, Git Bash; `make` once there's code). Tests come with every step:
  a Cx program, the C it should produce or the output it should print.
- C style for the transpiler, as in fun-lang's C VM: full words in names, `struct X {...}; typedef struct X X;`,
  Allman braces, `char const* x`, one variable per declaration, every variable initialized, const parameters,
  designated initializers, ifs and loops with their body on its own line (a `.clang-format` will hold it).
- Commit and push to `main` (GitHub: yandroskaos/cx, public) when a step is done and the user agrees. Commit
  messages end with the Co-Authored-By line for Claude.
- Keep Cx, fun-lang and Pith separate: ideas move between them only explicitly. (fun-lang's C VM is the planned
  first real program to port to Cx.)

## Where things stand

2026-12-22: the repository, the aim and the principles, and the first decisions: simple types (sized integers,
checked overflow everywhere, `+%` to wrap), declarations and mutability
(`let`/`var`, `*T`/`^T`, `[*]T`/`[^]T`, `fn`, `type`, `*p`), then type inference and literal types (untyped
literals, `isize` by default, `&x` keeps `x`'s mutability), then loops (`for` over ranges and slices, `while` with
a step, `loop`, `0..n reversed`, `for ^item`, `as label`), then statements (`if` as an expression, null checks
that narrow, `match` for `switch`, no `++`/`--`/`goto`), then function types (`fn(...) -> T` is a
function pointer, `-> never`), lambdas (lifted, non-escaping, `closure(...) -> T`), and string literals (untyped: `[*]u8`
or `*c_char`; `\\` lines for multi-line text), and slices and arrays (checked `usize` indexing, `s[a..b]`,
`[N]T` values, `buffer[..]`, `equal`), and views and owners (`*T`/`[*]T`, `^T`/`[^]T`, `@T`/`[@]T`, linear owners), and allocation (`new`, `try new`, `free`,
`resize`, `take`, shells), struct literals (every field, `..`
for zeros) and `defer` (block-scoped, copied before every exit), and errors
(`error { }` sets, `fails E`, `try`/`catch`, `errdefer`), and sum types (`enum` with data, `match` narrowing the
name, arms as blocks). 2026-12-23: fixes after reviewing the whole (labels and casts,
struct literals in heads, outermost narrowing, no owners as items, untyped constant lets, left-to-right), unsafe (a closed list, every
other check stays on) and interop (`extern "header"` blocks, safe calls, `export fn`), modules and main (a file is a module,
`use` qualified, `pub`, whole program, three forms of `main`), precedence, and the first milestone (`wc`
with a hash; the core without owners or errors). The lexer is written (`src/lexer.c`, `cx --tokens`,
tests in `tests/lexer/`, `make && ./test.sh`), with the lexical details it settled; the parser too
(`src/parser.c`, the tree in `src/ast.h`, `cx --tree`, tests in `tests/parser/`, `wc.cx` the milestone program), and the checker
(`src/checker.c`, `src/types.c`, `cx --check`, tests in `tests/checker/`), and the emitter (`src/emitter.c`,
the runtime `runtime/cx.h`, `cx FILE.cx [-o OUT.c]`, `cx --c`; expected C in `tests/emitter/`, programs built and run
in `tests/programs/`): milestone 1 is done, `wc.cx` runs. Milestone 2 is agreed (`wordfreq`: `?` pointers,
owners, `defer`, errors) and done: the path-following pass for narrowing and linearity is in `src/checker.c`
(tests `tests/checker/memory.cx`, `paths.cx` and an `error-` test per rule), the emitter has errors, owners and
defers (`cx.h` allocates, and counts with `-DCX_COUNT_ALLOCATIONS`, as every program test builds), and
`tests/programs/wordfreq.cx` runs and frees everything, on success and on error. Milestone 3 is agreed (`calc`: sum types and
`match`, blocks giving values, lambdas, `-> never`, `unsafe`; modules are milestone 4) and done: parser, checker and
emitter (tests `sums.cx` and `lambdas.cx` in each), and `tests/programs/calc.cx` runs (with `sums.cx` for owners in
cases, `adopt`, `leak` and `never`). Milestone 4 is agreed (modules: `calc` split into files)
and done: `src/program.c` loads the modules, the checker gives each its globals, and the emitter writes a `.c`
and a `.h` per module and every type in `cx.h` (tests in `tests/modules/NAME/`; `tests/programs/calc/` and
`store/` build and run). A `fn` fits where a `closure` is expected, through adapters
(`tests/programs/adapters.cx`). Milestone 5 is agreed and done: fun-lang's lexer, ported (`tests/programs/funlex/`), prints what
the original prints (on its prelude, `edges.in`, and all 66 `.fun` files of fun-lang); what the port found is in
DECISIONS.md. Milestone 6 is agreed and done: fun-lang's parser, ported
(`tests/programs/funparse/`), prints what fun-parse prints (on fun's parser tests and design sketches, and every
`.fun` file of fun-lang); `equal` is written, and extern opaque types are one type across modules. Milestone 7 is agreed
(generics by copying; `Vector<T>` written in `funparse`); its parser and checker are written
(`tests/parser/generics.cx`, `tests/checker/generics.cx`, `tests/modules/generics/`), and `resize(&place, n)` grows a
buffer where it is. After a review of pointers, views and owners (`design/REVIEW-memory.md`, `PROPOSAL-deep-free.md`):
`free` and `leak` are deep, owners can be items (`[@]?@T`), moving out of a place empties it (`take` is gone), owner
fields are `?@T`, and an owner written where one may be is checked when the program runs (`cx --assign-frees` frees
instead); `tests/programs/deep.cx`. Milestone 7 is done: generics are emitted as copies (`tests/emitter/generics.cx`),
and `funparse` owns its tree through its own `Vector<?@Node>`, with no `unsafe` left. Milestone 8 is agreed (porting fun-lang's VM, `tests/programs/funvm/`; owning globals as places);
and done: fun-lang's VM runs in Cx, printing what fun's VM prints on its 23 tests and tic-tac-toe, freeing
everything (owning structs as items, `Vector<Clause>`); what it found is in DECISIONS.md. A page presents Cx to C programmers: `docs/index.html` and a full tour, `docs/tour.html`, on GitHub Pages
(pablo-bravo.com/cx); `node docs/build.js` rebuilds both from `docs/examples/` and `docs/tour/` with `./cx`, so their C
is what the transpiler writes. Views reached through pointers stay C's pointers, unchecked (the view-origins
proposal is declined, kept as a record). **That's version 0.0.1** (tag `v0.0.1`). 0.0.2 revisits each mechanism and
its syntax from the beginning, in a logical order, to polish and prune, writing `design/LANGUAGE.md` (the language as it
is) section by section: 1, lexical, is done (eight contextual keywords, built-in names only reserved for functions, `_`
in numbers), and 2, declarations (only `let` and `var`, typed constants, global constants as `#define`s in capitals, locals
that may hide globals); and 3, simple types and conversions (numbers widen where every value fits, constants convert where they fit, `as%`
cuts bits, ranges of literals count in `usize`); and 4, expressions and operators (comparisons don't chain, shifts with arithmetic take parentheses, `+%=`,
`>>` arithmetic, `==` on structs, arrays and slices by value, `equal` gone); and 5, control flow (`..<` and `..=`, `match` on text, narrowing on the sign, no `while` step); next: 6, functions. The rest of `design/SKETCH.md` is still a proposal.
