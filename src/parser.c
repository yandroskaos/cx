// The parser (see parser.h). Besides the grammar it enforces the rules of DECISIONS.md that are about syntax:
// parentheses when && meets || or a bitwise operator meets a comparison, no ++ or --, assignment only as a
// statement, and in the heads of if, while and for no struct literal (its { would be the body) and, in loop
// heads, as only for the label (a cast there takes parentheses).
#include "parser.h"
#include "report.h"

#include <stdio.h>
#include <string.h>

struct Parser
{
    Tokens const* tokens;
    size_t position;
    Arena* arena;
    bool in_head;      // the head of an if, while or for: no struct literal
    bool in_loop_head; // the head of a loop: as is the label, not a cast
    Node* value;       // a block's last expression, written without ;: its value
    bool is_split;     // List<List<i32>>: the >> is half taken, and the current token is split, its second >
    Token split;
};
typedef struct Parser Parser;

// What the parser can be inside of, saved around ( ), [ ] and { }, where neither head rule applies
struct Context
{
    bool in_head;
    bool in_loop_head;
};
typedef struct Context Context;

static Context enter_brackets(Parser* const parser)
{
    Context const saved = {.in_head = parser->in_head, .in_loop_head = parser->in_loop_head};
    parser->in_head = false;
    parser->in_loop_head = false;
    return saved;
}

static void leave_brackets(Parser* const parser, Context const saved)
{
    parser->in_head = saved.in_head;
    parser->in_loop_head = saved.in_loop_head;
}

static Token const* current(Parser const* const parser)
{
    return parser->is_split ? &parser->split : &parser->tokens->items[parser->position];
}

static TokenKind current_kind(Parser const* const parser)
{
    return current(parser)->kind;
}

// The kind offset tokens ahead (the last token is always TOKEN_END)
static TokenKind peek_kind(Parser const* const parser, size_t const offset)
{
    if (offset == 0)
    {
        return current_kind(parser);
    }
    size_t const index = parser->position + offset;
    if (index >= parser->tokens->length)
    {
        return TOKEN_END;
    }
    return parser->tokens->items[index].kind;
}

static Token const* advance(Parser* const parser)
{
    Token const* const token = current(parser);
    if (token->kind != TOKEN_END)
    {
        parser->position++;
    }
    parser->is_split = false;
    return token;
}

static bool check(Parser const* const parser, TokenKind const kind)
{
    return current_kind(parser) == kind;
}

static bool accept(Parser* const parser, TokenKind const kind)
{
    if (check(parser, kind))
    {
        advance(parser);
        return true;
    }
    return false;
}

// "'name'", "a number", "the end of the file": the token as an error message names it
static void describe(Token const* const token, char* const buffer, size_t const size)
{
    switch (token->kind)
    {
        case TOKEN_END: snprintf(buffer, size, "the end of the file"); break;
        case TOKEN_IDENTIFIER: snprintf(buffer, size, "'%.*s'", token->length > 40 ? 40 : (int)token->length, token->text); break;
        case TOKEN_INTEGER:
        case TOKEN_FLOAT: snprintf(buffer, size, "a number"); break;
        case TOKEN_CHARACTER: snprintf(buffer, size, "a character"); break;
        case TOKEN_STRING: snprintf(buffer, size, "a string"); break;
        default: snprintf(buffer, size, "'%s'", token_kind_name(token->kind)); break;
    }
}

// Stops with "expected <what> <where>, found <the current token>"
_Noreturn static void fail_expected(Parser const* const parser, char const* const what, char const* const where)
{
    char found[64] = {0};
    describe(current(parser), found, sizeof found);
    report_error(current(parser)->position, "expected %s%s%s, found %s", what, where[0] == '\0' ? "" : " ", where, found);
}

static Token const* expect(Parser* const parser, TokenKind const kind, char const* const where)
{
    if (!check(parser, kind))
    {
        char what[32] = {0};
        snprintf(what, sizeof what, "'%s'", token_kind_name(kind));
        fail_expected(parser, what, where);
    }
    return advance(parser);
}

static Token const* expect_name(Parser* const parser, char const* const where)
{
    if (!check(parser, TOKEN_IDENTIFIER))
    {
        fail_expected(parser, "a name", where);
    }
    return advance(parser);
}

static Node* new_node(Parser const* const parser, NodeKind const kind, Position const position)
{
    return node_new(parser->arena, kind, position);
}

static Node* parse_type(Parser* const parser);
static Node* parse_declaration_kind(Parser* const parser);
static Node* parse_expression(Parser* const parser);
static Node* parse_block(Parser* const parser, char const* const where);
static Node* parse_statement(Parser* const parser);
static Node* parse_if(Parser* const parser);
static Node* parse_match(Parser* const parser);
static Node* parse_lambda(Parser* const parser);
static Node* parse_unsafe(Parser* const parser);

// A contextual keyword (type, closure, reversed, export): a name that's a keyword only where it's expected
static bool at_word(Parser const* const parser, char const* const word)
{
    Token const* const token = current(parser);
    return token->kind == TOKEN_IDENTIFIER && token->length == strlen(word) && memcmp(token->text, word, token->length) == 0;
}

// A contextual keyword taken, if it's next
static bool accept_word(Parser* const parser, char const* const word)
{
    if (!at_word(parser, word))
    {
        return false;
    }
    advance(parser);
    return true;
}

// Types

// fn(...) -> T fails E, closure(...) -> T fails E
static Node* parse_function_type(Parser* const parser)
{
    bool const is_closure = at_word(parser, "closure");
    Node* const node = new_node(parser, NODE_FUNCTION_TYPE, advance(parser)->position);
    node->as.function_type.is_closure = is_closure;
    expect(parser, TOKEN_LEFT_PARENTHESIS, is_closure ? "after closure" : "after fn in a function type");
    while (!check(parser, TOKEN_RIGHT_PARENTHESIS))
    {
        Node* const parameter = new_node(parser, NODE_PARAMETER, current(parser)->position);
        if (check(parser, TOKEN_IDENTIFIER) && peek_kind(parser, 1) == TOKEN_COLON)
        {
            parameter->as.parameter.name = advance(parser);
            advance(parser);
        }
        parameter->as.parameter.type = parse_type(parser);
        nodes_push(parser->arena, &node->as.function_type.parameters, parameter);
        if (!accept(parser, TOKEN_COMMA))
        {
            break;
        }
    }
    expect(parser, TOKEN_RIGHT_PARENTHESIS, "after the parameters");
    if (accept(parser, TOKEN_ARROW))
    {
        node->as.function_type.result = parse_type(parser);
    }
    if (accept_word(parser, "fails"))
    {
        node->as.function_type.fails = parse_type(parser);
    }
    return node;
}

