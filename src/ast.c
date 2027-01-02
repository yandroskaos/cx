#include "ast.h"
#include "checker.h"
#include "types.h"

#include <stdio.h>
#include <string.h>

Node* node_new(Arena* const arena, NodeKind const kind, Position const position)
{
    Node* const node = arena_allocate(arena, sizeof(Node));
    node->kind = kind;
    node->position = position;
    return node;
}

void nodes_push(Arena* const arena, Nodes* const nodes, Node* const node)
{
    if (nodes->length == nodes->capacity)
    {
        size_t const capacity = nodes->capacity == 0 ? 4 : nodes->capacity * 2;
        Node** const items = arena_allocate(arena, capacity * sizeof(Node*));
        if (nodes->length > 0)
        {
            memcpy(items, nodes->items, nodes->length * sizeof(Node*));
        }
        nodes->items = items;
        nodes->capacity = capacity;
    }
    nodes->items[nodes->length] = node;
    nodes->length++;
}

void print_integer(unsigned __int128 value)
{
    char digits[40] = {0};
    size_t count = 0;
    do
    {
        digits[count] = (char)('0' + (int)(value % 10));
        count++;
        value /= 10;
    } while (value != 0);
    while (count > 0)
    {
        count--;
        putchar(digits[count]);
    }
}

void print_string_bytes(char const* const bytes, size_t const length)
{
    putchar('"');
    for (size_t index = 0; index < length; index++)
    {
        unsigned char const byte = (unsigned char)bytes[index];
        switch (byte)
        {
            case '\n': fputs("\\n", stdout); break;
            case '\t': fputs("\\t", stdout); break;
            case '\r': fputs("\\r", stdout); break;
            case '\\': fputs("\\\\", stdout); break;
            case '"': fputs("\\\"", stdout); break;
            default:
                if (byte >= 0x20 && byte < 0x7F)
                {
                    putchar(byte);
                }
                else
                {
                    printf("\\x%02X", byte);
                }
        }
    }
    putchar('"');
}

static void print_name(Token const* const token)
{
    printf("%.*s", (int)token->length, token->text);
}

static void print_node(Node const* const node, size_t const depth, char const* const label, char const* const strings);

// <T, U>
static void print_generics(Token const* const* const names, size_t const count)
{
    for (size_t index = 0; index < count; index++)
    {
        fputs(index == 0 ? "<" : ", ", stdout);
        print_name(names[index]);
    }
    fputs(count > 0 ? ">" : "", stdout);
}

static void describe_checked(Node const* const node, char* const buffer, size_t const size)
{
    char type[160] = {0};
    char value[64] = {0};
    if (node->type != NULL)
    {
        type_describe(node->type, type, sizeof type);
    }
    bool const leaf = node->kind == NODE_INTEGER || node->kind == NODE_CHARACTER || node->kind == NODE_FLOAT || node->kind == NODE_BOOLEAN;
    if (node->constant.is_known && !leaf && node->type != NULL)
    {
        if (node->type->kind == TYPE_FLOAT || node->type->kind == TYPE_UNTYPED_FLOAT)
        {
            snprintf(value, sizeof value, " = %.17g", node->constant.number);
        }
        else
        {
            __int128 const number = node->constant.integer;
            unsigned __int128 magnitude = number < 0 ? (unsigned __int128)0 - (unsigned __int128)number : (unsigned __int128)number;
            char digits[48] = {0};
            size_t count = 0;
            do
            {
                digits[count] = (char)('0' + (int)(magnitude % 10));
                count++;
                magnitude /= 10;
            } while (magnitude != 0);
            size_t used = (size_t)snprintf(value, sizeof value, " = %s", number < 0 ? "-" : "");
            while (count > 0 && used + 1 < sizeof value)
            {
                count--;
                value[used] = digits[count];
                used++;
            }
            value[used] = '\0';
        }
    }
    snprintf(buffer, size, "%s%s%s%s", node->parenthesized ? " ()" : "", node->type != NULL ? " : " : "", type, value);
}

