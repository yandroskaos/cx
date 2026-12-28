// SKETCH, not runnable yet: the common ground of every variant
//
// Four kinds of brackets, one meaning each:
//   [ ]   list        [1 2]          type [number...], [t u]
//   ( )   object      (a=1 b=2)      type (a:number b:number)
//   { }   function    {x => x x *}   type {number => number}
//   < >   several values on the stack: types only, <u t>; <> is none (void)
//
// Literals, one per type:
//   5  "hi"  true  [1 2]  (a=1 b=2)  {x => x x *}
//
// Items: name:type=value, every part optional
//   x            anything, named x
//   :number      a number
//   n:number     a number, named n
//   5            exactly 5 (short for =5)
//   [x rest...]  a list shape (short for =[x rest...])
//   l=[x rest...]  the same, and the whole list named l
//   _            anything, unnamed

// The most specific definition runs, whatever the order
n:number fact => n 1 - fact n * ;
0        fact => 1 ;

x   dup  => x x ;
x y swap => y x ;
_   drop => ;                         // an empty body: takes one value, leaves nothing

// Type names are not reserved: "number" is a type only after ":"
n:number twice => n n + ;
s:string twice => s s + ;
_        twice => "neither" ;         // the least specific one

// A name repeated in the patterns means the same value (compared with ==)
x x same => true ;
_ _ same => false ;                   // less specific than x x: the order doesn't matter

// Lists
[]              isEmpty => true ;
[_ _...]        isEmpty => false ;
l=[x rest...]   withFirst => l x ;
[x rest:number...] numbersAfter => rest ;   // every item after the first is a number

// Objects: a field is an item whose name is the key
(name age:number)  describe => name " is " + ;
(a=1 rest...)      withoutA => rest ;
(x=p) (x=q)        addX     => p q + ;      // a name as the value renames the field: binds p and q, not x

// Function literals are values: "." applies them
n adder => {x => x n +} ;             // n is put in when adder runs: a closure

// A function literal can have several clauses, and the most specific runs; with no "=>" it takes no inputs
n sign => n {0 => "zero" ; m:number => m 0 < {"negative"} {"positive"} if} . ;
true  then _    if => then . ;
false _    else if => else . ;

main => 5 fact show
        3 twice show "ab" twice show
        [1 2] [1 2] same show 1 2 same show
        [1 2 3] withFirst show show
        (x=1) (x=2) addX show
        2 5 adder . show
        5 3 {a b => b a} . show show
        0 4 - sign show ;
