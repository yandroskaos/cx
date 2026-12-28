// SKETCH: where types go. The same functions under three options.
// UPDATE: refined in 5-functions.fun. Options B and C merge there: a function is a name, one optional type and a
// set of clauses; the whole-function type is written on 'name ('fact : ...), and a head can type what the call
// leaves (n fact:number).
// Types: number string boolean list object function any, [t...], [t u], (k:t), {S => T}, <u t> (several values), <>
// lowercase names in a type are single values (a, b), capitalized ones are parts of the stack (S, T).

// ---------------------------------------------------------------
// A) One type per function: a declaration is the item "name : type"
// ---------------------------------------------------------------
'fact : {number => number} ;
0 fact => 1 ;
n fact => n 1 - fact n * ;

'map : {[a...] {a => b} => [b...]} ;
[]        _  map => [] ;
[x xs...] fn map => [x fn .  xs fn map...] ;

// The type of "." itself, and of dip: rows say "whatever is below is left alone"
'apply : {S {S => T} => T} ;
'dip   : {S x {S => T} => T x} ;
f apply => f . ;
x f dip => f . x ;

// ---------------------------------------------------------------
// B) A type per definition: the definition that runs brings its own type
//    (your idea: map over different containers, each with its own type)
// ---------------------------------------------------------------
[]          _  map => [] ;                       : {[] {S => T} => []}
[x xs...]   fn map => [x fn .  xs fn map...] ;   : {[a...] {a => b} => [b...]}
g:{a => b}  fn map => {x => x g . fn .} ;        : {{a => b} {b => c} => {a => c}}   // mapping over a function composes
()          _  map => () ;                       : {() {S => T} => ()}
(value)     fn map => (value= value fn .) ;      : {(value:a) {a => b} => (value:b)} // an object builder, see 4-list-builder.fun

// The same, with the types inline: the patterns already say the inputs, so only the result is new
[x:a xs:a...] fn:{a => b} map:[b...] => [x fn .  xs fn map...] ;

// ---------------------------------------------------------------
// C) Everything is an item, name:type=value, and a definition is a function literal with a name
// ---------------------------------------------------------------
'fact : {number => number} = {0 => 1 ; n => n 1 - fact n *} ;

'map = {[] _ => [] ; [x xs...] fn => [x fn .  xs fn map...]} ;

'swap = {a b => b a} ;
'dup  = {x => x x} ;

// Read as values, B and C are the same thing: a function is a set of clauses, and each clause can carry its type.
// C just writes it the way every other value is written.
