// A literal keeps the Env around it only when it uses a name bound there, its nested literals included.
// Either way it must behave the same: these check the cases the analysis has to get right.

n adder => {x => x n +} ;                          // uses n
n deferred => {{n}} ;                              // only the inner literal uses n: the outer one keeps it too
n twice => {x => x {y => y n +} . n +} ;           // n, through a literal inside a clause of a literal
_ constant => {"same"} ;                           // nothing from around it
n countdown => n {0 => "done" ; k => k 1 - rec} . ;    // rec is always the literal's own
'f n apply2 => n f f ;                             // a verb bound by a pattern, used by name
n branch => n 0 > {"positive"} {n show "not positive"} if ;    // one branch captures, one doesn't

main =>
    5 10 adder . show
    7 deferred . . show
    1 2 twice . show
    0 constant . show
    3 countdown show
    {x => x 1 +} 5 apply2 show
    3 branch show
    -2 branch show ;
