// SKETCH: should lists stay code, or does only {...} run?  (Decided: B, lists are data.)
// The same functions, written both ways.

// ---------------------------------------------------------------
// A) Lists are code, as today: [x 1 +] is both a list and a quotation
//    (commented out: it's the old language, and "::" can't exist in the new grammar, where ":" starts a type)
// ---------------------------------------------------------------
// true  then _    branchA => then . ;
// false _    else branchA => else . ;
//
// []        _  filterA => [] ;
// [x xs...] fn filterA => x fn . [x xs fn filterA ::] [xs fn filterA] branchA ;
//
// mainA => [1 2 3 4] [2 % 0 ==] filterA show
//          [1 +] show ;                  // data or code? The language can't tell, and neither can the type checker

// ---------------------------------------------------------------
// B) Lists are data; only function literals {...} run
// ---------------------------------------------------------------
true  then _    if => then . ;
false _    else if => else . ;

[]        _  filter => [] ;
[x xs...] fn filter => x fn . {[x xs fn filter...]} {xs fn filter} if ;

// With clauses in the literal, if isn't even needed
[x xs...] fn filter2 => x fn . {true => [x xs fn filter2...] ; false => xs fn filter2} . ;
[]        _  filter2 => [] ;

mainB => [1 2 3 4] {n => n 2 % 0 ==} filter show
         [1 2 3 4] {2 % 0 ==} filter show    // point-free: no inputs, so it works on what is below
         [1 '+] show ;                       // a list with 1 and the operator + : plain data

// What B changes:
//   - typing: a list is [t...], a function is {S => T}; a value is never both
//   - "." takes only functions (and operators?)
//   - code with no inputs needs no arrow: {1 2 +} instead of [1 2 +]
//   - point-free code keeps its short form: [2 *] becomes {2 *}, a literal with no inputs that works on
//     what is below it: its type is {S number => S number}, which is where row variables earn their keep