// enum { red; green; } or enum { number: f64; nothing; }, a plain one's cases maybe numbered (red = 1;)
static Node* parse_enum_type(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_ENUM_TYPE, advance(parser)->position);
    expect(parser, TOKEN_LEFT_BRACE, "after enum");
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        Node* const item = new_node(parser, NODE_ENUM_CASE, current(parser)->position);
        item->as.enum_case.name = expect_name(parser, "for a case of the enum");
        if (accept(parser, TOKEN_COLON))
        {
            item->as.enum_case.type = parse_type(parser);
        }
        else if (accept(parser, TOKEN_ASSIGN))
        {
            Context const saved = enter_brackets(parser);
            item->as.enum_case.value = parse_expression(parser);
            leave_brackets(parser, saved);
        }
        expect(parser, TOKEN_SEMICOLON, "after the case");
        nodes_push(parser->arena, &node->as.enum_type.cases, item);
    }
    advance(parser);
    return node;
}

static Node* parse_struct_type(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_STRUCT_TYPE, advance(parser)->position);
    expect(parser, TOKEN_LEFT_BRACE, "after struct");
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        Node* const field = new_node(parser, NODE_FIELD, current(parser)->position);
        field->as.field.name = expect_name(parser, "for a field");
        expect(parser, TOKEN_COLON, "after the field's name");
        field->as.field.type = parse_type(parser);
        expect(parser, TOKEN_SEMICOLON, "after the field");
        nodes_push(parser->arena, &node->as.struct_type.fields, field);
    }
    advance(parser);
    return node;
}

// error { a, b, ..Other }: names, and the sets it includes
static Node* parse_error_type(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_ERROR_TYPE, advance(parser)->position);
    advance(parser);
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        if (accept(parser, TOKEN_RANGE))
        {
            if (!check(parser, TOKEN_IDENTIFIER))
            {
                fail_expected(parser, "a name", "after .. in an error set");
            }
            nodes_push(parser->arena, &node->as.error_type.includes, parse_type(parser)); // a set's name: lexer.LexError
            if (node->as.error_type.includes.items[node->as.error_type.includes.length - 1]->kind != NODE_TYPE_NAME)
            {
                report_error(current(parser)->position, "an error set includes another by its name");
            }
        }
        else
        {
            Node* const name = new_node(parser, NODE_NAME, current(parser)->position);
            name->as.leaf.token = expect_name(parser, "in an error set");
            nodes_push(parser->arena, &node->as.error_type.names, name);
        }
        if (!accept(parser, TOKEN_COMMA))
        {
            break;
        }
    }
    expect(parser, TOKEN_RIGHT_BRACE, "after the error set");
    return node;
}

static bool is_mark(TokenKind const kind)
{
    return kind == TOKEN_STAR || kind == TOKEN_CARET || kind == TOKEN_AT;
}

// The > that ends type parameters or arguments; half of a >>, which closes two (as C++11 splits it)
static void expect_closing(Parser* const parser, char const* const where)
{
    if (check(parser, TOKEN_SHIFT_RIGHT))
    {
        parser->split = *current(parser);
        parser->split.kind = TOKEN_GREATER;
        parser->split.text++;
        parser->split.length = 1;
        parser->split.position.column++;
        parser->is_split = true;
        return;
    }
    expect(parser, TOKEN_GREATER, where);
}

// <T, U> after a declaration's name: its type parameters
static Token const** parse_generics(Parser* const parser, size_t* const count, bool const in_extern)
{
    *count = 0;
    if (!check(parser, TOKEN_LESS))
    {
        return NULL;
    }
    if (in_extern)
    {
        report_error(current(parser)->position, "C has no generics: an extern declaration has no type parameters");
    }
    advance(parser);
    Token const** names = NULL;
    size_t capacity = 0;
    do
    {
        if (*count == capacity)
        {
            size_t const grown = capacity == 0 ? 4 : capacity * 2;
            Token const** const larger = arena_allocate(parser->arena, grown * sizeof(Token const*));
            for (size_t index = 0; index < *count; index++)
            {
                larger[index] = names[index];
            }
            names = larger;
            capacity = grown;
        }
        names[*count] = expect_name(parser, "for a type parameter");
        *count += 1;
    } while (accept(parser, TOKEN_COMMA));
    expect_closing(parser, "after the type parameters");
    return names;
}

static Node* parse_type(Parser* const parser)
{
    Token const* const token = current(parser);
    switch (token->kind)
    {
        case TOKEN_QUESTION:
        {
            Node* const node = new_node(parser, NODE_NULLABLE_TYPE, advance(parser)->position);
            node->as.nullable_type.target = parse_type(parser);
            return node;
        }
        case TOKEN_STAR:
        case TOKEN_CARET:
        case TOKEN_AT:
        {
            Node* const node = new_node(parser, NODE_POINTER_TYPE, advance(parser)->position);
            node->as.pointer_type.mark = token->kind;
            node->as.pointer_type.target = parse_type(parser);
            return node;
        }
        case TOKEN_LEFT_BRACKET:
        {
            advance(parser);
            if (is_mark(current_kind(parser)) && peek_kind(parser, 1) == TOKEN_RIGHT_BRACKET)
            {
                Node* const node = new_node(parser, NODE_SLICE_TYPE, token->position);
                node->as.slice_type.mark = advance(parser)->kind;
                advance(parser);
                node->as.slice_type.item = parse_type(parser);
                return node;
            }
            if (check(parser, TOKEN_RIGHT_BRACKET))
            {
                report_error(token->position, "a read-only slice is [*]T (and [^]T writes, [@]T owns)");
            }
            Node* const node = new_node(parser, NODE_ARRAY_TYPE, token->position);
            Context const saved = enter_brackets(parser);
            node->as.array_type.length = parse_expression(parser);
            leave_brackets(parser, saved);
            expect(parser, TOKEN_RIGHT_BRACKET, "after the array's length");
            node->as.array_type.item = parse_type(parser);
            return node;
        }
        case TOKEN_STRUCT:
            return parse_struct_type(parser);
        case TOKEN_FN:
            return parse_function_type(parser);
        case TOKEN_ENUM:
            return parse_enum_type(parser);
        case TOKEN_IDENTIFIER:
        {
            if (token->length == 5 && memcmp(token->text, "error", 5) == 0 && peek_kind(parser, 1) == TOKEN_LEFT_BRACE)
            {
                return parse_error_type(parser);
            }
            if (at_word(parser, "closure") && peek_kind(parser, 1) == TOKEN_LEFT_PARENTHESIS)
            {
                return parse_function_type(parser);
            }
            // lexer.Token: names of modules, then the type's
            Node* const node = new_node(parser, NODE_TYPE_NAME, token->position);
            node->as.type_name.name = advance(parser);
            size_t count = 0;
            while (check(parser, TOKEN_DOT) && peek_kind(parser, 1) == TOKEN_IDENTIFIER)
            {
                advance(parser);
                count++;
                node->as.type_name.name = advance(parser);
            }
            if (count > 0)
            {
                Token const** const modules = arena_allocate(parser->arena, count * sizeof(Token const*));
                for (size_t index = 0; index < count; index++)
                {
                    modules[index] = &parser->tokens->items[parser->position - (count - index) * 2 - 1];
                }
                node->as.type_name.modules = modules;
                node->as.type_name.module_count = count;
            }
            // List<i32>: type arguments
            if (accept(parser, TOKEN_LESS))
            {
                do
                {
                    nodes_push(parser->arena, &node->as.type_name.arguments, parse_type(parser));
                } while (accept(parser, TOKEN_COMMA));
                expect_closing(parser, "after the type arguments");
            }
            return node;
        }
        default:
            fail_expected(parser, "a type", "");
    }
}

