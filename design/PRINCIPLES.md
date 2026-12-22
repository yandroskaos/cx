# Principles

Cx keeps C's model (a mutable machine: manual memory, pointers, structs, no hidden work) and changes its defaults,
so that the safe way to write something is also the short way. It compiles to C, as cpp2 compiles to C++.

1. **Every feature lowers to obvious C.** Reading a Cx program, you can predict the C it becomes. No runtime, no
   hidden allocation, no garbage collector. If a feature can't be explained by the C it produces, it's wrong.
2. **Exact interop with C, both ways.** Cx calls any C function, and the C it produces can be called from plain C,
   with a header. A C project can move to Cx one file at a time.
3. **Safe by default, unsafe on request.** Checks are on unless the code says `unsafe`. They're cheap ones: bounds,
   null, initialization, conversions, overflow in debug builds. No lifetime analysis.
4. **The same semantics as C.** Cx removes ways to get things wrong; it doesn't add a new model of computation.
   What it doesn't change, it leaves as C has it.
5. **Readable output.** The generated C is meant to be read and debugged: names kept, structure kept, comments
   pointing back to the Cx source.
