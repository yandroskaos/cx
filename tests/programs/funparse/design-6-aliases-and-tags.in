// SKETCH: type aliases, unions, generics, and tags (nominal-ness that lives in the values)

// ---------------------------------------------------------------
// Aliases: the founding item, with "type" as the type of types
// ---------------------------------------------------------------
// name:type = T ;   names a type. No keyword: "type" is just a type name.
// The name lives only where types live (after ":"), so a function with the same name doesn't collide.
// Aliases are structural: celsius and number are the same type.
// ("point : (x:number y:number) ;" would mean something else: a function point, with no inputs, leaving an object.)

point:type   = (x:number y:number) ;
celsius:type = number ;

p:point=(x y) norm2 => x x * y y * + ;   // the whole founding item: named p, of type point, taken apart

// ---------------------------------------------------------------
// Unions: | means alternatives (its only meaning: clauses in a literal are separated by ;)
// ---------------------------------------------------------------
id:type = number | string ;
x:number|string describe => x show ;

// ---------------------------------------------------------------
// Generics: an alias that takes types. Its inputs are a group of types, which is what < > means
// ---------------------------------------------------------------
pair<a b>:type = [a b] ;
// [t...] stays the built-in way to write a list of t

// ---------------------------------------------------------------
// Tags: names as values, written #name
// ---------------------------------------------------------------
// A tag is a literal like 5 or "hi": equal only to itself, printed as written.
// Removing every type leaves the tags in the values, so the founding principle holds.

// Enums are just tags
color:type = #red | #green | #blue ;
#red   hex => "ff0000" ;
#green hex => "00ff00" ;
#blue  hex => "0000ff" ;

// Tagged objects: a tag as the first item. Same fields, different tags: different types (nominal)
circle:type = (#circle r:number) ;
square:type = (#square side:number) ;
shape:type  = circle | square ;

(#circle r)    area => r r * 3 * ;
(#square side) area => side side * ;

// ADTs, from pieces we already have
maybe<t>:type = #none | (#some value:t) ;
tree<t>:type  = #leaf | (#node v:t l:tree<t> r:tree<t>) ;

#none         _  mapMaybe => #none ;
(#some value) fn mapMaybe => (#some value= value fn .) ;

#leaf         _  mapTree => #leaf ;
(#node v l r) fn mapTree => (#node v= v fn .  l= l fn mapTree  r= r fn mapTree) ;

// Wrapping a plain value to tell it apart takes an object, as newtype does in Haskell
(#celsius deg) toFahrenheit => (#fahrenheit deg= deg 9 * 5 / 32 +) ;

main => #red hex show
        (#circle r=2) area show (#square side=3) area show
        (#some value=4) {x => x 1 +} mapMaybe show
        (#celsius deg=100) toFahrenheit show ;

// ---------------------------------------------------------------
// Exhaustiveness: the clauses must cover every alternative of the signature's inputs
// ---------------------------------------------------------------
// When a function has a signature, the checker verifies before running that its clauses cover every value
// the signature accepts; a value no clause matches is an error, at the signature.
// Without a signature nothing is checked: untyped code is never rejected for lacking types.
//
// What counts as covered:
//   - a union is covered when each alternative is: #none | (#some value:t) needs both a #none and a #some clause
//   - boolean is true | false
//   - a list is covered by [] and [_ _...] (or by a name, or [rest...])
//   - a name, _, or the type itself covers everything of that type
//   - number and string have no finite list of values: literals like 0 need a name or _ to complete them
//   - with several inputs, every combination must be covered

'mapMaybe : {maybe<a> {a => b} => maybe<b>} ;      // covered: #none and (#some value)

'unwrap : {maybe<a> => a} ;
(#some value) unwrap => value ;                     // error: no clause of unwrap takes #none

'fact : {number => number} ;
0 fact => 1 ;                                       // error: only 0 is covered: numbers need a name or _
// n fact => n 1 - fact n * ;                       // with this clause, fact is covered

'warmth : {color => string} ;
#red   warmth => "warm" ;
_      warmth => "cold" ;                         // covered: _ takes #green and #blue

// ---------------------------------------------------------------
// How deep a type matcher goes at runtime
// ---------------------------------------------------------------
// A type matcher checks everything whose size is bounded by the type, but doesn't iterate over repetitions:
//   c:circle         an object, whose first item is #circle, with a number r
//   xs:[number...]   a list (its items are checked only before running)
// The cost depends on the size of the type, never on the size of the data.
// So xs:[number...] f and xs:[string...] f stay ambiguous: the difference is inside a repetition.
// To choose by every item, use a value pattern: xs=[:number...].

// ---------------------------------------------------------------
// Not covered by tags
// ---------------------------------------------------------------
// Generative uniqueness: two modules using #circle share the tag. With modules, tags could be qualified.