// Expressions

// Binary operators by precedence, as in C (0: not a binary operator)
static int precedence(TokenKind const kind)
{
    switch (kind)
    {
        case TOKEN_OR: return 1;
        case TOKEN_AND: return 2;
        case TOKEN_BAR: return 3;
        case TOKEN_CARET: return 4;
        case TOKEN_AMPERSAND: return 5;
        case TOKEN_EQUAL:
        case TOKEN_NOT_EQUAL:
        case TOKEN_IS: return 6;
        case TOKEN_LESS:
        case TOKEN_LESS_EQUAL:
        case TOKEN_GREATER:
        case TOKEN_GREATER_EQUAL: return 7;
        case TOKEN_SHIFT_LEFT:
        case TOKEN_SHIFT_RIGHT: return 8;
        case TOKEN_PLUS:
        case TOKEN_MINUS:
        case TOKEN_PLUS_WRAP:
        case TOKEN_MINUS_WRAP: return 9;
        case TOKEN_STAR:
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
        case TOKEN_STAR_WRAP: return 10;
        default: return 0;
    }
}

static bool is_bitwise(TokenKind const kind)
{
    return kind == TOKEN_AMPERSAND || kind == TOKEN_BAR || kind == TOKEN_CARET || kind == TOKEN_SHIFT_LEFT || kind == TOKEN_SHIFT_RIGHT;
}

static bool is_comparison(TokenKind const kind)
{
    return kind == TOKEN_EQUAL || kind == TOKEN_NOT_EQUAL || kind == TOKEN_LESS || kind == TOKEN_LESS_EQUAL || kind == TOKEN_GREATER || kind == TOKEN_GREATER_EQUAL;
}

static bool is_arithmetic(TokenKind const kind)
{
    switch (kind)
    {
        case TOKEN_PLUS:
        case TOKEN_MINUS:
        case TOKEN_STAR:
        case TOKEN_SLASH:
        case TOKEN_PERCENT:
        case TOKEN_PLUS_WRAP:
        case TOKEN_MINUS_WRAP:
        case TOKEN_STAR_WRAP: return true;
        default: return false;
    }
}

static bool is_shift(TokenKind const kind)
{
    return kind == TOKEN_SHIFT_LEFT || kind == TOKEN_SHIFT_RIGHT;
}

// The operator of a binary expression (or an is) written without parentheses, or TOKEN_END
static TokenKind bare_operation(Node const* const node)
{
    if (node->parenthesized)
    {
        return TOKEN_END;
    }
    if (node->kind == NODE_IS)
    {
        return TOKEN_IS;
    }
    if (node->kind != NODE_BINARY)
    {
        return TOKEN_END;
    }
    return node->as.binary.operation;
}

// Where C's precedence surprises, parentheses are needed: && with ||, a bitwise operator with a comparison, a shift
// with arithmetic, and a comparison (or is) with another (they don't chain)
static void check_mixing(Token const* const operator_token, Node const* const operand)
{
    TokenKind const outer = operator_token->kind;
    TokenKind const inner = bare_operation(operand);
    if (inner == TOKEN_END)
    {
        return;
    }
    bool const outer_compares = is_comparison(outer) || outer == TOKEN_IS;
    bool const inner_compares = is_comparison(inner) || inner == TOKEN_IS;
    if (outer_compares && inner_compares)
    {
        report_error(operator_token->position, "comparisons don't chain: write (a < b) && (b < c), or (a == b) == c");
    }
    if ((is_shift(outer) && is_arithmetic(inner)) || (is_arithmetic(outer) && is_shift(inner)))
    {
        report_error(operator_token->position, "%s mixed with %s needs parentheses (C reads a << 1 + 2 as a << (1 + 2))", token_kind_name(outer), token_kind_name(inner));
    }
    if ((outer == TOKEN_OR && inner == TOKEN_AND) || (outer == TOKEN_AND && inner == TOKEN_OR))
    {
        report_error(operator_token->position, "&& mixed with || needs parentheses: (a && b) || c");
    }
    if ((is_bitwise(outer) && is_comparison(inner)) || (is_comparison(outer) && is_bitwise(inner)))
    {
        report_error(operator_token->position, "%s mixed with %s needs parentheses (C reads x & mask == 0 as x & (mask == 0))", token_kind_name(outer), token_kind_name(inner));
    }
}

// ++ and --: two + or two - with nothing between them
static void check_no_increment(Parser const* const parser, Token const* const first)
{
    Token const* const next = current(parser);
    if ((first->kind == TOKEN_PLUS || first->kind == TOKEN_MINUS) && next->kind == first->kind && next->position.line == first->position.line && next->position.column == first->position.column + 1)
    {
        report_error(first->position, "Cx has no ++ or --: write x += 1");
    }
}

// Whether a struct literal starts here: Name { or Name.Name... {, outside a head
// At <, offset tokens ahead: the offset just past the > that closes it (a >> closes two), or 0 if it doesn't
// close as type arguments would (a token no type has comes first)
static size_t past_arguments(Parser const* const parser, size_t offset)
{
    int depth = 0;
    for (;; offset++)
    {
        switch (peek_kind(parser, offset))
        {
            case TOKEN_LESS: depth++; break;
            case TOKEN_GREATER: depth--; break;
            case TOKEN_SHIFT_RIGHT: depth -= 2; break;
            case TOKEN_SEMICOLON:
            case TOKEN_LEFT_BRACE:
            case TOKEN_RIGHT_BRACE:
            case TOKEN_ASSIGN:
            case TOKEN_AND:
            case TOKEN_OR:
            case TOKEN_END: return 0;
            default: break;
        }
        if (depth < 0)
        {
            return 0;
        }
        if (depth == 0)
        {
            return offset + 1;
        }
    }
}

// A path from the current name: a.b.T, maybe with type arguments after one of its names (List<i32>,
// lexer.List<i32>.case). Where it ends, whether it has arguments, and whether names follow them.
struct Path
{
    size_t end;
    bool generic;
    bool named_after; // Option<i32>.some: a name after the arguments
};
typedef struct Path Path;

static Path scan_path(Parser const* const parser)
{
    Path path = {.end = 1, .generic = false, .named_after = false};
    while (true)
    {
        if (!path.generic && peek_kind(parser, path.end) == TOKEN_LESS)
        {
            size_t const end = past_arguments(parser, path.end);
            if (end == 0)
            {
                return path;
            }
            path.end = end;
            path.generic = true;
        }
        else if (peek_kind(parser, path.end) == TOKEN_DOT && peek_kind(parser, path.end + 1) == TOKEN_IDENTIFIER)
        {
            path.end += 2;
            path.named_after = path.generic;
        }
        else
        {
            return path;
        }
    }
}

