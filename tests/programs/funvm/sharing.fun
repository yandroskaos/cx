// Value semantics: an update never shows through another reference. The C VM updates in place when nothing else
// can see a value, so each case here keeps a second reference to a value and then updates it.

[1 2 3] l0 => ;
twice => [1 2 3] dup 0 9 set ;                          // dup: both copies are seen
l both => l 0 9 set  l ;                                 // l read twice: the first read shares it
l keep => [l]  l 0 9 set ;                               // l inside a list, then updated
l later => {l} l 0 9 set  swap . ;                       // a closure holds l
l=[x xs...] view => l 0 9 set  xs ;                      // xs is a view of l's items
a=b alias => a 0 9 set  b ;                              // one value, two names
l moved => l 0 9 set  1 8 set ;                        // the last read moves it: in place, twice
o same => (o... x= 9)  o ;                                 // the spread object is also kept
o fresh => (o... x= 9 y= 8) ;                              // the last read: built on o itself
o inner => [o]  (o... x= 9)  swap ;                        // o inside a list, then rebuilt
n count => [0 0 0] n count2 ;
[a b c] 0 count2 => [a b c] ;
l n count2 => l  n 3 %  l n 3 % get 1 +  set  n 1 - count2 ;   // l read twice, then the update moves it

main =>
    twice show show
    [1 2 3] both show show
    [1 2 3] keep show show
    [1 2 3] later show show
    [1 2 3] view show show
    [1 2 3] alias show show
    [1 2 3] moved show
    (x=1) same show show
    (x=1 z=0) fresh show
    (x=1) inner show show
    10 count show ;
