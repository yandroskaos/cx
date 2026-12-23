// The prelude: the built-in verbs, declared in Fun.
// Native clauses point at C functions in vm.c; their signatures say how many inputs they take.

'+  : {_ _ => _}             = (#native lib="core" name="add") ;
'-  : {number number => number} = (#native lib="core" name="sub") ;
'*  : {number number => number} = (#native lib="core" name="mul") ;
'/  : {number number => number} = (#native lib="core" name="div") ;
'%  : {number number => number} = (#native lib="core" name="mod") ;
'<  : {_ _ => boolean}       = (#native lib="core" name="lt") ;
'>  : {_ _ => boolean}       = (#native lib="core" name="gt") ;
'<= : {_ _ => boolean}       = (#native lib="core" name="le") ;
'>= : {_ _ => boolean}       = (#native lib="core" name="ge") ;
'== : {_ _ => boolean}       = (#native lib="core" name="eq") ;
'!= : {_ _ => boolean}       = (#native lib="core" name="ne") ;

'show     : {_ => <>}                  = (#native lib="io" name="show") ;
'read     : {=> string | #eof}         = (#native lib="io" name="readLine") ;
'toNumber : {string => number | #none} = (#native lib="core" name="toNumber") ;
'toString : {_ => string}              = (#native lib="core" name="toString") ;

// Tables: a list maps indices, from 0, to values, and an object maps strings to values, so one verb serves both.
// Lists are arrays at runtime, so these take one step; in Fun, get on lists would be:
//   []        _ get => #none ;
//   [x _...]  0 get => x ;
//   [_ xs...] i get => xs i 1 - get ;
// An update is in place when nothing else can see the list or object, and a copy otherwise.
'get    : {_ _ => _}           = (#native lib="core" name="get") ;      // l i get, o k get: the value, or #none
'set    : {_ _ _ => _}         = (#native lib="core" name="set") ;      // l i v set: i must be in l; o k v set adds or replaces k
'has    : {_ _ => boolean}     = (#native lib="core" name="has") ;      // l i has, o k has
'keys   : {_ => [string...]}   = (#native lib="core" name="keys") ;     // o keys: sorted, so equal objects give equal lists
'remove : {_ string => _}      = (#native lib="core" name="remove") ;   // o k remove: o without k
'sort   : {_ => _}             = (#native lib="core" name="sort") ;     // o sort: o shown with its keys sorted

// a b range: the numbers from a, by 1, while below b. In Fun it would be
//   n n range => [] ;
//   a b range => [a  a 1 + b range...] ;
// but each step copies the rest, so the native clause makes the list in one step.
'range : {number number => [number...]} = (#native lib="core" name="range") ;

// Written in Fun
true  then _    if => then . ;
false _    else if => else . ;

true  not => false ;
false not => true ;

x drop:<> => ;
x dup:<x x> => x x ;
a b swap:<b a> => b a ;
