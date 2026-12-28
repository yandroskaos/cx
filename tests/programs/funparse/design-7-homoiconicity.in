// SKETCH, OPEN DISCUSSION: homoiconicity, with code {...} and data [...] kept apart
//
// The price of separating [ ] and { }: in Joy or Factor a quotation *is* a list, so code is data for free.
// Here code and data are different types. The proposal: get homoiconicity back explicitly, with lossless
// conversions written with the same mirrored syntax as everything else. Nothing here is decided.

// ---------------------------------------------------------------
// Already there: quasiquotation
// ---------------------------------------------------------------
// The value of n is put into the code when adder runs: Lisp's `(+ x ,n), with the variable as the unquote.
n adder => {x => x n +} ;

// ---------------------------------------------------------------
// Data into code: "..." inside { }
// ---------------------------------------------------------------
// Spreads a list's items as code. Each item becomes the code that "does" it:
//   5, "hi", #red, [1 2], (a=1)   pushes it
//   'sq                           calls sq           (a function in code position is called)
//   '+                            applies +
//   {x => ...}                    calls it
// To push a function from spliced code, wrap it: {'sq} is code that pushes sq.
ops compile => {ops...} ;

// ---------------------------------------------------------------
// Code into data: "..." in a pattern
// ---------------------------------------------------------------
// The mirror: {ops...} builds code, the pattern {items...} takes it apart, as [x xs...] does for lists.
{items...} decompile => items ;

main => [1 '+] compile show          // {1 +}
        5 [1 '+] compile . show      // 6
        {2 sq} decompile show ;      // [2 'sq]

// ---------------------------------------------------------------
// Two levels
// ---------------------------------------------------------------
// 1. Code with no inputs ({1 +}): its data form is just a list. Joy-style, cheap, covers most metaprogramming.
// 2. Code with clauses ({x => x 1 +}): needs a data form for clauses, patterns and names, for example
//      [(#clause inputs=[#x] body=[#x 1 '+])]
//    with names as tags. That's what macros would need; level 1 would be its special case
//    "one clause, no inputs".

// ---------------------------------------------------------------
// OPEN: the tension with closures
// ---------------------------------------------------------------
// Closures follow "variables push": in  f run => {f}  the code holds f's function and pushes it.
// Splicing above says a function in code position is called: {[f]...} calls it.
// So {f} and {[f]...} would do different things with the same function.
//
// The root cause: code has two items for a function, "call sq" (sq) and "push sq" ('sq),
// while data has one value for it, 'sq. Any mapping has to choose, and each choice contradicts something.
//
// Options (f = 'sq):
//   A) Nouns and verbs: operators act in code position, every other value pushes; sq is short for 'sq .
//        {f} pushes; [2 'sq] spliced pushes 2 and sq; a call in data is [2 'sq '.]
//        + uniform, says what code really is (pushes plus actions); - calls take two items in data,
//          and an operator is pushed from data only wrapped: [{'+} '.]
//        With operators as ordinary words (8-native.fun), A simplifies: "." is the only verb, + is short for '+ .
//   B) Functions in code position are called (the proposal above)
//        {f} calls; [2 'sq] spliced calls sq
//        + simplest to explain; - breaks "variables push": closures over functions need wrapping
//   C) A separate "call" value, like Factor's words: a new literal, e.g. `sq, meaning "call sq" in data
//        {f} pushes; [2 'sq] pushes; [2 `sq] calls
//        + code stays readable as data; - one more kind of literal, only for metaprogramming
//   D) No raw splicing: data becomes code only by composing functions, as in [f g] compose
//        {f} pushes; [2 'sq] can't be spliced
//        + avoids the question; - no decompiling, homoiconicity reduced to combining functions
//
// Underneath: how much homoiconicity do we need? Mainly for macros and code generation (rare): C or D may be
// enough. Central to the language's identity, as in Joy: A is the honest model.

// ---------------------------------------------------------------
// Open edges
// ---------------------------------------------------------------
// - Typing: compile is {[any...] => {S => T}}; the effect of the result is unknown before running,
//   so the checker treats it as something callable it can't see into.
// - Closures: {x => x n +} with n = 5 decompiles with 5 put in; the name n is gone.
// - Named functions: does 'sq decompile give its clauses? Useful for debugging, but every function's
//   source becomes inspectable.
// - eval of a string is parsing: a separate question, left out.
