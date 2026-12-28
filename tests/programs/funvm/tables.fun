// get, set, has, keys and remove, on lists (indices) and objects (string keys)

[] o fill => o ;
[[k v] kvs...] o fill => kvs  o k v set  fill ;            // keys known only at runtime
[] o sum => 0 ;
[k ks...] o sum => o k get  ks o sum  + ;

main =>
    [10 20 30] 1 get show
    [10 20 30] 3 get show
    [10 20 30] 1.5 get show
    [10 20 30] 2 99 set show
    [10 20 30] 0 has show
    [10 20 30] -1 has show
    (x=1 y=2) "y" get show
    (x=1 y=2) "z" get show
    (x=1 y=2) "never seen before" get show
    (x=#none) "x" get show
    (x=#none) "x" has show
    (x=#none) "y" has show
    (#point x=1 y=2) "x" 9 set show
    (x=1 y=2) "z" 3 set show
    (x=1) "x" 2 set "x" 3 set show
    () "k" 1 set show
    (z=3 x=1 y=2) keys show
    (z=3 x=1 y=2) (x=1 y=2 z=3) ==  show
    (z=3 x=1 y=2) keys  (x=1 y=2 z=3) keys  ==  show
    (#p z=3 x=1 y=2) sort show
    (z=3 x=1 y=2) dup sort  ==  show
    (z=3 x=1 y=2) sort toString  (y=2 z=3 x=1) sort toString  ==  show
    (z=3 x=1) unsorted
    () keys show
    (#p x=1 y=2 z=3) "y" remove show
    (x=1) "w" remove show
    (x=1 y=2) kept
    [["a" 1] ["b" 2] ["c" 3]] () fill  dup show
    dup keys swap sum show ;

o unsorted => o sort show  o show ;                      // o still seen: sort copies it

o kept => o "x" remove show  o "y" 5 set show  o show ;     // o is still seen: each update copies it
