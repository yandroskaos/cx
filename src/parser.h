// The parser: tokens to a tree (see ast.h). Recursive descent, precedence climbing for expressions; the first
// error stops it.
#ifndef CX_PARSER_H
#define CX_PARSER_H

#include "arena.h"
#include "ast.h"
#include "lexer.h"

// The whole file: a NODE_FILE, its nodes in arena
Node* parse(Tokens const* const tokens, Arena* const arena);

#endif
