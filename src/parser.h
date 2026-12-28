// The parser: tokens to a tree (see ast.h). Recursive descent, precedence climbing for expressions; the first
// error stops it.
#ifndef CX_PARSER_H
#define CX_PARSER_H

#include "arena.h"
#include "ast.h"
#include "lexer.h"

// The whole file: a NODE_FILE, its nodes in arena
Node* parse(Tokens const* const tokens, Arena* const arena);

// A declaration again, from its first token: fresh nodes, for a copy of a generic one
Node* parse_again(Tokens const* const tokens, size_t const first_token, Arena* const arena);

#endif
