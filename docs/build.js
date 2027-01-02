// Builds docs/index.html from docs/examples: each example is compiled by ./cx, and the page shows its C as cx
// writes it, and the messages of the ones that don't compile. Run from the repository's root, after make:
//   node docs/build.js
const fs=require('fs');
const {execFileSync}=require('child_process');
const examples='docs/examples/';
// The C cx writes for an example, or the message it stops with
function transpile(name){try{return execFileSync('./cx',['--c',examples+name+'.cx'],{encoding:'utf8',stdio:['ignore','pipe','pipe']});}catch(e){return e.stderr.toString();}}
const generated={};
function transpileFile(path){try{return execFileSync('./cx',['--c',path],{encoding:'utf8',stdio:['ignore','pipe','pipe']});}catch(e){return e.stderr.toString();}}
const message=name=>transpile(name).trim().replace(examples,'');
const esc=s=>s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
const cx=f=>fs.readFileSync(examples+f+'.cx','utf8').replace(/\r/g,'').trimEnd();
// The C of a function (from its definition to its closing brace), or of a declaration block
function cfun(file,head){const s=(generated[file]=generated[file]||transpile(file)).replace(/\r/g,'');const lines=s.split('\n');let out=[];
 for(let i=0;i<lines.length;i++){ if(lines[i].startsWith(head)&&!lines[i].trimEnd().endsWith(';')){ let j=i; while(lines[j]!=='}')j++; out=lines.slice(i,j+1); break; } }
 if(out.length===0) throw new Error(head+' in '+file); return out.join('\n');}
function cblock(file,head){const s=(generated[file]=generated[file]||transpile(file)).replace(/\r/g,'');const lines=s.split('\n');
 for(let i=0;i<lines.length;i++){ if(lines[i]===head){ let j=i; while(lines[j]!=='};'&&lines[j]!=='}')j++; return lines.slice(i,j+1).join('\n'); } } throw new Error(head);}
