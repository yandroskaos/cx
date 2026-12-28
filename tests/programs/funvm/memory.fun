// Lots of garbage, with values that must survive the collections in between

0 _ churn => "churned" ;
n k churn => [n n n] drop  (a= n b= [n]) drop  {x => x n +} drop  n 1 - k churn ;

n n range => [] ;
a b range => [a  a 1 + b range...] ;

[]        s sum => s ;
[x xs...] s sum => xs  x s +  sum ;

n adder => {x => x n +} ;

main =>
    10 adder  (kept= [1 2 3] name= "kept")  [4 5 6]       // alive across the collections below
    500000 0 churn show
    show show                                             // the list and the object, intact
    5 swap . show                                         // the closure still adds 10
    0 20000 range  dup [] == show  0 sum show ;          // a long list, and views of it ([x xs...])
