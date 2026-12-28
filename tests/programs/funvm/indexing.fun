// Clauses indexed by their literals: the result must be the same as trying every clause

#red    code => 1 ;
#green  code => 2 ;
#blue   code => 3 ;
c       code => 0 ;                       // no literal: tried for every value

// The index picks the input with the most literals (the second here)
x 0 pick => "zero" ;
x 1 pick => "one" ;
0 n pick => "first is zero" ;
x n pick => "other" ;

// A literal inside a structure isn't indexed, and mixed arities aren't indexed at all
[0 _...] head => "starts with zero" ;
_        head => "something" ;

1 two => "one" ;
1 2 two => "one two" ;

// A function literal with clauses: the index lives with its clauses, shared by every closure made from them
n classify => n {0 => "none" ; 1 => "one" ; _ => "many"} . ;

main =>
    #red code show  #blue code show  #purple code show  "red" code show
    5 0 pick show  5 1 pick show  0 7 pick show  5 7 pick show
    [0 1] head show  [1 0] head show
    0 classify show  1 classify show  9 classify show ;