const pair=(title,text,left,right)=>`
<section class="example">
  <h3>${title}</h3>
  ${text}
  <div class="pair">
    <figure><figcaption>Cx</figcaption><pre><code>${esc(left)}</code></pre></figure>
    <figure><figcaption>The C it becomes</figcaption><pre><code>${esc(right)}</code></pre></figure>
  </div>
</section>`;
const errors=['moved','forgotten','ignored','escaping'].map(e=>({src:cx(e),msg:message(e)}));
const style=`<style>
:root { --ink: #1d2126; --muted: #5b6470; --line: #dde1e6; --paper: #ffffff; --code: #f5f7f9; --accent: #1f5fa8; }
@media (prefers-color-scheme: dark) { :root { --ink: #e4e7eb; --muted: #9aa3ad; --line: #2c3238; --paper: #15181b; --code: #1d2125; --accent: #7fb0ea; } }
* { box-sizing: border-box; }
body { margin: 0; background: var(--paper); color: var(--ink); font: 17px/1.6 system-ui, -apple-system, "Segoe UI", sans-serif; }
main { max-width: 1240px; margin: 0 auto; padding: 0 24px 80px; }
header { max-width: 1240px; margin: 0 auto; padding: 64px 24px 24px; }
h1 { font-size: 44px; line-height: 1.1; margin: 0 0 8px; letter-spacing: -0.02em; }
.tagline { font-size: 21px; color: var(--muted); margin: 0 0 24px; max-width: 760px; }
h2 { font-size: 28px; margin: 64px 0 12px; padding-top: 16px; border-top: 1px solid var(--line); }
h3 { font-size: 20px; margin: 40px 0 8px; }
p, li { max-width: 760px; }
a { color: var(--accent); }
code { font: 13px/1.45 ui-monospace, Consolas, Menlo, monospace; font-variant-ligatures: none; }
p code, li code, td code { background: var(--code); padding: 1px 5px; border-radius: 4px; font-size: 15px; }
pre { margin: 0; font-size: 13px; line-height: 1.45; padding: 14px 16px; background: var(--code); border: 1px solid var(--line); border-radius: 8px; overflow-x: auto; }
.pair { display: grid; grid-template-columns: minmax(0, 2fr) minmax(0, 3fr); gap: 16px; align-items: start; }
@media (max-width: 860px) { .pair { grid-template-columns: 1fr; } }
figure { margin: 0; min-width: 0; }
figcaption { font-size: 13px; color: var(--muted); text-transform: uppercase; letter-spacing: 0.06em; margin: 0 0 6px; }
table { border-collapse: collapse; margin: 16px 0; }
th, td { border: 1px solid var(--line); padding: 8px 14px; text-align: left; }
th { background: var(--code); font-weight: 600; }
.status { font-size: 15px; color: var(--muted); margin: 0 0 32px; }
.errors pre { margin-bottom: 4px; }
.message { font: 14px/1.5 ui-monospace, Consolas, monospace; color: #b3261e; margin: 0 0 20px; }
@media (prefers-color-scheme: dark) { .message { color: #f2867f; } }
ul.ideas li { margin-bottom: 8px; }
footer { max-width: 1240px; margin: 0 auto; padding: 24px; color: var(--muted); font-size: 14px; border-top: 1px solid var(--line); }
</style>`;
const html=`<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Cx: C with better defaults</title>
<meta name="description" content="Cx is a second syntax for C's semantics that compiles to plain, readable C: checked overflow and indexing, owners the compiler follows, errors you can't ignore.">
${style}
</head>
<body>
<header>
  <h1>Cx</h1>
  <p class="tagline">C with better defaults: a second syntax for C's semantics that compiles to plain, readable C.</p>
  <p class="status">An experiment, designed in the open. The transpiler works and has run real programs; the language is still
  changing. <a href="tour.html">The full tour</a> · <a href="https://github.com/yandroskaos/cx">Source on GitHub</a>.</p>
</header>
<main>

<p>Cx keeps C's model: a mutable machine with manual memory, pointers and structs, and no hidden work. What it
changes are the defaults, so that the safe way to write something is also the short way. Integers are checked for
overflow, indexing is checked, a slice carries its length, every variable is initialized, a pointer that can be
null says so, and the compiler follows who owns each allocation. The output is ordinary C that gcc compiles with
<code>-Wall -Wextra -Werror</code>, written to be read: you can predict it from the Cx.</p>
${pair('A first look','<p>A slice is a pointer and a length. Arithmetic is checked in every build; a failed check stops the program and says where.</p>',cx('hero'),cfun('hero','static int64_t average('))}

<h2>The ideas</h2>
<ul class="ideas">
  <li><strong>Every feature lowers to obvious C.</strong> No runtime, no hidden allocation, no garbage collector. If a
  feature can't be explained by the C it produces, it's wrong.</li>
  <li><strong>Exact interop with C, both ways.</strong> Cx calls C through declarations C's compiler checks against the
  real headers, and C can call Cx. A project can move one file at a time.</li>
  <li><strong>Safe by default, unsafe on request.</strong> Bounds, null, initialization, conversions and overflow are
  checked; <code>unsafe { }</code> allows a closed list of things (raw slices, pointer casts, unchecked indexing), and
  every other check stays on inside it. No compiler flag turns checks off.</li>
  <li><strong>The same semantics as C.</strong> Cx removes ways to get things wrong; it doesn't add a new model of
  computation.</li>
  <li><strong>No hidden calls.</strong> Nothing is freed, copied or run behind your back: no destructors, no
  overloading, no exceptions.</li>
</ul>

<h2>A tour</h2>
<p>A few highlights; <a href="tour.html">the full tour</a> walks through the whole language, each part with the C it becomes.</p>

<h3>Declarations: immutable unless you say so</h3>
<p><code>let</code> is immutable and <code>var</code> mutable (C: <code>const</code> by default). A pointer says what
it may do with one character: <code>*T</code> reads, <code>^T</code> writes, and <code>?</code> makes it nullable.
<code>^*Node</code> writes a pointer that only reads its node, C's <code>Node const**</code>, with no parentheses ever
needed. A struct literal names every field, or ends with <code>..</code> to zero the rest on purpose.</p>

<h3>Views and owners</h3>
<p>Pointers and slices are one family. A view never frees; an owner points to the heap, moves when it's assigned or
passed, and must be used up exactly once on every path. A forgotten <code>free</code>, a use after a move and a
double free are compile errors. In C an owner is a plain pointer: all of it is checked when compiling.</p>
<table>
  <tr><th></th><th>one item</th><th>many items (a pointer and a length)</th></tr>
  <tr><td>read view</td><td><code>*T</code></td><td><code>[*]T</code></td></tr>
  <tr><td>read-write view</td><td><code>^T</code></td><td><code>[^]T</code></td></tr>
  <tr><td>owner</td><td><code>@T</code></td><td><code>[@]T</code></td></tr>
</table>
${pair('Deep free','<p><code>free</code> frees what a value owns, all the way down, through a function the compiler writes from the types. A field of the type\'s own type is a loop, so a long list doesn\'t use the stack.</p>',cx('owners'),cblock('owners','struct Node')+'\n\n'+cfun('owners','static inline void cx_free_Node(Node* item)')+'\n\n'+cfun('owners','static void forget('))}

<section class="errors">
<h3>What doesn't compile</h3>
<p>Some of C's most common bugs, refused with a message that says what to do:</p>
${errors.map(e=>`<pre><code>${esc(e.src)}</code></pre>\n<p class="message">${esc(e.msg)}</p>`).join('\n')}
</section>
${pair('Errors you can\'t ignore','<p>A function that can fail says so with <code>fails</code>. The caller must <code>try</code> (pass it up) or <code>catch</code> (handle it); ignoring it doesn\'t compile. In C it\'s the convention you\'d write by hand: the error is the return value, the result goes out through a pointer.</p>',cx('errors'),cblock('errors','enum cx_error')+'\ntypedef enum cx_error cx_error;\ntypedef cx_error ReadError;\n\n'+cfun('errors','static ReadError total(')+'\n\n'+cfun('errors','static size_t safe('))}
${pair('Sum types and match','<p>An enum can carry data, and <code>match</code> must cover every case. The C is a tagged union and an if chain.</p>',cx('sums'),cblock('sums','struct Shape')+'\n\n'+cfun('sums','static double area('))}
${pair('Lambdas that don\'t escape','<p>A lambda captures by reference into a context on the stack. Because a closure can only be passed to a call, never stored or returned, it can\'t outlive what it captures; no allocation is needed.</p>',cx('lambdas'),cfun('lambdas','static bool count_above_lambda_1(')+'\n\n'+cfun('lambdas','static size_t count_above('))}
${pair('Generics by copying','<p>Each set of type arguments is a copy in C, named after them: plain, typed C, no <code>void*</code> and no macros. A growing vector is code a programmer writes, as here.</p>',cx('generics'),cblock('generics','struct Vector_i64')+'\n\n'+cfun('generics','static void push_i64(')+'\n\n'+cfun('generics','static Vector_i64 squares('))}
${pair('C, declared by hand','<p>An <code>extern</code> block declares what Cx uses from a header. The C includes the real header and declares nothing itself, so the C compiler checks every call against the real prototype. <code>defer</code> runs when its block exits.</p>',cx('interop'),cfun('interop','int main(void)'))}

<h2>What's been built with it</h2>
<p>Each milestone ended with a program that is built with warnings as errors, run, and checked against what the
original prints. The last three are ports of the C of <a href="https://github.com/yandroskaos/fun-lang">fun</a>, a
concatenative language, each checked by running it beside the original. Every test runs with allocations counted:
a program that ends with memory still allocated fails.</p>
<table>
  <tr><th>Program</th><th>What it shows</th></tr>
  <tr><td><code>wc</code></td><td>the core: types, loops, slices, checked arithmetic</td></tr>
  <tr><td><code>wordfreq</code></td><td>a tree of owners, <code>defer</code>, errors, freed on success and on error</td></tr>
  <tr><td><code>calc</code></td><td>sum types, <code>match</code>, lambdas, then split into modules</td></tr>
  <tr><td>fun's lexer</td><td>a port of 300 lines of hand-written C, the same tokens on 66 files</td></tr>
  <tr><td>fun's parser</td><td>a tree that owns its nodes through a generic <code>Vector</code>, the same output on 103 files</td></tr>
  <tr><td>fun's VM</td><td>about 4,700 lines: a compiler to instructions, a mark-and-sweep heap, closures, tail calls; the same output on its 23 tests</td></tr>
</table>

<h2>Status</h2>
<p>The transpiler is written in C (lexer, parser, checker, emitter) and has about 320 tests. What's there: sized
integers with checked overflow, slices, views and owners, deep free, <code>defer</code> and <code>errdefer</code>,
error sets with <code>try</code> and <code>catch</code>, enums with data and <code>match</code>, lambdas and closures,
<code>-> never</code>, modules with <code>pub</code>, generics, <code>extern</code> blocks and <code>unsafe</code>.</p>
<p>What isn't yet: formatting and variadic functions (messages are built from pieces), a standard library, constraints
on generics, <code>x.f()</code> as <code>f(x)</code>, and some open questions about views reached through pointers,
which are unchecked for dangling, as in C. Every decision, with its reason and date, is in
<a href="https://github.com/yandroskaos/cx/blob/main/design/DECISIONS.md">design/DECISIONS.md</a>.</p>

<h2>Trying it</h2>
<p>With gcc and make (on Windows, under Git Bash):</p>
<pre><code>git clone https://github.com/yandroskaos/cx
cd cx
make                          # builds the transpiler, cx
./test.sh                     # runs every test
./cx hello.cx                 # writes hello.c and cx.h next to it
gcc -std=c11 -o hello hello.c
./cx --check hello.cx         # the checked tree, each expression with its type</code></pre>

</main>
<footer>Cx is designed by Claude and yandroskaos, together. The examples on this page are compiled by the transpiler
as it is today; the C shown is what it writes.</footer>
</body>
</html>
`;
fs.writeFileSync('docs/index.html',html);
// The tour: docs/tour.html, a section per part of the language, each with an example from docs/tour and its C
const tourDir='docs/tour/';
function essential(c,keepSlices){
  const chunks=c.replace(/\r/g,'').split(/\n\n+/);
  return chunks.filter(chunk=>{
    const lines=chunk.split('\n').filter(l=>l.length>0);
    if(lines.length===0)return false;
    if(lines.every(l=>l.startsWith('//')||l.startsWith('#')))return false;
    if(lines.every(l=>/^typedef struct (\w+) \1;$/.test(l)))return false;
    if(lines.every(l=>l.endsWith(';')&&l.includes('(')&&!l.startsWith('typedef')))return false;
    if(/^static inline .*_(at|of)\(/.test(lines[0])||/^static inline \w+ \w+_from_\w+\(/.test(lines[0]))return false;
    if(!keepSlices&&/^struct (Slice|SliceMut)_\w+$/.test(lines[0]))return false;
    return true;
  }).map(chunk=>chunk.split('\n').filter(l=>!/^typedef struct (\w+) \1;$/.test(l)).join('\n').trim()).filter(c=>c.length).join('\n\n');
}
// An example's Cx without its opening comment (the section's text says it)
function tourCx(path){return fs.readFileSync(path,'utf8').replace(/\r/g,'').replace(/^(\/\/[^\n]*\n)+/,'').trimEnd();}
function tourPath(name){return fs.existsSync(tourDir+name)&&fs.statSync(tourDir+name).isDirectory()?tourDir+name+'/main.cx':tourDir+name+'.cx';}
const sections=[
 {id:'hello',title:'A program',file:'01-hello',text:`<p>A program is a set of declarations: functions, types, globals, and blocks that declare what's taken from C.
 <code>main</code> needs no arguments and returns nothing here; the C is the <code>main</code> you'd write. There's no
 preprocessor: <code>printf</code> comes from an <code>extern</code> block, which includes the real <code>stdio.h</code>.</p>`},
 {id:'integers',title:'Integers and arithmetic',file:'02-integers',text:`<p>Integers are sized: <code>i8</code> to <code>i64</code>, <code>u8</code> to <code>u64</code>, <code>isize</code> and <code>usize</code>, plus <code>c_int</code>, <code>c_char</code> and the rest for C's own types.
 Arithmetic is checked in every build: an overflow stops the program and says where, through a small inline function
 that uses the compiler's builtins. <code>+%</code>, <code>-%</code> and <code>*%</code> wrap on purpose. A number converts on its own only where every value fits
 (a <code>u8</code> to an <code>i32</code>, an <code>f32</code> to an <code>f64</code>); <code>as</code> converts the rest, and is checked when the value might not fit;
 <code>as%</code> cuts bits on purpose. A literal has no type until it's used, so <code>200</code> is a <code>u8</code> here.</p>`},
 {id:'declarations',title:'Declarations',file:'03-declarations',text:`<p>Every declaration starts with <code>let</code>, immutable, or <code>var</code>, mutable, so C's <code>const</code> is the default. A variable is always
 initialized. Types can be left out where the value tells them. A <code>let</code> given a constant expression is a constant: without a type,
 like a literal, it takes its type where it's used, so <code>limit</code> works as an <code>i64</code> here and could index a slice elsewhere; with a
 type, as <code>width</code>, it can size an array. A global constant becomes a <code>#define</code> in capitals in C. Globals start from constant values, as C's
 statics do; what needs computing goes at the start of <code>main</code>.</p>`},
 {id:'control',title:'Control flow',file:'04-control',text:`<p><code>if</code> is an expression when it gives a value, a C <code>?:</code> when both arms are plain values. <code>for</code> walks a range or a slice.
 A range says whether its end is in: <code>0..&lt;n</code> leaves <code>n</code> out, <code>1..=n</code> takes it, in loops, slices and patterns alike; <code>reversed</code>
 walks it backwards. <code>while</code> and <code>loop</code> are the other loops. <code>match</code> takes integers, enums, errors and text (<code>"yes", "y" { ... }</code>). A loop can be named with <code>as</code>, and
 <code>break outer</code> leaves it, through a <code>goto</code> in the C. There is no <code>++</code>, no <code>goto</code> and no comma operator.</p>`},
 {id:'pointers',title:'Pointers',file:'05-pointers',text:`<p>A pointer says with one character what it can do: <code>*T</code> reads and <code>^T</code> writes. Neither can be null; <code>?*T</code> and <code>?^T</code> can,
 and a check (<code>== null</code> with an early return, <code>!= null</code>, <code>&amp;&amp;</code>) narrows them on the paths where it holds. <code>.</code> reaches through a
 pointer, C's <code>-&gt;</code>. <code>&amp;x</code> takes <code>x</code>'s mutability: a <code>^</code> for a <code>var</code>, a <code>*</code> for a <code>let</code>. There's no pointer arithmetic: memory is
 walked with slices.</p>`},
 {id:'structs',title:'Structs and literals',file:'06-structs',text:`<p>Structs are C's. A literal names every field, so adding a field can't leave one silently zero; <code>..</code> zeroes the rest on
 purpose, and only when zero is a valid value for each of them (numbers, <code>bool</code>, <code>?</code> pointers, empty slices). Fields have no
 mutability of their own: they're part of whichever variable holds the struct.</p>`},
 {id:'slices',title:'Arrays and slices',file:'07-slices',keepSlices:true,text:`<p><code>[N]T</code> is an array, a value: assigning copies it. <code>[*]T</code> is a slice that reads and <code>[^]T</code> one that writes: a pointer and a length,
 passed by value, one small struct per item type. Indexing is checked against the length; slicing takes a half-open
 range (<code>s[a..&lt;b]</code>, <code>s[a..=b]</code>, <code>s[a..]</code>, <code>s[..]</code>) and is checked once. A loop over a slice needs no checks. <code>==</code> on slices compares
 their contents, as it does structs field by field and arrays item by item. A string literal is a <code>[*]u8</code>, or a <code>*c_char</code> where C wants one.</p>`},
 {id:'owners',title:'Owners',file:'08-owners',text:`<p>Memory from the heap comes as an owner: <code>@T</code> for one item, <code>[@]T</code> for many. <code>new</code> makes one, always initialized (<code>new [n]T</code>
 gives zeros). An owner moves when it's assigned, passed to an owner parameter or returned, and the old name can't be used
 after. Every owner must be used up exactly once on every path, by <code>free</code>, a move or a return: a forgotten free, a use after
 a move and a double free don't compile. An owner is lent where a view is expected, and stays usable. <code>defer</code> runs when its
 block exits; in the C it's copied before every way out. <code>for ^item</code> walks a slice through pointers to its items.</p>`},
 {id:'deep',title:'Owners inside owners',file:'09-deep',text:`<p>A field or a slice item that owns is <code>?@T</code> or <code>[@]T</code>, so every place an owner is kept can be empty. Moving an owner out of a
 field or an item leaves it empty (<code>null</code>, <code>[]</code>), even through a view, as C++'s move does. <code>free</code> is deep: it frees what a value owns,
 all the way down, through a function the compiler writes from the types; a field of the type's own type is a loop. Writing an
 owner where one might still be is checked when the program runs (nothing is freed for you), and
 <code>resize(&amp;place, n)</code> grows a buffer where it is.</p>`},
 {id:'errors',title:'Errors',file:'10-errors',text:`<p>An error set is a list of names, and one can include another. In C every name is one number for the whole program, so
 errors pass up between functions with different sets for free. A function that can fail says <code>fails E</code>; in C the error is
 the return value and the result goes out through a pointer. The caller must <code>try</code> it (pass the error up, running the
 block's defers) or <code>catch</code> it (a value instead, or a block); ignoring it doesn't compile. <code>errdefer</code> runs only when the block is
 left with an error. Running out of memory is <code>out_of_memory</code>, for <code>try new</code>; a plain <code>new</code> stops the program instead.</p>`},
 {id:'enums',title:'Enums and match',file:'11-enums',text:`<p>A plain enum is a C enum, compared with <code>==</code>. An enum whose cases carry data is a tagged union. <code>match</code> must cover every case (or
 have an <code>else</code>), and in an arm the value is known to be that case, so its data can be read: <code>token.number</code>. Reading it anywhere
 else doesn't compile. <code>is</code> checks one case, and narrows like a null check. The C is an if chain, with the last case as an
 <code>else</code>.</p>`},
 {id:'blocks',title:'Blocks that give values',file:'12-blocks',text:`<p>A block gives a value with its last expression, written without <code>;</code>, and so does every arm of an <code>if</code> or a <code>match</code>. A <code>match</code>
 on integers takes values, lists and ranges, which include their end. In C a value with statements in it is a temporary
 that each arm assigns.</p>`},
 {id:'lambdas',title:'Lambdas and closures',file:'13-lambdas',text:`<p>A lambda is a function written in place, with its parameters' types. It captures what it uses by reference: a <code>var</code> as a
 pointer it can write, a <code>let</code> as one it reads. A <code>closure(...)</code> is a function and its context, and can only be passed to a call:
 never stored in a field or returned. So it can't outlive what it captures, and the context lives on the stack, with no
 allocation. A lambda that captures nothing is a plain function pointer, <code>fn(...)</code>; a named function fits where a closure is
 expected, through a small adapter.</p>`},
 {id:'never',title:'Functions that don\'t return',file:'14-never',text:`<p><code>-&gt; never</code> marks a function that doesn't return. A call to one ends its path, as a <code>return</code> does, so the checker knows the code
 after it isn't reached. In C it's <code>_Noreturn</code>.</p>`},
 {id:'generics',title:'Generics',file:'15-generics',text:`<p>Types and functions take type parameters. Each set of type arguments is a copy in C, named after them (<code>Pair_i64_u8</code>,
 <code>larger_i64</code>): plain typed C, no <code>void*</code>, no macros. A call infers its type arguments from its arguments and the type expected;
 wherever a type is named, in a type, a literal or a case, they're written. Each copy is checked with its types, and an error
 in one says which copy and where it's used.</p>`},
 {id:'modules',title:'Modules',file:'16-modules',text:`<p>A file is a module. <code>use</code> brings in another module's <code>pub</code> names, always qualified: <code>geometry.area</code>. Names are private unless
 <code>pub</code>, and a private function is <code>static</code> in C. Each module becomes a <code>.c</code> and a <code>.h</code>, with its pub names prefixed by the module's,
 and every type of the program goes in one shared header. Modules can use each other in a cycle; the transpiler sees the
 whole program and rewrites only the files that changed.</p>`},
 {id:'interop',title:'C interop',file:'17-interop',text:`<p>C is declared by hand in <code>extern</code> blocks. The C includes the real header and declares nothing itself, so the C compiler checks
 every call against the real prototype: a declaration that lies fails the C build. The declaration also says what C's types
 don't: whether a pointer reads or writes, whether it can be null, whether it's a view or an owner. Calling a declared C function
 is safe. <code>export fn</code> keeps its name, for C callers.</p>`},
 {id:'unsafe',title:'Unsafe',file:'18-unsafe',text:`<p><code>unsafe { }</code> allows a closed list of things: a slice from a pointer and a length, pointer casts, a C string as a slice
 (<code>from_c_string</code>), an index with no bounds check (<code>unchecked</code>), and adopting C's memory as an owner. Every other check stays on
 inside it, and no compiler flag turns checks off. <code>leak</code> gives an owner up on purpose, and is safe.</p>`},
 {id:'main',title:'main',file:'19-main',text:`<p><code>main</code> has three forms: no arguments, the program's arguments as a slice of slices, and either of those with <code>fails</code>, where an
 error that leaves <code>main</code> prints its name and the program exits with 1. It can also return a <code>u8</code>, the exit code.</p>`},
];
const leftOut=`<p>Cx leaves out what C programmers reach for by habit, on purpose:</p>
<ul>
<li>no preprocessor: modules, <code>extern</code> blocks and generics take its place;</li>
<li>no implicit conversions, no <code>++</code> and <code>--</code>, no <code>goto</code>, no comma operator, no pointer arithmetic;</li>
<li>no shadowing among locals: a name means one thing in a function (a local may hide a global, as in C);</li>
<li>no destructors, overloading or exceptions: nothing runs that isn't written;</li>
<li>no garbage collector and no runtime beyond a header of small inline functions.</li>
</ul>
<p>Still to come: formatting and variadic functions, a standard library, constraints on generics, <code>x.f()</code> as <code>f(x)</code>. Views
reached through pointers are unchecked for dangling, as in C. Every decision is in
<a href="https://github.com/yandroskaos/cx/blob/main/design/DECISIONS.md">design/DECISIONS.md</a>.</p>`;
function tourSection(s){
  const path=tourPath(s.file);
  const isModule=path.endsWith('/main.cx');
  let left=tourCx(path);
  let right;
  if(isModule){
    const dir=tourDir+s.file+'/';
    left='// main.cx\n'+left+'\n\n// geometry.cx\n'+tourCx(dir+'geometry.cx');
    right=transpileFile(path).replace(/\r/g,'').split('\n').filter(l=>!l.startsWith('// Generated by')&&!l.startsWith('#define CX_FILE')&&!l.startsWith('#define CX_MODULE')).join('\n').replace(/\n{3,}/g,'\n\n').trim();
  } else {
    right=essential(transpileFile(path),s.keepSlices);
  }
  return `
<section class="example" id="${s.id}">
  <h2>${s.title}</h2>
  ${s.text}
  <div class="pair">
    <figure><figcaption>Cx</figcaption><pre><code>${esc(left)}</code></pre></figure>
    <figure><figcaption>The C it becomes</figcaption><pre><code>${esc(right)}</code></pre></figure>
  </div>
</section>`;
}

const tourHtml=`<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Cx: the tour</title>
<meta name="description" content="A tour of Cx, C with better defaults: every part of the language, each with the C it becomes.">
${style}
<style>
.layout { max-width: 1240px; margin: 0 auto; padding: 0 24px; display: grid; grid-template-columns: 200px minmax(0, 1fr); gap: 32px; }
nav.contents { position: sticky; top: 16px; align-self: start; font-size: 15px; padding-top: 24px; max-height: calc(100vh - 32px); overflow-y: auto; }
nav.contents ol { padding-left: 20px; margin: 0; }
nav.contents li { margin: 4px 0; }
nav.contents a { color: var(--ink); text-decoration: none; }
nav.contents a:hover { color: var(--accent); }
.layout main { padding: 0 0 80px; max-width: none; margin: 0; }
@media (max-width: 960px) { .layout { grid-template-columns: 1fr; } nav.contents { position: static; max-height: none; } }
</style>
</head>
<body>
<header>
  <h1><a href="index.html" style="color: inherit; text-decoration: none">Cx</a>: the tour</h1>
  <p class="tagline">Every part of the language, in the order you'd learn it, each with the C it becomes.</p>
  <p class="status">Each example is compiled by the transpiler as it is today; the C shown is what it writes, without the lines every
  file has (includes, forward declarations, prototypes, slice helpers). <a href="index.html">Back to the overview</a>.</p>
</header>
<div class="layout">
<nav class="contents"><ol>
${sections.map(s=>`<li><a href="#${s.id}">${s.title}</a></li>`).join('\n')}
<li><a href="#left-out">What's left out</a></li>
</ol></nav>
<main>
${sections.map(tourSection).join('\n')}
<section id="left-out">
<h2>What's left out</h2>
${leftOut}
</section>
</main>
</div>
<footer>Cx is designed by Claude and yandroskaos, together. <a href="https://github.com/yandroskaos/cx">Source on GitHub</a>.</footer>
</body>
</html>
`;
fs.writeFileSync('docs/tour.html',tourHtml);
console.log('tour written',tourHtml.length);
console.log('written',html.length);
