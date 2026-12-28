// ---------------------------------------------------------------
// Tic-tac-toe: a first non-trivial program in the redesigned fun
// ---------------------------------------------------------------
// You play X against the computer, which plays O. Squares are numbered 1 to 9, left to right, top to bottom.

// ---------------------------------------------------------------
// IO: native verbs from the prelude
// ---------------------------------------------------------------
// show prints a value and a newline. read is new: it reads one line from standard input, without the newline,
// and leaves #eof when the input ends. toNumber leaves #none when the string isn't a number.
'show     : {_ => <>}                 = (#native lib="io" name="show") ;
'read     : {=> string | #eof}        = (#native lib="io" name="readLine") ;
'toNumber : {string => number | #none} = (#native lib="core" name="toNumber") ;
'toString : {_ => string}               = (#native lib="core" name="toString") ;

// ---------------------------------------------------------------
// Types
// ---------------------------------------------------------------
player:type = #x | #o ;
cell:type   = #empty | player ;
board:type  = [cell...] ;          // nine cells, row by row

// ---------------------------------------------------------------
// Lists: reading and writing the i-th item (0-based)
// ---------------------------------------------------------------
// get and set come from the prelude, as native clauses: lists are arrays at runtime, so they take one step.
// On lists, in Fun they would be (a program's own clauses would take priority over the native ones, so they stay
// comments):
//   []        _ get => #none ;                     // past the end
//   [x _...]  0 get => x ;
//   [_ xs...] i get => xs i 1 - get ;              // 0 is more specific than i, so this runs for i > 0
//
//   [_ xs...] 0 v set => [v xs...] ;
//   [x xs...] i v set => [x  xs i 1 - v set...] ;
// The board is passed along, so set updates it in place unless an old board is still kept.

// ---------------------------------------------------------------
// Players and cells
// ---------------------------------------------------------------
'other : {player => player} ;                  // with a signature, the two clauses are checked to cover player
#x other => #o ;
#o other => #x ;

#empty mark => "." ;
#x     mark => "X" ;
#o     mark => "O" ;

emptyBoard => [#empty #empty #empty  #empty #empty #empty  #empty #empty #empty] ;   // a constant

// ---------------------------------------------------------------
// Showing the board: a pattern takes the nine cells apart at once
// ---------------------------------------------------------------
a b c row => a mark " " +  b mark +  " " +  c mark +  show ;

[a b c  d e f  g h i] render => a b c row  d e f row  g h i row  "" show ;

// ---------------------------------------------------------------
// Who won? The same name three times means the same value
// ---------------------------------------------------------------
lines => [[0 1 2] [3 4 5] [6 7 8]  [0 3 6] [1 4 7] [2 5 8]  [0 4 8] [2 4 6]] ;

p p p same3 => p ;                             // more specific than three distinct names
_ _ _ same3 => #empty ;

b [i j k] owner => b i get  b j get  b k get  same3 ;   // #empty when nobody owns the line

_ []        winnerIn => #empty ;
b [l ls...] winnerIn => b l owner {#empty => b ls winnerIn ; p => p} . ;

b winner => b lines winnerIn ;

[]              full => true ;
[#empty _...]   full => false ;                // more specific than [_ xs...]
[_ xs...]       full => xs full ;

// ---------------------------------------------------------------
// The game: each step is a tail call, so the loop runs in constant space
// ---------------------------------------------------------------
b p play => b render  b p  b winner  b full  turn ;

b p #empty false turn => b p move ;            // nobody has won and there's room: keep playing
_ _ #empty true  turn => "It's a draw." show ;
_ _ w      _     turn => w mark " wins!" + show ;

b #x move => b #x ask ;                       // the human
b #o move => b #o think ;                     // the computer

b p ask => p mark " to move (1-9):" + show  read b p answer ;

#eof     b p answer => "Bye." show ;           // the input ended
s:string b p answer => s toNumber b p try ;

n:number b p try => b n p place ;
#none    b p try => "Type a number from 1 to 9." show  b p move ;

b n p place => b n 1 - get {
    #empty   => b n 1 - p set  p other play ;
    #none    => "Choose a square from 1 to 9." show  b p move ;
    _        => "That square is taken." show  b p move
} . ;

main => "You are X. Squares are numbered 1 to 9, left to right, top to bottom." show
        emptyBoard #x play ;

// ---------------------------------------------------------------
// The computer: negamax, a compact minimax. It tries every move to the end of the game and picks the best.
// The board is small enough to search completely, so it never loses.
// ---------------------------------------------------------------

// How good b is for p, who is about to move: 1 if p can force a win, 0 a draw, -1 a loss
b p value => b winner  b full  b p valueOf ;

#empty false b p valueOf => b p best .score ;  // the game goes on: as good as p's best move
#empty true  _ _ valueOf => 0 ;                // a draw
_      _     _ _ valueOf => -1 ;               // someone won: the other player, who moved last

// How good playing square i (0-based) is for p: whatever is good for the opponent afterwards is bad for p
b p i moveScore => b i p set  p other value  negate ;

n negate => 0 n - ;

// The empty squares of b, as 0-based indices
b emptySquares => b 0 emptyFrom ;
[]             _ emptyFrom => [] ;
[#empty xs...] i emptyFrom => [i  xs i 1 + emptyFrom...] ;
[_ xs...]      i emptyFrom => xs i 1 + emptyFrom ;

// p's best move, as an object (square= score=)
b p best => b p  b emptySquares  bestOf ;

b p [i]       bestOf => (square= i  score= b p i moveScore) ;      // more specific than [i is...]
b p [i is...] bestOf => (square= i  score= b p i moveScore)  b p is bestOf  better ;

m n better => m .score n .score >= {true => m ; false => n} . ;     // on a tie, the earlier square

// The computer's turn: find the best square and play it, as the human would (1-based)
b p think => b p  b p best .square 1 +  announce ;

b p n announce => p mark " plays " +  n toString +  show  b n p place ;

// ---------------------------------------------------------------
// What writing it showed
// ---------------------------------------------------------------
//   - Tags carry the whole game state: #x, #o, #empty, and also #none and #eof as "no value" answers.
//     Unions like {=> string | #eof} make those answers part of the types.
//   - Dispatch replaces if everywhere: turn is a decision table on (winner, full), and place on what the cell holds.
//   - Repeated names (p p p same3) make "all three equal" a pattern instead of two comparisons.
//   - The list pattern [a b c  d e f  g h i] reads the board in one go.
//   - The computer is a second clause of move: b #o move. Choosing who plays what is dispatch on a tag.
//   - best returns an object, (square= score=), read with the accessors .square and .score.
//   - Negative literals: -1 is a number when the - is stuck to a digit; a b - still subtracts.
//   - Missing so far: a way to build the empty board without writing nine items ([9 {#empty} times...] would need
//     a library verb), and string formatting beyond +.
