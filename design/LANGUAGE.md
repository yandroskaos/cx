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
| `reversed` | after a `for`'s range: `for i in 0..<n reversed` | a name |
| `export` | before `fn`: `export fn checksum(...)` | a name |
| `new` | before a name, a `[` or a literal: `new Box { ... }`, `new [n]T` | `let new = ...` |
| `use` | starting a declaration, before a name: `use lexer;` | a name |
| `in` | after a `for`'s names: `for word in words` | `stream.in` |
| `fails` | after a result's type: `-> i64 fails ParseError` | `fails += 1` |
| `error` | where a type is expected, followed by `{`: `error { empty }` | `catch error { ... }` |

**Reserved names.** The built-in types (`i8` to `i64`, `u8` to `u64`, `isize`, `usize`, `f32`, `f64`, `bool`, `void`,
`never`, `c_char` and C's other types) can't be declared. The built-in functions (`free resize replace copy leak slice
from_c_string unchecked adopt`) can't name a function; a local, a parameter, a field or a type may take their
names, and a call to a local or a parameter so named calls it, not the built-in.

**Integer literals** are decimal, hexadecimal (`0x1F`) or binary (`0b101`). There's no octal: a decimal number can't
start with `0` (`012` is an error, as C would read it as ten). `_` separates digits, only between two of them:
`9_223_372_036_854_775_807`, `0xFFFF_FFFF`. A literal takes no suffix: it's untyped until it's used, and `as` converts.
Its value must fit in 128 bits.

**Float literals** have a fraction (`1.5`, with a digit after the dot, so `0..<n` is a range) or an exponent (`1e21`,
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
`=` and the compound assignments (`+= -= *= /= %= &= |= ^= <<= >>=`), `->`, `.`, `..<` and `..=` (ranges), `..` (an open end, zeros), `...` (C's variadic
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

## 3. Simple types and conversions

**Types.**

| Cx | C | |
|---|---|---|
| `i8` `i16` `i32` `i64` | `int8_t` ... `int64_t` | signed integers |
| `u8` `u16` `u32` `u64` | `uint8_t` ... `uint64_t` | unsigned integers; a byte is a `u8` (there's no `char`) |
| `isize` `usize` | `ptrdiff_t` `size_t` | the machine's word: 32 or 64 bits |
| `f32` `f64` | `float` `double` | |
| `bool` | `bool` | `true`, `false` |
| `void` | `void` | only behind a pointer (`*void`); a function that returns nothing has no `-> T` |
| `c_int`, `c_char`, `c_long`... | `int`, `char`, `long`... | C's own types, for declaring C functions |

**Literals are untyped** until their use gives them a type, and must fit it. An integer can become a float; a number
with a fraction never becomes an integer. With nothing to go by, an integer is an `isize` and a number with a fraction
an `f64`; a range whose ends are both untyped counts in `usize` (`for i in 0..<n`), or in `isize` if its start is
negative.

**Conversions on their own.** A number converts without `as` only where every value fits, on every platform:

- an integer to a bigger one of the same sign (`i8` to `i32`, `u16` to `u64`, `i32` to `isize`, `usize` to `u64`);
- an unsigned integer to a bigger signed one (`u8` to `i16`, `u32` to `i64`);
- `f32` to `f64`;
- a constant to any number type its value fits (`let count: i32 = 5;` is a `u64` where one is expected).

`isize`, `usize` and `c_long` count as anything from 32 to 64 bits, so `u32` doesn't go to `isize` on its own, nor
`usize` to `u32`; `c_char`, whose sign depends on the compiler, goes nowhere on its own. This holds wherever a value is
expected and between the operands of arithmetic and comparisons, where the narrower takes the wider's type.

**`as` converts the rest, checked**: `x as u8` stops the program if `x` doesn't fit, and an `as` of a constant is
checked when compiling. A float becomes an integer truncated toward zero, its range checked. A `bool` becomes 0 or 1;
a number becomes a `bool` only by a comparison (`x != 0`). **`as%` cuts bits on purpose**, between integers, never
checked: `300 as% u8` is 44, `-1 as% u32` is `0xFFFF_FFFF`.

**Arithmetic is checked in every build**: an overflow, a division by zero, or a shift by the type's width or more
stops the program, saying where in the Cx source. `+%`, `-%` and `*%` wrap on purpose (two's complement).

## 4. Expressions and operators

**Precedence**, loosest first (C's, but for `as`):

| Level | Operators |
|---|---|
| 1 | `\|\|` |
| 2 | `&&` |
| 3 | `\|` |
| 4 | `^` |
| 5 | `&` |
| 6 | `==` `!=` `is` |
| 7 | `<` `<=` `>` `>=` |
| 8 | `<<` `>>` |
| 9 | `+` `-` `+%` `-%` |
| 10 | `*` `/` `%` `*%` |
| 11 | `as` `as%` |
| 12 | unary `-` `!` `~` `*` `&` |
| 13 | `.`, `[i]`, `[a..<b]`, calls |

**Parentheses are needed where C's precedence surprises**: between `&&` and `||`; between a bitwise operator
(`& | ^ << >>`) and a comparison (`(flags & mask) == 0`); between a shift and arithmetic (`(a << 1) + 2`); and
between two comparisons, which don't chain (`(a == b) == c`, `(a < b) && (b < c)`). Elsewhere operators group to the
left.

**Arithmetic** (`+ - * / %`) takes two numbers of one type (the narrower widens, see 3). It's checked: an overflow,
a division by zero or `MIN / -1` stops the program. `/` and `%` truncate toward zero, as in C. `-x` on an unsigned
type is an error. `+% -% *%` wrap (two's complement), on integers.

**Bits** (`& | ^ ~ << >>`) take integers. A shift by a negative amount, or by the type's width or more, stops the
program; a signed `<<` that overflows too; an unsigned `<<` drops the bits shifted out. `>>` of a negative number
brings the sign in (`-8 >> 1` is `-4`).

**Logic**: `&&`, `||` (short-circuit) and `!` take `bool`s; there's no truthiness (`if count` is an error).

**Comparisons**: `< <= > >=` on numbers. `== !=` compare values:

- numbers, `bool`s, errors, enums without data, `fn`s: as C does;
- pointers and owners, by address: `@T`, `^T` and `*T` with one another (`owner == view`), and with `null`;
- arrays, item by item; slices (`[*]T`, `[^]T`, `[@]T`), by contents: `word == "quit"` (the same view is
  `a.items == b.items && a.length == b.length`);
- structs, field by field, each by its own `==`.

Enums with data have none (`value is name` tests a case), nor closures, nor structs holding either.

**Assignment** is a statement, not an expression: `=` and `+= -= *= /= %= &= |= ^= <<= >>= +%= -%= *%=`. The target is
evaluated once, first. There's no `++` or `--` (`i += 1`), no comma operator and no `?:` (`if` gives a value, 5).

**Evaluation is left to right**: operands, then arguments, in the order they're written.

## 5. Control flow

**Conditions** are `bool`s, with no parentheses; **braces are always written**. `if` gives a value when its blocks
do (`if x > 0 { 1 } else { -1 }`): a block's value is its last expression, written without `;`. A block can also leave
(`return`, `break`, `continue`, a call that returns `never`). Only the blocks of `if`, `match`, `catch` and
`unsafe` give values; a bare `{ }` is a scope. A function's body returns with `return`.

**Ranges** say whether their end is in: `a..<b` leaves `b` out, `a..=b` takes it, the same in loops, slices and
patterns. A bare `..` is only for what has one end or none: `s[a..]`, `s[..]`, `[..]` and `{ x = 1, .. }` (zeros),
`..Other` in an error set.

**Loops**:

```
for i in 0..<n { }                 // 0 to n - 1
for i in 1..=n reversed { }        // n down to 1
for value in values { }            // each item of a slice or an array, a copy
for i, value in values { }         // with its index, a usize
for ^item in values { *item = 0; } // each item of a [^]T, through a ^T
while node != null { }
loop { }                           // until a break or a return
for row in rows as outer { for cell in row { if cell == 0 { continue outer; } } }
```

A range's index takes its type from the ends (both untyped: `usize`, or `isize` from a negative start). Loop
variables can't be assigned. `a..=b` runs up to `b` even when `b` is its type's last value. `break` and
`continue` take a loop's label, given with `as name` after its head.

**match** takes an enum, an error, an integer or text (a slice of `u8`). Arms are `patterns { block }`, tried in
order, with no fallthrough; several patterns share an arm (`red, green`); `else` takes the rest and comes last.

- On an enum or an error, the patterns are its cases' names, and every case is handled (or `else`). In an arm of
  one case, the matched place is narrowed to it: `value.number` can be read there.
- On an integer, constants and ranges (`'0'..='9'`, `0..<10`), none matched twice, covering every value (or `else`).
- On text, string literals (`"yes", "y"`), none twice, always with an `else`.

`match let name = expression { }` names the value for the arms. `value is name` tests one case.

**Narrowing**: what a condition shows about a place holds where the condition does, until the place may have changed (it's
assigned, its address is taken, or a call may reach it):

- `p != null`: `p` is a `*T` there, not a `?*T`;
- `value is name`: `value.name` can be read;
- `x >= 0` (or `x > 0`, `0 <= x`, or after `if x < 0 { return; }`): the signed `x` converts to any unsigned type its
  positive values fit, `isize` to `usize` (`items[x]`). The index of a range starting at a constant `>= 0` is never
  negative.

It follows `&&`, `||`, `!` and early exits (`if p == null { return; }`).
