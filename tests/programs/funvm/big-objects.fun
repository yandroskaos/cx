// Objects past 8 keys get a hash index; they must behave exactly like small ones

n n range => [] ;
a b range => [a  a 1 + b range...] ;
[] o fill => o ;
[i is...] o fill => is  o  "k" i toString +  i set  fill ;
[] o sum => 0 ;
[k ks...] o sum => o k get  ks o sum  + ;
[] o drain => o ;
[i is...] o drain => is  o  "k" i toString +  remove  drain ;
o kept => (o... k3= #three)  o ;                               // o still seen: the builder copies it
(k0 k1 rest...) split => rest ;

main =>
    0 12 range () fill  dup show
    dup keys show
    dup "k11" get show
    dup "k12" get show
    dup "k5" has show
    dup sort  dup show  "k10" get show                          // the index follows the fields
    dup "k5" 50 set "k5" get show
    dup kept  "k3" get show  "k3" get show
    dup split show
    dup (k0=0 k1=1 k2=2 k3=3 k4=4 k5=5 k6=6 k7=7 k8=8 k9=9 k10=10 k11=11) == show
    dup  0 9 range swap drain  show                            // back under the threshold
    (#big  0 12 range () fill...  k4= #four  x= 2) show       // spread into a builder, written keys win
    0 2000 range () fill  dup keys swap sum show ;
