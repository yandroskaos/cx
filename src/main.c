// cx: the Cx transpiler. cx FILE.cx [-o OUT.c] writes the C for FILE.cx (to FILE.c by default) and cx.h next to it.
// To look inside: cx --tokens FILE prints its tokens, one per line; cx --tree FILE its tree, one node per line;
// cx --check FILE its checked tree, each expression with its type; cx --c FILE the C, to stdout.
#include "arena.h"
#include "ast.h"
#include "checker.h"
#include "emitter.h"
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

static void write_file(char const* const path, char const* const text)
{
    FILE* const file = fopen(path, "wb");
    if (file == NULL)
    {
        report_fatal("can't write %s", path);
    }
    size_t const length = strlen(text);
    bool const written = fwrite(text, 1, length, file) == length;
    if (fclose(file) != 0 || !written)
    {
        report_fatal("can't write %s", path);
    }
}

// path with its extension (after the last dot of its last part) changed to extension
static char* with_extension(char const* const path, char const* const extension)
{
    char const* const slash = strrchr(path, '/');
    char const* const backslash = strrchr(path, '\\');
    char const* const base = slash > backslash ? slash : backslash;
    char const* const dot = strrchr(path, '.');
    size_t const length = dot != NULL && (base == NULL || dot > base) ? (size_t)(dot - path) : strlen(path);
    char* const result = allocate(length + strlen(extension) + 1);
    memcpy(result, path, length);
    strcpy(result + length, extension);
    return result;
}

// The directory part of path (with its last separator), as a prefix for a file next to it
static char* directory_of(char const* const path)
{
    char const* const slash = strrchr(path, '/');
    char const* const backslash = strrchr(path, '\\');
    char const* const base = slash > backslash ? slash : backslash;
    size_t const length = base == NULL ? 0 : (size_t)(base - path) + 1;
    char* const result = allocate(length + 1);
    memcpy(result, path, length);
    result[length] = '\0';
    return result;
}

enum Mode
{
    MODE_BUILD,
    MODE_TOKENS,
    MODE_TREE,
    MODE_CHECK,
    MODE_C,
};
typedef enum Mode Mode;

int main(int const argc, char** const argv)
{
    Mode mode = MODE_BUILD;
    char const* source_path = NULL;
    char const* output_path = NULL;
    if (argc == 3 && argv[1][0] == '-' && argv[1][1] == '-')
    {
        char const* const modes[] = {[MODE_TOKENS] = "--tokens", [MODE_TREE] = "--tree", [MODE_CHECK] = "--check", [MODE_C] = "--c"};
        for (Mode candidate = MODE_TOKENS; candidate <= MODE_C; candidate++)
        {
            if (strcmp(argv[1], modes[candidate]) == 0)
            {
                mode = candidate;
                source_path = argv[2];
            }
        }
    }
    else if (argc == 2 && argv[1][0] != '-')
    {
        source_path = argv[1];
    }
    else if (argc == 4 && argv[1][0] != '-' && strcmp(argv[2], "-o") == 0)
    {
        source_path = argv[1];
        output_path = argv[3];
    }
    if (source_path == NULL)
    {
        fputs("usage: cx FILE.cx [-o OUT.c] | cx --tokens FILE | cx --tree FILE | cx --check FILE | cx --c FILE\n", stderr);
        return 2;
    }
    size_t length = 0;
    char* const source = read_file(source_path, &length);
    Tokens tokens = lex(source_path, source, length);
    if (mode == MODE_TOKENS)
    {
        print_tokens(&tokens);
    }
    else
    {
        Arena arena = {0};
        Node* const file = parse(&tokens, &arena);
        if (mode != MODE_TREE)
        {
            types_initialize(&arena);
            check(file, &arena, tokens.strings);
        }
        if (mode == MODE_TREE || mode == MODE_CHECK)
        {
            tree_print(file, tokens.strings);
        }
        else
        {
            char* const c = emit(file, source_path, tokens.strings, &arena);
            if (mode == MODE_C)
            {
                fputs(c, stdout);
            }
            else
            {
                char* const path = output_path != NULL ? allocate(strlen(output_path) + 1) : with_extension(source_path, ".c");
                if (output_path != NULL)
                {
                    strcpy(path, output_path);
                }
                char* const directory = directory_of(path);
                char* const header = allocate(strlen(directory) + sizeof "cx.h");
                strcpy(header, directory);
                strcat(header, "cx.h");
                write_file(path, c);
                write_file(header, runtime_header);
                free(header);
                free(directory);
                free(path);
            }
            free(c);
        }
        arena_free(&arena);
    }
    tokens_free(&tokens);
    free(source);
    return 0;
}