// Whether a struct literal starts here: Name { or Name.Name... {, maybe with type arguments (List<i32> { ...),
// outside a head. After a >, { can only be a literal's: a bare { } isn't an expression.
static bool at_struct_literal(Parser const* const parser)
{
    if (parser->in_head || !check(parser, TOKEN_IDENTIFIER))
    {
        return false;
    }
    Path const path = scan_path(parser);
    if (path.generic && peek_kind(parser, path.end) != TOKEN_LEFT_BRACE)
    {
        // a < b > c: not type arguments; the plain path before it decides
        size_t offset = 1;
        while (peek_kind(parser, offset) == TOKEN_DOT && peek_kind(parser, offset + 1) == TOKEN_IDENTIFIER)
        {
            offset += 2;
        }
        return peek_kind(parser, offset) == TOKEN_LEFT_BRACE;
    }
    return peek_kind(parser, path.end) == TOKEN_LEFT_BRACE;
}

// Option<i32>.some, lexer.List<i32>.make: a type with its arguments, then a name (a case), in an expression.
// After a >, . can't follow a comparison, so it's a type.
static bool at_generic_value(Parser const* const parser)
{
    if (!check(parser, TOKEN_IDENTIFIER))
    {
        return false;
    }
    Path const path = scan_path(parser);
    return path.generic && path.named_after;
}

// Type { ... }, and its qualified forms: module.Type { }, Type.case { }, module.Type.case { }
static Node* parse_struct_literal(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_STRUCT_LITERAL, current(parser)->position);
    Token const** path = NULL;
    size_t length = 0;
    size_t capacity = 0;
    do
    {
        if (length == capacity)
        {
            capacity = capacity == 0 ? 4 : capacity * 2;
            Token const** const larger = arena_allocate(parser->arena, capacity * sizeof(Token const*));
            for (size_t index = 0; index < length; index++)
            {
                larger[index] = path[index];
            }
            path = larger;
        }
        path[length] = expect_name(parser, "in the literal's type");
        length++;
        if (node->as.struct_literal.arguments.length == 0 && accept(parser, TOKEN_LESS))
        {
            // List<i32> { ... }: the type with its arguments
            node->as.struct_literal.generic_at = length;
            do
            {
                nodes_push(parser->arena, &node->as.struct_literal.arguments, parse_type(parser));
            } while (accept(parser, TOKEN_COMMA));
            expect_closing(parser, "after the type arguments");
        }
    } while (accept(parser, TOKEN_DOT));
    node->as.struct_literal.path = path;
    node->as.struct_literal.path_length = length;
    expect(parser, TOKEN_LEFT_BRACE, "after the literal's type");
    Context const saved = enter_brackets(parser);
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        if (accept(parser, TOKEN_RANGE))
        {
            node->as.struct_literal.zero_rest = true;
            break;
        }
        Node* const field = new_node(parser, NODE_FIELD_VALUE, current(parser)->position);
        field->as.field_value.name = expect_name(parser, "for a field in the literal");
        expect(parser, TOKEN_ASSIGN, "after the field's name (fields are given with =)");
        field->as.field_value.value = parse_expression(parser);
        nodes_push(parser->arena, &node->as.struct_literal.fields, field);
        if (!accept(parser, TOKEN_COMMA))
        {
            break;
        }
    }
    expect(parser, TOKEN_RIGHT_BRACE, node->as.struct_literal.zero_rest ? "after .. (it comes last)" : "at the end of the literal");
    leave_brackets(parser, saved);
    return node;
}

static Node* parse_array_literal(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_ARRAY_LITERAL, advance(parser)->position);
    Context const saved = enter_brackets(parser);
    while (!check(parser, TOKEN_RIGHT_BRACKET))
    {
        if (accept(parser, TOKEN_RANGE))
        {
            node->as.array_literal.zero_rest = true;
            break;
        }
        nodes_push(parser->arena, &node->as.array_literal.items, parse_expression(parser));
        if (!accept(parser, TOKEN_COMMA))
        {
            break;
        }
    }
    expect(parser, TOKEN_RIGHT_BRACKET, node->as.array_literal.zero_rest ? "after .. (it comes last)" : "at the end of the array");
    leave_brackets(parser, saved);
    return node;
}

static Node* parse_leaf(Parser* const parser, NodeKind const kind)
{
    Node* const node = new_node(parser, kind, current(parser)->position);
    node->as.leaf.token = advance(parser);
    return node;
}

static Node* parse_primary(Parser* const parser)
{
    switch (current_kind(parser))
    {
        case TOKEN_IDENTIFIER:
            if (at_struct_literal(parser))
            {
                return parse_struct_literal(parser);
            }
            if (at_generic_value(parser))
            {
                return parse_type(parser); // Option<i32>: the type, whose case follows (.some)
            }
            return parse_leaf(parser, NODE_NAME);
        case TOKEN_INTEGER: return parse_leaf(parser, NODE_INTEGER);
        case TOKEN_FLOAT: return parse_leaf(parser, NODE_FLOAT);
        case TOKEN_CHARACTER: return parse_leaf(parser, NODE_CHARACTER);
        case TOKEN_STRING: return parse_leaf(parser, NODE_STRING);
        case TOKEN_TRUE:
        case TOKEN_FALSE: return parse_leaf(parser, NODE_BOOLEAN);
        case TOKEN_NULL: return parse_leaf(parser, NODE_NULL);
        case TOKEN_LEFT_PARENTHESIS:
        {
            advance(parser);
            Context const saved = enter_brackets(parser);
            Node* const node = parse_expression(parser);
            expect(parser, TOKEN_RIGHT_PARENTHESIS, "to close the parenthesis");
            leave_brackets(parser, saved);
            node->parenthesized = true;
            return node;
        }
        case TOKEN_LEFT_BRACKET:
            return parse_array_literal(parser);
        case TOKEN_IF: return parse_if(parser);
        case TOKEN_MATCH: return parse_match(parser);
        case TOKEN_FN: return parse_lambda(parser);
        case TOKEN_UNSAFE: return parse_unsafe(parser);
        default:
            fail_expected(parser, "an expression", "");
    }
}

