// A list of numbers is never looked inside by a collection, so a list that set fills in place with a string, a
// list and an object must be from then on. This matters in a stress build (-DHEAP_MINIMUM=1, a collection at
// every allocation): if the list still counted as plain numbers, what set put in would be freed and reused.

l fill => l  0 "t" "wo" + set  1 [9 8] set  2 (x=[7]) set ;
[] churn => ;
[_ xs...] churn => [0] (y=1) "a" "b" + drop3  xs churn ;
x y z drop3 => ;

main =>
    [1 2 3] fill
    0 50 range churn
    show ;
