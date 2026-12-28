// Clauses, specificity, builders, verbs in patterns, closures and tail calls

0 fact => 1 ;
n fact => n 1 - fact n * ;

[]        _   map => [] ;
[x xs...] 'fn map => [x fn  xs 'fn map...] ;     // a local verb

[]        _  mapN => [] ;
[x xs...] fn mapN => [x fn .  xs fn mapN...] ;   // a noun, called with .

n n range => [] ;                                // the same name twice: equality
a b range => [a  a 1 + b range...] ;

[]        _ sum => 0 ;
[x xs...] s sum => x  xs s sum  + ;

n adder => {x => x n +} ;                         // a closure

0 count => "counted down" ;
n count => n 1 - count ;                          // a tail call: constant space

main =>
    5 fact show
    [1 2 3] {x => x x *} map show
    [1 2 3] {10 *} mapN show
    0 5 range show
    [1 2 3 4] 0 sum show
    3 adder  4 swap . show
    [1 2 3] 'show map drop
    1000000 count show
    5 {0 => 1 ; n => n 1 - rec n *} . show
    3 4 < {"less"} {"not less"} if show
    [1 [2 3]] [1 [2 3]] == show
    "ab" "cd" + show
    [10 20 30] 1 get show
    [10 20 30] 3 get show
    [10 20 30] -1 get show
    [10 20 30] 1 99 set show ;