static Node* parse_postfix(Parser* const parser)
{
    Node* node = parse_primary(parser);
    while (true)
    {
        Token const* const token = current(parser);
        if (token->kind == TOKEN_LEFT_PARENTHESIS)
        {
            advance(parser);
            Node* const call = new_node(parser, NODE_CALL, token->position);
            call->as.call.callee = node;
            Context const saved = enter_brackets(parser);
            while (!check(parser, TOKEN_RIGHT_PARENTHESIS))
            {
                nodes_push(parser->arena, &call->as.call.arguments, parse_expression(parser));
                if (!accept(parser, TOKEN_COMMA))
                {
                    break;
                }
            }
            expect(parser, TOKEN_RIGHT_PARENTHESIS, "after the arguments");
            leave_brackets(parser, saved);
            node = call;
        }
        else if (token->kind == TOKEN_LEFT_BRACKET)
        {
            advance(parser);
            Context const saved = enter_brackets(parser);
            Node* start = NULL;
            if (!check(parser, TOKEN_RANGE) && !check(parser, TOKEN_RANGE_OPEN) && !check(parser, TOKEN_RANGE_CLOSED))
            {
                start = parse_expression(parser);
            }
            if (accept(parser, TOKEN_RANGE))
            {
                // s[a..], s[..]: to the end
                Node* const slice = new_node(parser, NODE_SLICE, token->position);
                slice->as.slice.value = node;
                slice->as.slice.start = start;
                if (!check(parser, TOKEN_RIGHT_BRACKET))
                {
                    report_error(current(parser)->position, "a range says whether its end is in: a..<b leaves b out, a..=b takes it");
                }
                node = slice;
            }
            else if (check(parser, TOKEN_RANGE_OPEN) || check(parser, TOKEN_RANGE_CLOSED))
            {
                Node* const slice = new_node(parser, NODE_SLICE, token->position);
                slice->as.slice.value = node;
                slice->as.slice.start = start;
                slice->as.slice.closed = advance(parser)->kind == TOKEN_RANGE_CLOSED;
                slice->as.slice.end = parse_expression(parser);
                node = slice;
            }
            else
            {
                Node* const index = new_node(parser, NODE_INDEX, token->position);
                index->as.index.value = node;
                index->as.index.index = start;
                node = index;
            }
            expect(parser, TOKEN_RIGHT_BRACKET, "after the index");
            leave_brackets(parser, saved);
        }
        else if (token->kind == TOKEN_DOT)
        {
            advance(parser);
            Node* const access = new_node(parser, NODE_FIELD_ACCESS, token->position);
            access->as.field_access.value = node;
            access->as.field_access.name = expect_name(parser, "after the dot");
            node = access;
        }
        else
        {
            return node;
        }
    }
}

static Node* parse_unary(Parser* const parser);

// new T { ... } (a struct literal), new [n]T (zeros)
static Node* parse_new(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_NEW, advance(parser)->position);
    if (accept(parser, TOKEN_LEFT_BRACKET))
    {
        Context const saved = enter_brackets(parser);
        node->as.new_value.length = parse_expression(parser);
        leave_brackets(parser, saved);
        expect(parser, TOKEN_RIGHT_BRACKET, "after the length in new [n]T");
        node->as.new_value.item = parse_type(parser);
        return node;
    }
    if (!at_struct_literal(parser))
    {
        fail_expected(parser, "a struct literal (new T { ... }) or [n]T", "after new");
    }
    node->as.new_value.value = parse_struct_literal(parser);
    return node;
}

static Node* parse_unary(Parser* const parser)
{
    TokenKind const kind = current_kind(parser);
    // new T { ... }, new [n]T: new followed by a name or [ (a name new, indexed, takes parentheses: (new)[i]); a
    // literal can't follow a name, so new 5 is new, and an error
    TokenKind const next = peek_kind(parser, 1);
    if (at_word(parser, "new") && (next == TOKEN_IDENTIFIER || next == TOKEN_LEFT_BRACKET || next == TOKEN_INTEGER || next == TOKEN_FLOAT || next == TOKEN_STRING || next == TOKEN_CHARACTER))
    {
        return parse_new(parser);
    }
    if (kind == TOKEN_TRY)
    {
        Node* const node = new_node(parser, NODE_TRY, advance(parser)->position);
        node->as.try_value.value = parse_unary(parser);
        return node;
    }
    if (kind == TOKEN_MINUS || kind == TOKEN_BANG || kind == TOKEN_TILDE || kind == TOKEN_STAR || kind == TOKEN_AMPERSAND)
    {
        Token const* const token = advance(parser);
        check_no_increment(parser, token);
        Node* const node = new_node(parser, NODE_UNARY, token->position);
        node->as.unary.operation = kind;
        node->as.unary.operand = parse_unary(parser);
        return node;
    }
    if (kind == TOKEN_PLUS)
    {
        Token const* const token = advance(parser);
        check_no_increment(parser, token);
        report_error(token->position, "Cx has no unary +");
    }
    return parse_postfix(parser);
}

// as binds tighter than every binary operator, looser than unary ones: -x as u32 is (-x) as u32
static Node* parse_cast(Parser* const parser)
{
    Node* node = parse_unary(parser);
    while ((!parser->in_loop_head && check(parser, TOKEN_AS)) || check(parser, TOKEN_AS_WRAP))
    {
        bool const wraps = check(parser, TOKEN_AS_WRAP);
        Node* const cast = new_node(parser, NODE_CAST, advance(parser)->position);
        cast->as.cast.wraps = wraps;
        cast->as.cast.value = node;
        cast->as.cast.type = parse_type(parser);
        node = cast;
    }
    return node;
}

static Node* parse_binary(Parser* const parser, int const minimum)
{
    Node* left = parse_cast(parser);
    while (true)
    {
        int const level = precedence(current_kind(parser));
        if (level == 0 || level < minimum)
        {
            return left;
        }
        Token const* const token = advance(parser);
        if (token->kind == TOKEN_IS)
        {
            // value is case: a case's name on the right
            Node* const node = new_node(parser, NODE_IS, token->position);
            node->as.is_case.value = left;
            node->as.is_case.name = expect_name(parser, "after is (a case of the enum)");
            check_mixing(token, left);
            left = node;
            continue;
        }
        check_no_increment(parser, token);
        Node* const right = parse_binary(parser, level + 1);
        check_mixing(token, left);
        check_mixing(token, right);
        Node* const node = new_node(parser, NODE_BINARY, token->position);
        node->as.binary.operation = token->kind;
        node->as.binary.left = left;
        node->as.binary.right = right;
        left = node;
    }
}

// value catch fallback, or value catch name { ... }: looser than every operator (a struct literal as the
// fallback takes parentheses: name { would start the block)
static Node* parse_expression(Parser* const parser)
{
    Node* const value = parse_binary(parser, 1);
    if (!check(parser, TOKEN_CATCH))
    {
        return value;
    }
    Node* const node = new_node(parser, NODE_CATCH, advance(parser)->position);
    node->as.catch_value.value = value;
    if (check(parser, TOKEN_IDENTIFIER) && peek_kind(parser, 1) == TOKEN_LEFT_BRACE)
    {
        node->as.catch_value.name = advance(parser);
        node->as.catch_value.fallback = parse_block(parser, "after catch's name");
        return node;
    }
    node->as.catch_value.fallback = parse_binary(parser, 1);
    if (check(parser, TOKEN_CATCH))
    {
        report_error(current(parser)->position, "one catch per value: put the first in parentheses");
    }
    return node;
}

// An expression in the head of an if, while or for (loop: also as for the label)
static Node* parse_head_expression(Parser* const parser, bool const loop)
{
    Context const saved = {.in_head = parser->in_head, .in_loop_head = parser->in_loop_head};
    parser->in_head = true;
    parser->in_loop_head = loop;
    Node* const node = parse_expression(parser);
    leave_brackets(parser, saved);
    return node;
}

