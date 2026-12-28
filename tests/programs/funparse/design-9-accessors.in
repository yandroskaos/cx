// ---------------------------------------------------------------
// Accessors: reading and writing fields
// ---------------------------------------------------------------

// Object patterns are closed, as list patterns are: [x] matches a list with exactly one item,
// and (x) an object with exactly one key, x. "..." says "and possibly more", everywhere.
(x)       onlyX    => x ;       // matches (x=1), not (x=1 y=2)
(x _...)  anyX     => x ;       // matches any object with an x
(x rest...) dropX  => (rest...) ;

// Getter: a pattern that takes x and lets the other keys go
(x _...) getX => x ;

// .x is the built-in shorthand for that getter: {(x:a _...) => a}
p norm2 => p .x p .x *  p .y p .y * + ;
p getPosX => p .pos .x ;                // nested

// '.x is the accessor as a function value, as 'f is for any function
points xs => points '.x map ;           // every point's x

// Setter: spread the object and write x. Written keys always win, so this replaces x,
// or adds it if the object had none. It needs no shorthand.
o v setX => (o...  x= v) ;

// An update: apply a function to x
o fn updateX => (o...  x= o .x fn .) ;

// Merging two objects, keeping p's x (between spreads, the later one wins)
p q mergeKeepX => (p... q...  x= p .x) ;

// ---------------------------------------------------------------
// Types: r... in an object type stands for "the other keys, whatever they are"
// ---------------------------------------------------------------
(x:a _...) getXTyped:a => x ;

'setX : {(x:a r...) a => (x:a r...)} ;     // keeps the type of x
'setX : {(x:a r...) b => (x:b r...)} ;     // or lets it change
'setX : {(r...) b => (x:b r...)} ;         // or the most general: adds x if it's missing
// The last one reuses the builder rule in types: if r has an x already, the written x:b wins.

// ---------------------------------------------------------------
// Nested: the x of p's pos
// ---------------------------------------------------------------
(pos=(x _...) _...) getPosX2 => x ;               // a pattern, all the way down
p v setPosX => (p...  pos= (p .pos...  x= v)) ;   // a setter rebuilds each level

// "p .pos..." spreads a computed object. As in list builders ("xs reverse..."), code before the first key
// can leave objects, and "..." spreads them. After a key, that code would belong to the key's field, so:
//   - name... can go anywhere
//   - a computed spread goes before the keys (written keys win anyway, so the order doesn't change the result)

// ---------------------------------------------------------------
// Keys known only at runtime: no syntax, library functions
// ---------------------------------------------------------------
o k dynamicGet => o k get ;          // o "x" get
o k v dynamicSet => o k v set ;      // o "x" 1 set

// Notes:
//   - .x is a token: "." stuck to a name, like 'f, #tag and xs... . With a space, ". x" is still apply, then x.
//   - Specificity: closed patterns make (x) and (x y) disjoint; (x r...) against (x y r...) works as
//     [x xs...] against [x y xs...]: the one that names more is more specific.
