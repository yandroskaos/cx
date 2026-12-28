// range comes from the prelude, made in one step
[] s sum => s ;
[x xs...] s sum => xs  x s +  sum ;
main =>
    0 5 range show
    3 3 range show
    5 2 range show
    -2 1 range show
    0.5 3 range show
    0 1000000 range 0 sum show ;