static void print_child(Node const* const node, size_t const depth, char const* const label, char const* const strings)
{
    if (node != NULL)
    {
        print_node(node, depth, label, strings);
    }
}

static void print_children(Nodes const* const nodes, size_t const depth, char const* const strings)
{
    for (size_t index = 0; index < nodes->length; index++)
    {
        print_node(nodes->items[index], depth, NULL, strings);
    }
}

// One line: the node's kind and details (its label first, if it has one), then its children one level deeper
static void print_node(Node const* const node, size_t const depth, char const* const label, char const* const strings)
{
    for (size_t level = 0; level < depth; level++)
    {
        fputs("  ", stdout);
    }
    if (label != NULL)
    {
        printf("%s: ", label);
    }
    size_t const inner = depth + 1;
    char checked[256] = {0}; // a value's type once checked: if, match, blocks and lambdas can be values
    describe_checked(node, checked, sizeof checked);
    switch (node->kind)
    {
        case NODE_FILE:
            puts("file");
            print_children(&node->as.file.declarations, inner, strings);
            return;
        case NODE_USE:
            fputs("use ", stdout);
            for (size_t index = 0; index < node->as.use.path_length; index++)
            {
                if (index > 0)
                {
                    putchar('.');
                }
                print_name(&node->as.use.path[index]);
            }
            putchar('\n');
            return;
        case NODE_TYPE_DECLARATION:
            fputs("type ", stdout);
            print_name(node->as.type_declaration.name);
            print_generics(node->as.type_declaration.generics, node->as.type_declaration.generic_count);
            if (node->as.type_declaration.type == NULL)
            {
                puts(" opaque");
            }
            else
            {
                puts(node->as.type_declaration.is_public ? " pub" : "");
            }
            print_child(node->as.type_declaration.type, inner, NULL, strings);
            return;
        case NODE_FUNCTION:
            fputs("fn ", stdout);
            print_name(node->as.function.name);
            print_generics(node->as.function.generics, node->as.function.generic_count);
            fputs(node->as.function.is_public ? " pub" : "", stdout);
            fputs(node->as.function.is_export ? " export" : "", stdout);
            fputs(node->as.function.is_unsafe ? " unsafe" : "", stdout);
            puts(node->as.function.is_variadic ? " ..." : "");
            print_children(&node->as.function.parameters, inner, strings);
            print_child(node->as.function.result, inner, "result", strings);
            print_child(node->as.function.fails, inner, "fails", strings);
            print_child(node->as.function.body, inner, "body", strings);
            return;
        case NODE_VARIABLE:
            fputs(node->as.variable.is_mutable ? "var " : "let ", stdout);
            print_name(node->as.variable.name);
            puts(node->as.variable.is_public ? " pub" : "");
            print_child(node->as.variable.type, inner, "type", strings);
            print_child(node->as.variable.value, inner, "value", strings);
            return;
        case NODE_EXTERN:
            fputs("extern ", stdout);
            print_string_bytes(strings + node->as.extern_block.header->string.offset, node->as.extern_block.header->string.length);
            putchar('\n');
            print_children(&node->as.extern_block.declarations, inner, strings);
            return;
        case NODE_PARAMETER:
            fputs("parameter", stdout);
            fputs(node->as.parameter.is_mutable ? " var" : "", stdout);
            if (node->as.parameter.name != NULL)
            {
                putchar(' ');
                print_name(node->as.parameter.name);
            }
            putchar('\n');
            print_child(node->as.parameter.type, inner, NULL, strings);
            return;
        case NODE_FIELD:
            fputs("field ", stdout);
            print_name(node->as.field.name);
            putchar('\n');
            print_child(node->as.field.type, inner, NULL, strings);
            return;
        case NODE_TYPE_NAME:
            fputs("type name ", stdout);
            for (size_t index = 0; index < node->as.type_name.module_count; index++)
            {
                print_name(node->as.type_name.modules[index]);
                putchar('.');
            }
            print_name(node->as.type_name.name);
            putchar('\n');
            print_children(&node->as.type_name.arguments, inner, strings);
            return;
        case NODE_POINTER_TYPE:
            printf("pointer %s\n", token_kind_name(node->as.pointer_type.mark));
            print_child(node->as.pointer_type.target, inner, NULL, strings);
            return;
        case NODE_NULLABLE_TYPE:
            puts("nullable");
            print_child(node->as.nullable_type.target, inner, NULL, strings);
            return;
        case NODE_SLICE_TYPE:
            printf("slice [%s]\n", token_kind_name(node->as.slice_type.mark));
            print_child(node->as.slice_type.item, inner, NULL, strings);
            return;
        case NODE_ARRAY_TYPE:
            puts("array");
            print_child(node->as.array_type.length, inner, "length", strings);
            print_child(node->as.array_type.item, inner, "item", strings);
            return;
        case NODE_STRUCT_TYPE:
            puts("struct");
            print_children(&node->as.struct_type.fields, inner, strings);
            return;
        case NODE_ERROR_TYPE:
            puts("error");
            print_children(&node->as.error_type.names, inner, strings);
            print_children(&node->as.error_type.includes, inner, strings);
            return;
        case NODE_FUNCTION_TYPE:
            puts(node->as.function_type.is_closure ? "closure type" : "fn type");
            print_children(&node->as.function_type.parameters, inner, strings);
            print_child(node->as.function_type.result, inner, "result", strings);
            print_child(node->as.function_type.fails, inner, "fails", strings);
            return;
        case NODE_ENUM_TYPE:
            puts("enum");
            print_children(&node->as.enum_type.cases, inner, strings);
            return;
        case NODE_ENUM_CASE:
            fputs("case ", stdout);
            print_name(node->as.enum_case.name);
            putchar('\n');
            print_child(node->as.enum_case.type, inner, "type", strings);
            print_child(node->as.enum_case.value, inner, "value", strings);
            return;
        case NODE_BLOCK:
            printf("block%s\n", checked);
            print_children(&node->as.block.statements, inner, strings);
            print_child(node->as.block.value, inner, "value", strings);
            return;
        case NODE_UNSAFE:
            printf("unsafe%s\n", checked);
            print_child(node->as.unsafe_block.body, inner, NULL, strings);
            return;
        case NODE_MATCH:
            fputs("match", stdout);
            if (node->as.match.name != NULL)
            {
                putchar(' ');
                print_name(node->as.match.name);
            }
            printf("%s\n", checked);
            print_child(node->as.match.value, inner, "value", strings);
            print_children(&node->as.match.arms, inner, strings);
            return;
        case NODE_MATCH_ARM:
            puts(node->as.arm.is_else ? "else" : "arm");
            print_children(&node->as.arm.patterns, inner, strings);
            print_child(node->as.arm.body, inner, NULL, strings);
            return;
        case NODE_LAMBDA:
            fputs("lambda", stdout);
            for (size_t index = 0; index < node->as.function.capture_count; index++)
            {
                fputs(index == 0 ? " captures " : ", ", stdout);
                print_name(node->as.function.captures[index]->name);
            }
            printf("%s\n", checked);
            print_children(&node->as.function.parameters, inner, strings);
            print_child(node->as.function.result, inner, "result", strings);
            print_child(node->as.function.fails, inner, "fails", strings);
            print_child(node->as.function.body, inner, "body", strings);
            return;
        case NODE_IF:
            printf("if%s\n", checked);
            print_child(node->as.if_statement.condition, inner, "condition", strings);
            print_child(node->as.if_statement.then, inner, "then", strings);
            print_child(node->as.if_statement.otherwise, inner, "else", strings);
            return;
        case NODE_WHILE:
            fputs("while", stdout);
            if (node->as.while_statement.label != NULL)
            {
                fputs(" as ", stdout);
                print_name(node->as.while_statement.label);
            }
            putchar('\n');
            print_child(node->as.while_statement.condition, inner, "condition", strings);
            print_child(node->as.while_statement.body, inner, "body", strings);
            return;
        case NODE_FOR:
            fputs("for ", stdout);
            if (node->as.for_statement.index != NULL)
            {
                print_name(node->as.for_statement.index);
                fputs(", ", stdout);
            }
            fputs(node->as.for_statement.writes ? "^" : "", stdout);
            print_name(node->as.for_statement.item);
            fputs(node->as.for_statement.reversed ? " reversed" : "", stdout);
            if (node->as.for_statement.label != NULL)
            {
                fputs(" as ", stdout);
                print_name(node->as.for_statement.label);
            }
            putchar('\n');
            print_child(node->as.for_statement.iterable, inner, node->as.for_statement.end == NULL ? "in" : "from", strings);
            print_child(node->as.for_statement.end, inner, node->as.for_statement.closed ? "to, included" : "to", strings);
            print_child(node->as.for_statement.body, inner, "body", strings);
            return;
        case NODE_LOOP:
            fputs("loop", stdout);
            if (node->as.loop_statement.label != NULL)
            {
                fputs(" as ", stdout);
                print_name(node->as.loop_statement.label);
            }
            putchar('\n');
            print_child(node->as.loop_statement.body, inner, "body", strings);
            return;
        case NODE_BREAK:
        case NODE_CONTINUE:
            fputs(node->kind == NODE_BREAK ? "break" : "continue", stdout);
            if (node->as.jump.label != NULL)
            {
                putchar(' ');
                print_name(node->as.jump.label);
            }
            putchar('\n');
            return;
        case NODE_RETURN:
            puts("return");
            print_child(node->as.return_statement.value, inner, NULL, strings);
            return;
        case NODE_DEFER:
            puts(node->as.defer_statement.on_error ? "errdefer" : "defer");
            print_child(node->as.defer_statement.body, inner, NULL, strings);
            return;
        case NODE_ASSIGNMENT:
            printf("assign %s\n", token_kind_name(node->as.assignment.operation));
            print_child(node->as.assignment.target, inner, NULL, strings);
            print_child(node->as.assignment.value, inner, NULL, strings);
            return;
        case NODE_EXPRESSION_STATEMENT:
            puts("expression");
            print_child(node->as.expression_statement.expression, inner, NULL, strings);
            return;
        default:
            break;
    }

    // Expressions: () marks one written in parentheses; once checked, its type follows (and a constant's value,
    // for what isn't a literal)
    char parentheses[256] = {0};
    describe_checked(node, parentheses, sizeof parentheses);
    Token const* const token = node->as.leaf.token;
    switch (node->kind)
    {
        case NODE_NAME:
            fputs("name ", stdout);
            if (node->symbol != NULL && node->symbol->origin != NULL)
            {
                fputs(node->symbol->shown, stdout); // a copy of a generic: push<i32>
            }
            else
            {
                if (node->as.leaf.module != NULL)
                {
                    printf("%s.", node->as.leaf.module->name);
                }
                print_name(token);
            }
            puts(parentheses);
            return;
        case NODE_INTEGER:
        case NODE_CHARACTER:
            fputs(node->kind == NODE_INTEGER ? "integer " : "character ", stdout);
            print_integer(token->integer);
            puts(parentheses);
            return;
        case NODE_FLOAT:
            printf("float %.17g%s\n", token->number, parentheses);
            return;
        case NODE_STRING:
            fputs("string ", stdout);
            print_string_bytes(strings + token->string.offset, token->string.length);
            puts(parentheses);
            return;
        case NODE_BOOLEAN:
        case NODE_NULL:
            printf("%s%s\n", token_kind_name(token->kind), parentheses);
            return;
        case NODE_UNARY:
            printf("unary %s%s\n", token_kind_name(node->as.unary.operation), parentheses);
            print_child(node->as.unary.operand, inner, NULL, strings);
            return;
        case NODE_BINARY:
            printf("binary %s%s\n", token_kind_name(node->as.binary.operation), parentheses);
            print_child(node->as.binary.left, inner, NULL, strings);
            print_child(node->as.binary.right, inner, NULL, strings);
            return;
        case NODE_CAST:
            printf("as%s\n", parentheses);
            print_child(node->as.cast.value, inner, NULL, strings);
            print_child(node->as.cast.type, inner, "type", strings);
            return;
        case NODE_CALL:
            printf("call%s\n", parentheses);
            print_child(node->as.call.callee, inner, "callee", strings);
            print_children(&node->as.call.arguments, inner, strings);
            return;
        case NODE_INDEX:
            printf("index%s\n", parentheses);
            print_child(node->as.index.value, inner, NULL, strings);
            print_child(node->as.index.index, inner, "at", strings);
            return;
        case NODE_SLICE:
            printf("slice%s\n", parentheses);
            print_child(node->as.slice.value, inner, NULL, strings);
            print_child(node->as.slice.start, inner, "from", strings);
            print_child(node->as.slice.end, inner, node->as.slice.closed ? "to, included" : "to", strings);
            return;
        case NODE_FIELD_ACCESS:
            fputs("field access .", stdout);
            print_name(node->as.field_access.name);
            puts(parentheses);
            print_child(node->as.field_access.value, inner, NULL, strings);
            return;
        case NODE_STRUCT_LITERAL:
            fputs("struct literal ", stdout);
            for (size_t index = 0; index < node->as.struct_literal.path_length; index++)
            {
                if (index > 0)
                {
                    putchar('.');
                }
                print_name(node->as.struct_literal.path[index]);
                if (index + 1 == node->as.struct_literal.generic_at)
                {
                    fputs("<...>", stdout);
                }
            }
            fputs(node->as.struct_literal.zero_rest ? " .." : "", stdout);
            puts(parentheses);
            for (size_t index = 0; index < node->as.struct_literal.arguments.length; index++)
            {
                print_child(node->as.struct_literal.arguments.items[index], inner, "type argument", strings);
            }
            print_children(&node->as.struct_literal.fields, inner, strings);
            return;
        case NODE_FIELD_VALUE:
            fputs("value ", stdout);
            print_name(node->as.field_value.name);
            putchar('\n');
            print_child(node->as.field_value.value, inner, NULL, strings);
            return;
        case NODE_ARRAY_LITERAL:
            printf("array literal%s%s\n", node->as.array_literal.zero_rest ? " .." : "", parentheses);
            print_children(&node->as.array_literal.items, inner, strings);
            return;
        case NODE_NEW:
            printf("new%s\n", parentheses);
            print_child(node->as.new_value.value, inner, NULL, strings);
            print_child(node->as.new_value.length, inner, "length", strings);
            print_child(node->as.new_value.item, inner, "item", strings);
            return;
        case NODE_TRY:
            printf("try%s\n", parentheses);
            print_child(node->as.try_value.value, inner, NULL, strings);
            return;
        case NODE_IS:
            fputs("is ", stdout);
            print_name(node->as.is_case.name);
            puts(parentheses);
            print_child(node->as.is_case.value, inner, NULL, strings);
            return;
        case NODE_PATTERN_RANGE:
            printf("range%s%s\n", node->as.pattern_range.closed ? " ..=" : " ..<", parentheses);
            print_child(node->as.pattern_range.start, inner, NULL, strings);
            print_child(node->as.pattern_range.end, inner, NULL, strings);
            return;
        case NODE_CATCH:
            fputs("catch", stdout);
            if (node->as.catch_value.name != NULL)
            {
                putchar(' ');
                print_name(node->as.catch_value.name);
            }
            printf("%s\n", parentheses);
            print_child(node->as.catch_value.value, inner, NULL, strings);
            print_child(node->as.catch_value.fallback, inner, node->as.catch_value.name != NULL ? "block" : "fallback", strings);
            return;
        default:
            printf("(unknown node %d)\n", (int)node->kind);
            return;
    }
}

void tree_print(Node const* const node, char const* const strings)
{
    print_node(node, 0, NULL, strings);
}