// Declarations

static bool is_assignment(TokenKind const kind)
{
    switch (kind)
    {
        case TOKEN_ASSIGN:
        case TOKEN_PLUS_ASSIGN:
        case TOKEN_MINUS_ASSIGN:
        case TOKEN_STAR_ASSIGN:
        case TOKEN_SLASH_ASSIGN:
        case TOKEN_PERCENT_ASSIGN:
        case TOKEN_AMPERSAND_ASSIGN:
        case TOKEN_BAR_ASSIGN:
        case TOKEN_CARET_ASSIGN:
        case TOKEN_SHIFT_LEFT_ASSIGN:
        case TOKEN_SHIFT_RIGHT_ASSIGN:
        case TOKEN_PLUS_WRAP_ASSIGN:
        case TOKEN_MINUS_WRAP_ASSIGN:
        case TOKEN_STAR_WRAP_ASSIGN: return true;
        default: return false;
    }
}

// let x = v; var x: T = v; and in an extern block, let x: T; (no value)
static Node* parse_variable(Parser* const parser, bool const is_public, bool const in_extern)
{
    Node* const node = new_node(parser, NODE_VARIABLE, current(parser)->position);
    node->as.variable.is_public = is_public;
    node->as.variable.is_mutable = advance(parser)->kind == TOKEN_VAR;
    node->as.variable.name = expect_name(parser, "after let or var");
    if (accept(parser, TOKEN_COLON))
    {
        node->as.variable.type = parse_type(parser);
        if (accept(parser, TOKEN_ASSIGN))
        {
            node->as.variable.value = parse_expression(parser);
        }
    }
    else if (accept(parser, TOKEN_ASSIGN))
    {
        node->as.variable.value = parse_expression(parser);
    }
    else
    {
        fail_expected(parser, "':' or '='", "after the name");
    }
    if (in_extern && node->as.variable.value != NULL)
    {
        report_error(node->position, "a constant in an extern block has no value: C has it");
    }
    if (in_extern && node->as.variable.type == NULL)
    {
        report_error(node->position, "a constant in an extern block needs its type");
    }
    if (!in_extern && node->as.variable.value == NULL)
    {
        report_error(node->position, "a variable needs a value: every variable starts initialized");
    }
    expect(parser, TOKEN_SEMICOLON, "after the declaration");
    return node;
}

static Node* parse_parameter(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_PARAMETER, current(parser)->position);
    if (check(parser, TOKEN_LET))
    {
        report_error(current(parser)->position, "a parameter is a let unless it's var: leave out let");
    }
    node->as.parameter.is_mutable = accept(parser, TOKEN_VAR);
    node->as.parameter.name = expect_name(parser, "for a parameter");
    expect(parser, TOKEN_COLON, "after the parameter's name (parameters always give their type)");
    node->as.parameter.type = parse_type(parser);
    return node;
}

static Node* parse_function(Parser* const parser, bool const is_public, bool const is_export, bool const in_extern)
{
    bool const is_unsafe = accept(parser, TOKEN_UNSAFE);
    Node* const node = new_node(parser, NODE_FUNCTION, expect(parser, TOKEN_FN, "after unsafe")->position);
    node->as.function.is_public = is_public;
    node->as.function.is_export = is_export;
    node->as.function.is_unsafe = is_unsafe;
    node->as.function.name = expect_name(parser, "after fn");
    node->as.function.generics = parse_generics(parser, &node->as.function.generic_count, in_extern);
    expect(parser, TOKEN_LEFT_PARENTHESIS, node->as.function.generic_count > 0 ? "after the type parameters" : "after the function's name");
    while (!check(parser, TOKEN_RIGHT_PARENTHESIS))
    {
        if (check(parser, TOKEN_ELLIPSIS))
        {
            if (!in_extern)
            {
                report_error(current(parser)->position, "only C functions take ...: a Cx function takes a slice");
            }
            advance(parser);
            node->as.function.is_variadic = true;
            break;
        }
        nodes_push(parser->arena, &node->as.function.parameters, parse_parameter(parser));
        if (!accept(parser, TOKEN_COMMA))
        {
            break;
        }
    }
    expect(parser, TOKEN_RIGHT_PARENTHESIS, node->as.function.is_variadic ? "after ... (it comes last)" : "after the parameters");
    if (accept(parser, TOKEN_ARROW))
    {
        node->as.function.result = parse_type(parser);
    }
    if (accept_word(parser, "fails"))
    {
        node->as.function.fails = parse_type(parser);
    }
    if (in_extern)
    {
        expect(parser, TOKEN_SEMICOLON, "after a function in an extern block (C has its body)");
    }
    else
    {
        node->as.function.body = parse_block(parser, "for the function's body");
    }
    return node;
}

static Node* parse_type_declaration(Parser* const parser, bool const is_public, bool const in_extern)
{
    Node* const node = new_node(parser, NODE_TYPE_DECLARATION, advance(parser)->position);
    node->as.type_declaration.is_public = is_public;
    node->as.type_declaration.name = expect_name(parser, "after type");
    node->as.type_declaration.generics = parse_generics(parser, &node->as.type_declaration.generic_count, in_extern);
    if (in_extern && accept(parser, TOKEN_SEMICOLON))
    {
        return node;
    }
    expect(parser, TOKEN_ASSIGN, in_extern ? "after the type's name (or ';' for an opaque type)" : "after the type's name");
    node->as.type_declaration.type = parse_type(parser);
    expect(parser, TOKEN_SEMICOLON, "after the type");
    return node;
}

static Node* parse_extern(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_EXTERN, advance(parser)->position);
    if (!check(parser, TOKEN_STRING))
    {
        fail_expected(parser, "the header's name, as a string", "after extern");
    }
    node->as.extern_block.header = advance(parser);
    expect(parser, TOKEN_LEFT_BRACE, "after the header's name");
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        Node* declaration = NULL;
        if (at_word(parser, "type") && peek_kind(parser, 1) == TOKEN_IDENTIFIER)
        {
            nodes_push(parser->arena, &node->as.extern_block.declarations, parse_type_declaration(parser, false, true));
            continue;
        }
        switch (current_kind(parser))
        {
            case TOKEN_FN:
            case TOKEN_UNSAFE: declaration = parse_function(parser, false, false, true); break;
            case TOKEN_LET:
            case TOKEN_VAR: declaration = parse_variable(parser, false, true); break;
            default: fail_expected(parser, "a declaration (type, fn, let or var)", "in the extern block");
        }
        nodes_push(parser->arena, &node->as.extern_block.declarations, declaration);
    }
    advance(parser);
    return node;
}

static Node* parse_use(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_USE, advance(parser)->position);
    node->as.use.path = expect_name(parser, "after use");
    node->as.use.path_length = 1;
    while (accept(parser, TOKEN_DOT))
    {
        expect_name(parser, "after the dot");
        node->as.use.path_length++;
    }
    expect(parser, TOKEN_SEMICOLON, "after the module's name");
    // The path's names are tokens path[0], path[2], ... (dots between): keep only the names
    Token* const names = arena_allocate(parser->arena, node->as.use.path_length * sizeof(Token));
    for (size_t index = 0; index < node->as.use.path_length; index++)
    {
        names[index] = node->as.use.path[index * 2];
    }
    node->as.use.path = names;
    return node;
}

