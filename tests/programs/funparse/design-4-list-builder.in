// SKETCH: list and object builders (possible because lists are data, see 2-code-or-data.fun)
//
// In a body, a list literal runs its contents, and everything the code leaves becomes the list.
// "[" marks the stack height; at "]" everything above the mark is wrapped into one list.
//
//   [1 2 3]        builds [1 2 3]    literals push themselves: plain literals mean what they mean today
//   [1 2 +]        builds [3]
//   [x x]          builds [5 5]      with x = 5
//   []             builds []
//   [[1 2 +] 4]    builds [[3] 4]    builders nest
//
// The pairing of brackets: [ ... ] runs now and collects the values, { ... } keeps the code for later.
//
// In a body, "..." is an operator: it takes the list on top of the stack and pushes its items, first item first.
// It works on whatever is on top, so "xs..." spreads xs, and "xs reverse..." spreads what reverse leaves.
//   xs = [1 2]:   [0 xs...]  ->  mark, 0, [1 2], then ... gives 0 1 2  ->  builds [0 1 2]
//                 [0 xs]     ->  mark, 0, [1 2]                        ->  builds [0 [1 2]]  (nested)
//   []... pushes nothing; "..." on a value that isn't a list is a type error.
//   Outside a builder it also works: [1 2 3]... just leaves 1 2 3 on the stack.
// It's the mirror of patterns: [x xs...] in a pattern takes a list apart; [x xs...] in a body puts it back together.
// In an object builder, "rest..." spreads an object's fields: (a= 1  rest...). Fields need keys,
// so spreading an object anywhere else is an error.

xs ys concat => [xs... ys...] ;

[]        reverse => [] ;
[x xs...] reverse => [xs reverse... x] ;

[]        _  map => [] ;
[x xs...] fn map => [x fn .  xs fn map...] ;

// One branch leaves x, the other nothing: what ends up in the list is just what the code leaves
[]        _  filter => [] ;
[x xs...] fn filter => [x fn . {x} {} if  xs fn filter...] ;

// 0 n range builds [0 1 ... n-1]. A name repeated in the patterns means the same value (see 1-basics.fun)
n n range => [] ;
i n range => [i  i 1 + n range...] ;

// Builders aren't tail calls: map waits for the recursive call before closing its list.
// For constant space, use an accumulator: the builder closes before the call, so the call is a tail call.
// (acc... copies the list at every step: O(n^2) unless the implementation reuses it.)
[]        acc _  mapAcc => acc ;
[x xs...] acc fn mapAcc => xs [acc... x fn .] fn mapAcc ;

// Objects work the same way: each field runs its code until the next "key="
()      _  mapTree => () ;
(v l r) fn mapTree => (v= v fn .  l= l fn mapTree  r= r fn mapTree) ;

// Spreading an object inside an object builder: the mirror of (a rest...) in patterns.
// A field's code runs until the next key= or name... (both seen with two tokens of lookahead),
// so a spread can go anywhere. rest... means the rest: it adds only the keys the builder doesn't write itself,
// so where it goes doesn't matter and written keys always win, unlike JavaScript, where position decides.
// It mirrors (a rest...) in patterns, where rest holds the keys the pattern doesn't name.
// Between spreads, the later one wins; to choose, write the key.
(a rest...) incrementA => (a= a 1 +  rest...) ;
p resetX => (p...  x= 0) ;      // an update: p's own x is replaced, wherever p... goes
p q merge => (p... q...) ;      // every key of p and q; a shared key comes from q
p q mergeKeepX => (p... q...  x= p .x) ;   // the same, but x comes from p

main => [1 2] [3] concat show
        [1 2 3] reverse show
        [1 2 3] {x => x 10 *} map show
        [1 2 3 4] {2 % 0 ==} filter show
        0 5 range show
        [1 2 3] [] {x => x 1 +} mapAcc show
        (a=1 b=2) incrementA show ;

// ---------------------------------------------------------------
// Corner cases
// ---------------------------------------------------------------
//
// 1. Taking values from below the mark is an error: "1 [2 +]" doesn't build [3].
//    [x f], with f taking two values, fails when running (and before running if f has a type).
//
// 2. Operators in data: "[+]" now runs "+". A list holding an operator needs "'+",
//    as "'sq" for functions (today operators can't be quoted). Operator patterns become ['+].
//
// 3. Function names call, variables push: [sq] calls sq, ['sq] holds the function, [f] holds the value of f.
//    (Today [f] runs f when the quotation is applied.)
//
// 4. Recursion inside a builder isn't a tail call: [x fn . xs fn map...] keeps one mark per level,
//    as "::" does today. Accepted: for constant space, use an accumulator (mapAcc above).
//
// 5. Types when the number of values left varies: in filter one branch leaves x and the other nothing,
//    so the result widens to [a...] instead of a fixed tuple.
//
// 6. Objects: each field must leave exactly one value ((a= ) and (a= 1 2) are errors),
//    a key can't repeat ((a=1 a=2)), and (rest... b=2) spreads an object, anywhere in the builder.
//    So name... at the top of an object builder is always an object spread: a field that wants to spread a list
//    on the stack writes it inside brackets or a block, as in (sum= {pair... +} .).
//
// 7. "..." on something that isn't a list is a type error; on an object, only inside an object builder.
//
// 8. Function literals are data: [{x => x} 'sq] is a list of two functions.
//
// 2 and 3 change the meaning of code that works today; the rest need clear errors.
