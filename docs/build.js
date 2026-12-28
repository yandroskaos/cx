// Builds docs/index.html from docs/examples: each example is compiled by ./cx, and the page shows its C as cx
// writes it, and the messages of the ones that don't compile. Run from the repository's root, after make:
//   node docs/build.js
const fs=require('fs');
const {execFileSync}=require('child_process');
const examples='docs/examples/';
// The C cx writes for an example, or the message it stops with
function transpile(name){try{return execFileSync('./cx',['--c',examples+name+'.cx'],{encoding:'utf8',stdio:['ignore','pipe','pipe']});}catch(e){return e.stderr.toString();}}
const generated={};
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
const html=`<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Cx: C with better defaults</title>
<meta name="description" content="Cx is a second syntax for C's semantics that compiles to plain, readable C: checked overflow and indexing, owners the compiler follows, errors you can't ignore.">
<style>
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
</style>
</head>
<body>
<header>
  <h1>Cx</h1>
  <p class="tagline">C with better defaults: a second syntax for C's semantics that compiles to plain, readable C.</p>
  <p class="status">An experiment, designed in the open. The transpiler works and has run real programs; the language is still
  changing. <a href="https://github.com/yandroskaos/cx">Source on GitHub</a>.</p>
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
console.log('written',html.length);