static Node* parse_declaration(Parser* const parser)
{
    size_t const first_token = parser->position;
    Node* const node = parse_declaration_kind(parser);
    if (node->kind == NODE_TYPE_DECLARATION)
    {
        node->as.type_declaration.first_token = first_token;
    }
    if (node->kind == NODE_FUNCTION)
    {
        node->as.function.first_token = first_token;
    }
    return node;
}

Node* parse_again(Tokens const* const tokens, size_t const first_token, Arena* const arena)
{
    Parser parser = {.tokens = tokens, .position = first_token, .arena = arena, .in_head = false, .in_loop_head = false, .value = NULL};
    return parse_declaration(&parser);
}

static Node* parse_declaration_kind(Parser* const parser)
{
    bool const is_public = accept(parser, TOKEN_PUB);
    bool const is_export = at_word(parser, "export"); // a declaration can't start with a name: globals start with let
    if (is_export)
    {
        advance(parser);
    }
    if (is_export && !check(parser, TOKEN_FN) && !check(parser, TOKEN_UNSAFE))
    {
        fail_expected(parser, "fn", "after export (only functions are exported to C)");
    }
    // type Name = ...: type starts a declaration when a name follows it (type: i32 = 0 is a global named type)
    if (at_word(parser, "type") && peek_kind(parser, 1) == TOKEN_IDENTIFIER)
    {
        return parse_type_declaration(parser, is_public, false);
    }
    switch (current_kind(parser))
    {
        case TOKEN_IDENTIFIER:
            if (!(at_word(parser, "use") && peek_kind(parser, 1) == TOKEN_IDENTIFIER))
            {
                if (peek_kind(parser, 1) == TOKEN_COLON)
                {
                    report_error(current(parser)->position, "a global starts with let or var: let %.*s: ...", (int)current(parser)->length, current(parser)->text);
                }
                fail_expected(parser, "a declaration (fn, type, let, var, extern or use)", "");
            }
            if (is_public)
            {
                report_error(current(parser)->position, "use can't be pub");
            }
            return parse_use(parser);
        case TOKEN_FN:
        case TOKEN_UNSAFE: return parse_function(parser, is_public, is_export, false);
        case TOKEN_EXTERN:
            if (is_public)
            {
                report_error(current(parser)->position, "an extern block can't be pub");
            }
            return parse_extern(parser);
        case TOKEN_LET:
        case TOKEN_VAR: return parse_variable(parser, is_public, false);
        default:
            if (check(parser, TOKEN_IDENTIFIER) && peek_kind(parser, 1) == TOKEN_COLON)
            {
                report_error(current(parser)->position, "a global starts with let or var: let %.*s: ...", (int)current(parser)->length, current(parser)->text);
            }
            fail_expected(parser, "a declaration (fn, type, let, var, extern or use)", "");
    }
}

// Statements

static Node* parse_block(Parser* const parser, char const* const where)
{
    if (check(parser, TOKEN_ASSIGN))
    {
        report_error(current(parser)->position, "assignment is a statement, not an expression: compare with ==");
    }
    Node* const node = new_node(parser, NODE_BLOCK, expect(parser, TOKEN_LEFT_BRACE, where)->position);
    Context const saved = enter_brackets(parser);
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        if (check(parser, TOKEN_END))
        {
            report_error(node->position, "this block has no closing }");
        }
        Node* const statement = parse_statement(parser);
        if (statement == NULL)
        {
            node->as.block.value = parser->value; // the last expression, with no ;
            parser->value = NULL;
            continue;
        }
        nodes_push(parser->arena, &node->as.block.statements, statement);
    }
    advance(parser);
    leave_brackets(parser, saved);
    return node;
}

// fn(parameters) -> T fails E { ... }: a function written in place
static Node* parse_lambda(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_LAMBDA, advance(parser)->position);
    expect(parser, TOKEN_LEFT_PARENTHESIS, "after fn in a lambda");
    Context const saved = enter_brackets(parser);
    while (!check(parser, TOKEN_RIGHT_PARENTHESIS))
    {
        nodes_push(parser->arena, &node->as.function.parameters, parse_parameter(parser));
        if (!accept(parser, TOKEN_COMMA))
        {
            break;
        }
    }
    expect(parser, TOKEN_RIGHT_PARENTHESIS, "after the parameters");
    if (accept(parser, TOKEN_ARROW))
    {
        node->as.function.result = parse_type(parser);
    }
    if (accept_word(parser, "fails"))
    {
        node->as.function.fails = parse_type(parser);
    }
    node->as.function.body = parse_block(parser, "for the lambda's body");
    leave_brackets(parser, saved);
    return node;
}

static Node* parse_unsafe(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_UNSAFE, advance(parser)->position);
    node->as.unsafe_block.body = parse_block(parser, "after unsafe");
    return node;
}

// a..b between two ends: which one it is must be written
static void refuse_bare_range(Parser const* const parser)
{
    if (check(parser, TOKEN_RANGE))
    {
        report_error(current(parser)->position, "a range says whether its end is in: a..<b leaves b out, a..=b takes it");
    }
}

// One pattern of an arm: a case's name, a constant, or a range of constants (a..=b, a..<b)
static Node* parse_pattern(Parser* const parser)
{
    Node* const start = parse_head_expression(parser, false);
    refuse_bare_range(parser);
    if (!check(parser, TOKEN_RANGE_OPEN) && !check(parser, TOKEN_RANGE_CLOSED))
    {
        return start;
    }
    Token const* const range = advance(parser);
    Node* const node = new_node(parser, NODE_PATTERN_RANGE, range->position);
    node->as.pattern_range.start = start;
    node->as.pattern_range.closed = range->kind == TOKEN_RANGE_CLOSED;
    node->as.pattern_range.end = parse_head_expression(parser, false);
    return node;
}

// match value { pattern, pattern { ... } else { ... } }, or match let name = value { ... }
static Node* parse_match(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_MATCH, advance(parser)->position);
    if (accept(parser, TOKEN_LET))
    {
        node->as.match.name = expect_name(parser, "after match let");
        expect(parser, TOKEN_ASSIGN, "after the name of match's value");
    }
    node->as.match.value = parse_head_expression(parser, false);
    expect(parser, TOKEN_LEFT_BRACE, "after match's value");
    Context const saved = enter_brackets(parser);
    while (!check(parser, TOKEN_RIGHT_BRACE))
    {
        Node* const arm = new_node(parser, NODE_MATCH_ARM, current(parser)->position);
        if (accept(parser, TOKEN_ELSE))
        {
            arm->as.arm.is_else = true;
        }
        else
        {
            while (true)
            {
                nodes_push(parser->arena, &arm->as.arm.patterns, parse_pattern(parser));
                if (!accept(parser, TOKEN_COMMA))
                {
                    break;
                }
            }
        }
        arm->as.arm.body = parse_block(parser, "for the arm (pattern { ... })");
        nodes_push(parser->arena, &node->as.match.arms, arm);
    }
    advance(parser);
    leave_brackets(parser, saved);
    return node;
}

