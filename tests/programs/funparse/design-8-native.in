// SKETCH: operators are words, and clauses can be native (C, asm, ...)
//
// Every operator is a word like any other. Some clauses are written in Fun, some are native:
// their code lives outside Fun. A native clause is the founding item name:type=value,
// where the value is a tagged object describing where the code lives.

// ---------------------------------------------------------------
// The prelude: the built-in operators, declared in Fun itself
// ---------------------------------------------------------------
'+    : {number number => number} = (#native name="add") ;
'+    : {string string => string} = (#native name="concat") ;
'-    : {number number => number} = (#native name="sub") ;
'show : {any => <>}               = (#native name="show") ;

// A native function from a library
'sqrt : {number => number} = (#native lib="libm" name="sqrt") ;

// ---------------------------------------------------------------
// Programs add clauses to the same set
// ---------------------------------------------------------------
// The same rules as for any function: the most specific clause runs, ambiguous overlaps are errors,
// signatures are a set. A program can add a clause more specific than a native one.
vec:type = (#vec x:number y:number) ;

(#vec x=a y=b) (#vec x=c y=d) + => (#vec x= a c +  y= b d +) ;

main => (#vec x=1 y=2) (#vec x=3 y=4) + show      // (#vec x=4 y=6)
        16 sqrt show ;

// ---------------------------------------------------------------
// Rules for native clauses
// ---------------------------------------------------------------
// 1. A native clause must have a signature: the checker can't simulate native code, and the runtime
//    needs to know how to pass values across. Types stay optional for Fun code; native code is always typed.
// 2. At the boundary, inputs and results are both checked at runtime. (Fun clauses have their results
//    checked only before running; a native result can't be, so it's checked when it comes back.)
// 3. Only values that can cross: numbers, strings, booleans, tags, and lists and objects of those.
//
// Side effect on homoiconicity (option A): with operators as ordinary words, "." is the only verb:
// + is short for '+ . just as sq is for 'sq . — one primitive action, applying.
