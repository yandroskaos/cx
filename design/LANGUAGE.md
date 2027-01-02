# The Cx language

What Cx is, as of the version in progress (0.0.2), stated as rules, without their history: the reasons and the dates
are in `DECISIONS.md`. Written section by section as 0.0.2 revisits each part of the language; the sections not
written yet are still as `DECISIONS.md` has them.

## 1. Lexical

**Source text.** A source file is UTF-8. Outside string literals and comments only ASCII is allowed, so names are
ASCII. Columns in messages count characters.

**Comments** are `//` to the end of the line. There's no `/* */`.

**Names** are letters, digits and `_`, not starting with a digit. In C, a name starting with `cx_` (the prefix of
generated names), or one C reserves (`int`, `NULL`...), gets a `_` after it.

**Keywords** (27): `as break catch continue defer else enum errdefer extern false fn for if is let loop match null
pub return struct true try unsafe var while`.

**Contextual keywords** are names everywhere but where they're expected:

| Word | A keyword | Elsewhere |
|---|---|---|
| `type` | starting a declaration, followed by a name: `type Node = ...` | `node.type`, `let type = 1` |
| `closure` | where a type is expected, followed by `(`: `closure(i64)` | a name |
| `reversed` | after a `for`'s range: `for i in 0..n reversed` | a name |
| `export` | before `fn`: `export fn checksum(...)` | a name |
| `new` | before a name, a `[` or a literal: `new Box { ... }`, `new [n]T` | `let new = ...` |
| `use` | starting a declaration, before a name: `use lexer;` | a name |
| `in` | after a `for`'s names: `for word in words` | `stream.in` |
| `fails` | after a result's type: `-> i64 fails ParseError` | `fails += 1` |
| `error` | where a type is expected, followed by `{`: `error { empty }` | `catch error { ... }` |

**Reserved names.** The built-in types (`i8` to `i64`, `u8` to `u64`, `isize`, `usize`, `f32`, `f64`, `bool`, `void`,
`never`, `c_char` and C's other types) can't be declared. The built-in functions (`free resize replace copy equal leak
slice from_c_string unchecked adopt`) can't name a function; a local, a parameter, a field or a type may take their
names, and a call to a local or a parameter so named calls it, not the built-in.

**Integer literals** are decimal, hexadecimal (`0x1F`) or binary (`0b101`). There's no octal: a decimal number can't
start with `0` (`012` is an error, as C would read it as ten). `_` separates digits, only between two of them:
`9_223_372_036_854_775_807`, `0xFFFF_FFFF`. A literal takes no suffix: it's untyped until it's used, and `as` converts.
Its value must fit in 128 bits.

**Float literals** have a fraction (`1.5`, with a digit after the dot, so `0..n` is a range) or an exponent (`1e21`,
`2.5e-3`), or both; `_` separates their digits too.

**Character literals** are one ASCII character or one escape between single quotes, an untyped integer: `'a'`,
`'\n'`, `'\u{E9}'`. `'é'` is an error (its value isn't the bytes `"é"` holds).

**String literals** are their UTF-8 bytes between double quotes, stored statically with a zero after them. Escapes:
`\n \t \r \\ \" \' \0`, `\xFF` (a byte), `\u{1F600}` (a code point, written as its UTF-8 bytes). There are no octal
escapes, and `\0` can't be followed by a digit. Adjacent literals aren't joined.

**Multi-line text** is a run of lines each starting with `\\`: each line gives what follows its `\\`, raw (no escapes),
and the lines are joined with `\n`. What's before the `\\` is the code's indentation, not the text's.

```
let usage =
    \\usage: fun FILE
    \\  runs FILE's main
    ;
```

**Operators and punctuation:** `+ - * / %`, the wrapping `+% -% *%`, `& | ^ ~ << >>`, `&& || !`, `== != < <= > >=`,
`=` and the compound assignments (`+= -= *= /= %= &= |= ^= <<= >>=`), `->`, `.`, `..` (a range), `...` (C's variadic
arguments), `,`, `;`, `:`, `?`, `@`, and the brackets `( ) { } [ ]`.

## 2. Declarations

**Variables.** Every declaration starts with `let` (immutable) or `var` (mutable), and gives a value: every
variable starts initialized. The type can be left out when the value gives it.

```
let name = "cx";               // [*]u8
let count: usize = 0;          // the type written
var total: i64 = 0;            // mutable
var line = read_line(file);    // the type comes from read_line
```

A `var` whose type would come only from a literal must say it: `var count = 0` is an error (is it a `usize`
counter, or a signed balance?); `let limit = 10` isn't. Parameters, results and fields always give their types.

**Mutability belongs to places**: variables, and what pointers point to. A `let` can't be assigned; a `var` can. A
field has no mutability of its own: it's part of the variable that holds its struct. It's shallow, as C's `const`: a
`let` holding a `^Node` can still write the `Node`. A parameter is a `let` unless it's declared `var`
(`fn push(var cursor: ^*Node, ...)`); `let` isn't written on it.

**Constants.** A `let` whose value is a constant expression of numbers or `bool`s is a constant:

- without a type (`let limit = 10;`), it's untyped, as a literal is: it takes its type where it's used, and must fit
  it. It has no address.
- with a type (`let size: usize = 64;`), it has that type, and it's a variable too: `&size` works.

Either can size an array (`[size]u8`) and be a case of `match`. A string constant (`let greeting = "hello";`) is
untyped too: a `[*]u8` or a `*c_char` where it's used.

**Globals** are `let` or `var` at the top of a module, and start from constant values (what C allows for statics);
what needs computing goes at the start of `main`. `pub` shares one with other modules.

**Names and scopes.** A name is visible from its declaration to the end of its block. A local can't take the name of
another local or parameter that's visible (no shadowing among locals), but it may take the name of a global or a
function of its module, as in C: inside its scope, the name is the local's. Globals and functions of a module have
different names, and none can take a built-in type's name; a function can't take a built-in function's.

**In C.** `let x: i32 = v` is `int32_t const x = v`; `var` leaves out the `const`. A global constant is a `#define` named
in capitals, after its module's path outside the root (`#define LIMIT 10`, `#define LEXER_MAX_TOKENS ((size_t)4096)`);
a Cx name that is one gets a `_` in C, and so does a constant's name that may be one of C's own (`INT64_MAX_`). A
typed constant whose address is taken has storage too (`static int32_t const scale = SCALE;`). Local constants are
written as their values where they're used.
