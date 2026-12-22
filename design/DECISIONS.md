# Decisions

What both of us agreed, with the reason and the date. Proposals live in SKETCH.md (or below, under Open) until
they're agreed.

## Decided

- **2026-12-22: Cx is a second syntax for C that compiles to C**, in the spirit of cpp2. Why: C covers a mutable
  machine and a smaller C isn't the point; what's worth changing is its defaults (simpler, better, safer), and
  compiling to C keeps every platform, compiler and library C has.
- **2026-12-22: the name is Cx**, and it's designed by both of us together (neither leads alone).
- **2026-12-22: a private repository, `yandroskaos/cx`**, set up like Pith's (design notes, then the code).

## Open

- Everything in SKETCH.md: syntax, const by default, initialization, slices, non-null pointers, sum types,
  generics, modules, defer, conversions, uniform calls.
- The first milestone.
- Interop details: declaring C functions in Cx by hand, or reading C headers.
