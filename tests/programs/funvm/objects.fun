// Object builders, spreads, accessors and closed patterns

(x)       kind => "only x" ;
(x y)     kind => "x and y" ;
(x _...)  kind => "x and more" ;
_         kind => "something else" ;

(#circle r)   area => r r * 3 * ;
(#square s)   area => s s * ;

(a rest...) incrementA => (a= a 1 +  rest...) ;

p resetX => (p...  x= 0) ;

main =>
    (x= 1 y= 2) show
    (x= 1) kind show
    (x= 1 y= 2) kind show
    (x= 1 y= 2 z= 3) kind show
    5 kind show
    (#circle r= 2) area show
    (#square s= 3) area show
    (a= 1 b= 2) incrementA show
    (x= 5 y= 6) resetX show
    (x= 1 y= 1)  (y= 2 z= 2)  {p q => (p... q...)} . show       // the later spread wins
    (x= 1 y= 1)  (x= 2)  {p q => (p... q...  x= p .x)} . show   // written keys win
    (pos= (x= 1 y= 2)) .pos .y show
    [(x= 1) (x= 2) (x= 3)] '.x map show
    (pos= (x= 1 y= 2))  9  {p v => (p...  pos= (p .pos...  x= v))} . show
    (#vec x= 1 y= 2) show ;

[]        _   map => [] ;
[x xs...] 'fn map => [x fn  xs 'fn map...] ;
