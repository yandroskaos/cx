// Numbers print as JavaScript prints them: the fewest digits that read back as the same number
// (fixed notation from 1e-7 up to 1e21, exponents outside). Fun has no exponent literals, so big and tiny build them.

1 _ big => 10 ;
n k big => n 1 - k big 10 * ;
1 _ tiny => 0.1 ;
n k tiny => n 1 - k tiny 10 / ;

main =>
    0.1 0.2 + show   1 3 / show   2 3 / show   100 show   -0.5 show   0.1 3 * show
    123.456 show   -123.456 show   1 7 / show   9007199254740993 show   1 0 / show   -1 0 / show   0 0 / show
    20 0 big show   21 0 big show   22 0 big show   30 0 big 7 * show   300 0 big show   309 0 big show
    5 0 tiny show   6 0 tiny show   7 0 tiny show   20 0 tiny 3 * show   320 0 tiny show   330 0 tiny show
    123456789 1000 * 1000 * 1000 * 1000 * show   2 3 / 1000 * 1000 * 1000 * 1000 * 1000 * 1000 * 1000 * show
    0 1 - 0 / show   0 -1 * show   1 3 / 0 1 - * 0.000001 * show ;