// An assignment or an expression, without its ; (also a while's step)
static Node* parse_simple_statement(Parser* const parser)
{
    Position const position = current(parser)->position;
    Node* const expression = parse_expression(parser);
    if (is_assignment(current_kind(parser)))
    {
        Node* const node = new_node(parser, NODE_ASSIGNMENT, position);
        node->as.assignment.operation = advance(parser)->kind;
        node->as.assignment.target = expression;
        node->as.assignment.value = parse_expression(parser);
        if (is_assignment(current_kind(parser)))
        {
            report_error(current(parser)->position, "assignment is a statement, not an expression: no a = b = c");
        }
        return node;
    }
    Node* const node = new_node(parser, NODE_EXPRESSION_STATEMENT, position);
    node->as.expression_statement.expression = expression;
    return node;
}

static Token const* parse_label(Parser* const parser)
{
    if (accept(parser, TOKEN_AS))
    {
        return expect_name(parser, "after as (a loop's label)");
    }
    return NULL;
}

static Node* parse_if(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_IF, advance(parser)->position);
    node->as.if_statement.condition = parse_head_expression(parser, false);
    node->as.if_statement.then = parse_block(parser, "after the condition");
    if (accept(parser, TOKEN_ELSE))
    {
        node->as.if_statement.otherwise = check(parser, TOKEN_IF) ? parse_if(parser) : parse_block(parser, "after else");
    }
    return node;
}

static Node* parse_while(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_WHILE, advance(parser)->position);
    node->as.while_statement.condition = parse_head_expression(parser, true);
    if (check(parser, TOKEN_COLON))
    {
        report_error(current(parser)->position, "a while has no step: write it at the end of the body, or walk a range with for");
    }
    node->as.while_statement.label = parse_label(parser);
    node->as.while_statement.body = parse_block(parser, "for the loop's body");
    return node;
}

static Node* parse_for(Parser* const parser)
{
    Node* const node = new_node(parser, NODE_FOR, advance(parser)->position);
    bool writes = accept(parser, TOKEN_CARET);
    Token const* first = expect_name(parser, "after for");
    if (accept(parser, TOKEN_COMMA))
    {
        if (writes)
        {
            report_error(first->position, "an index can't be written: ^ goes on the item (for i, ^item in ...)");
        }
        node->as.for_statement.index = first;
        writes = accept(parser, TOKEN_CARET);
        first = expect_name(parser, "after the index");
    }
    node->as.for_statement.item = first;
    node->as.for_statement.writes = writes;
    if (!accept_word(parser, "in"))
    {
        fail_expected(parser, "in", "after the loop's names");
    }
    node->as.for_statement.iterable = parse_head_expression(parser, true);
    refuse_bare_range(parser);
    if (check(parser, TOKEN_RANGE_OPEN) || check(parser, TOKEN_RANGE_CLOSED))
    {
        node->as.for_statement.closed = advance(parser)->kind == TOKEN_RANGE_CLOSED;
        node->as.for_statement.end = parse_head_expression(parser, true);
    }
    if (at_word(parser, "reversed"))
    {
        if (node->as.for_statement.end == NULL)
        {
            report_error(current(parser)->position, "reversed walks a range (a..b reversed)");
        }
        advance(parser);
        node->as.for_statement.reversed = true;
    }
    node->as.for_statement.label = parse_label(parser);
    node->as.for_statement.body = parse_block(parser, "for the loop's body");
    return node;
}

static Node* parse_statement(Parser* const parser)
{
    Token const* const token = current(parser);
    switch (token->kind)
    {
        case TOKEN_LEFT_BRACE: return parse_block(parser, "");
        case TOKEN_LET:
        case TOKEN_VAR: return parse_variable(parser, false, false);
        case TOKEN_IDENTIFIER:
            if (peek_kind(parser, 1) == TOKEN_COLON)
            {
                report_error(token->position, "a declaration starts with let or var: let %.*s = ...", (int)token->length, token->text);
            }
            break;
        case TOKEN_IF: return parse_if(parser);
        case TOKEN_MATCH: return parse_match(parser);
        case TOKEN_UNSAFE: return parse_unsafe(parser);
        case TOKEN_WHILE: return parse_while(parser);
        case TOKEN_FOR: return parse_for(parser);
        case TOKEN_LOOP:
        {
            Node* const node = new_node(parser, NODE_LOOP, advance(parser)->position);
            node->as.loop_statement.label = parse_label(parser);
            node->as.loop_statement.body = parse_block(parser, "for the loop's body");
            return node;
        }
        case TOKEN_BREAK:
        case TOKEN_CONTINUE:
        {
            Node* const node = new_node(parser, token->kind == TOKEN_BREAK ? NODE_BREAK : NODE_CONTINUE, advance(parser)->position);
            if (check(parser, TOKEN_IDENTIFIER))
            {
                node->as.jump.label = advance(parser);
            }
            expect(parser, TOKEN_SEMICOLON, token->kind == TOKEN_BREAK ? "after break" : "after continue");
            return node;
        }
        case TOKEN_RETURN:
        {
            Node* const node = new_node(parser, NODE_RETURN, advance(parser)->position);
            if (!check(parser, TOKEN_SEMICOLON))
            {
                node->as.return_statement.value = parse_expression(parser);
            }
            expect(parser, TOKEN_SEMICOLON, "after return");
            return node;
        }
        case TOKEN_DEFER:
        case TOKEN_ERRDEFER:
        {
            Node* const node = new_node(parser, NODE_DEFER, advance(parser)->position);
            node->as.defer_statement.on_error = token->kind == TOKEN_ERRDEFER;
            if (check(parser, TOKEN_LEFT_BRACE))
            {
                node->as.defer_statement.body = parse_block(parser, "");
            }
            else
            {
                node->as.defer_statement.body = parse_simple_statement(parser);
                expect(parser, TOKEN_SEMICOLON, "after the deferred statement");
            }
            return node;
        }
        default:
            break;
    }
    Node* const node = parse_simple_statement(parser);
    if (node->kind == NODE_EXPRESSION_STATEMENT && check(parser, TOKEN_RIGHT_BRACE))
    {
        parser->value = node->as.expression_statement.expression; // the block's value: parse_block takes it
        return NULL;
    }
    expect(parser, TOKEN_SEMICOLON, "after the statement");
    return node;
}

Node* parse(Tokens const* const tokens, Arena* const arena)
{
    Parser parser = {.tokens = tokens, .position = 0, .arena = arena, .in_head = false, .in_loop_head = false, .value = NULL};
    Node* const file = node_new(arena, NODE_FILE, tokens->items[0].position);
    while (!check(&parser, TOKEN_END))
    {
        nodes_push(arena, &file->as.file.declarations, parse_declaration(&parser));
    }
    return file;
}
