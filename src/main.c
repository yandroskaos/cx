// cx: the Cx transpiler. For now: cx --tokens FILE prints the tokens of FILE, one per line; cx --tree FILE its
// tree, one node per line; cx --check FILE its checked tree, each expression with its type.
#include "arena.h"
#include "ast.h"
#include "checker.h"
#include "lexer.h"
#include "parser.h"
#include "report.h"
#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The whole file, in binary (line ends are the lexer's business); *length gets its size
static char* read_file(char const* const path, size_t* const length)
{
    FILE* const file = fopen(path, "rb");
    if (file == NULL)
    {
        report_fatal("can't open %s", path);
    }
    size_t capacity = 4096;
    size_t used = 0;
    char* text = allocate(capacity);
    while (true)
    {
        if (used == capacity)
        {
            capacity *= 2;
            text = reallocate(text, capacity);
        }
        size_t const read = fread(text + used, 1, capacity - used, file);
        if (read == 0)
        {
            break;
        }
        used += read;
    }
    if (ferror(file))
    {
        report_fatal("can't read %s", path);
    }
    fclose(file);
    *length = used;
    return text;
}

static void print_tokens(Tokens const* const tokens)
{
    for (size_t index = 0; index < tokens->length; index++)
    {
        Token const* const token = &tokens->items[index];
        printf("%zu:%zu %s", token->position.line, token->position.column, token_kind_name(token->kind));
        switch (token->kind)
        {
            case TOKEN_IDENTIFIER:
                printf(" %.*s", (int)token->length, token->text);
                break;
            case TOKEN_INTEGER:
            case TOKEN_CHARACTER:
                putchar(' ');
                print_integer(token->integer);
                break;
            case TOKEN_FLOAT:
                printf(" %.17g", token->number);
                break;
            case TOKEN_STRING:
                putchar(' ');
                print_string_bytes(tokens->strings + token->string.offset, token->string.length);
                break;
            default:
                break;
        }
        putchar('\n');
    }
}

int main(int const argc, char** const argv)
{
    bool const tokens_mode = argc == 3 && strcmp(argv[1], "--tokens") == 0;
    bool const tree_mode = argc == 3 && strcmp(argv[1], "--tree") == 0;
    bool const check_mode = argc == 3 && strcmp(argv[1], "--check") == 0;
    if (!tokens_mode && !tree_mode && !check_mode)
    {
        fputs("usage: cx --tokens FILE | cx --tree FILE | cx --check FILE\n", stderr);
        return 2;
    }
    size_t length = 0;
    char* const source = read_file(argv[2], &length);
    Tokens tokens = lex(argv[2], source, length);
    if (tokens_mode)
    {
        print_tokens(&tokens);
    }
    else
    {
        Arena arena = {0};
        Node* const file = parse(&tokens, &arena);
        if (check_mode)
        {
            types_initialize(&arena);
            check(file, &arena, tokens.strings);
        }
        tree_print(file, tokens.strings);
        arena_free(&arena);
    }
    tokens_free(&tokens);
    free(source);
    return 0;
}
