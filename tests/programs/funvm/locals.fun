// -> binds values from the stack to patterns, for the rest of the body (or of the bracket it's in)

l n count2 => n 3 % -> i   l i get 1 + -> v   l i v set ;
point => (x=3 y=4) ;
xs firstTwo => xs -> [a b _...]  [b a] ;
three => 1 2 3 -> <a b c>  [c b a] ;                     // several values: the last pattern is the top
f twice => f -> 'g  {g g} ;                              // a function bound as a verb: g calls it
n check => n -> m:number  m 1 + ;
nested => 10 -> x  {1 -> y  x y +} . ;                   // a literal sees the names bound before it
inner => [1 -> x  x x] -> l  l ;                         // x ends with the bracket
o swapXY => o -> (x y rest...)  (rest...  x= y  y= x) ;
shared => [1 2 3] -> l  l 0 9 set  l ;                   // value semantics: l is still [1 2 3]

main =>
    [0 0 0] 4 count2 show
    point -> p   p .x p .x *  p .y p .y *  + show
    [1 2 3 4] firstTwo show
    three show
    5 {1 +} twice . show
    41 check show
    nested show
    inner show
    (x=1 y=2 z=3) swapXY show
    shared show show
    "a" "b" -> <s t>  t s + show ;
