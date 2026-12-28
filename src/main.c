// cx: the Cx transpiler. cx FILE.cx [-o OUT.c] writes the C for FILE.cx (to FILE.c by default) and cx.h next to it.
// --assign-frees: an owner written into a place that may still own frees what was there (C++'s move assignment),
// instead of checking that it's empty when the program runs.
// FILE is the program's root: the modules it uses (use lexer; is lexer.cx next to it) are read too.
// To look inside: cx --tokens FILE prints its tokens, one per line; cx --tree FILE its tree, one node per line (the
// file alone); cx --check FILE the checked tree of every module, each expression with its type; cx --c FILE the C.
#include "arena.h"
#include "ast.h"
#include "checker.h"
#include "emitter.h"
#include "lexer.h"
#include "parser.h"
#include "program.h"
#include "report.h"
#include "types.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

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

// Writes text to path only if the file doesn't hold it already: make then rebuilds only what changed
static void update_file(char const* const path, char const* const text)
{
    size_t length = 0;
    char* const existing = read_file(path, &length);
    bool const same = existing != NULL && length == strlen(text) && memcmp(existing, text, length) == 0;
    free(existing);
    if (!same)
    {
        write_file(path, text);
    }
}

// Every folder of path, but its file's, made if it isn't there
static void make_folders(char const* const path)
{
    char* const copy = allocate(strlen(path) + 1);
    strcpy(copy, path);
    for (char* at = copy + 1; *at != '\0'; at++)
    {
        if (*at == '/' || *at == '\\')
        {
            char const separator = *at;
            *at = '\0';
#ifdef _WIN32
            _mkdir(copy);
#else
            mkdir(copy, 0777);
#endif
            *at = separator;
        }
    }
    free(copy);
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

int main(int const given_count, char** const given)
{
    // Options first: --assign-frees (an owner written where one may still be frees it, instead of checking)
    int argc = given_count;
    char** argv = given;
    while (argc > 1 && strcmp(argv[1], "--assign-frees") == 0)
    {
        emitter_assign_frees(true);
        argv++;
        argc--;
        argv[0] = given[0];
    }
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
        fputs("usage: cx [--assign-frees] FILE.cx [-o OUT.c] | cx --tokens FILE | cx --tree FILE | cx --check FILE | cx --c FILE\n", stderr);
        return 2;
    }
    if (mode == MODE_TOKENS)
    {
        size_t length = 0;
        char* const source = read_file(source_path, &length);
        if (source == NULL)
        {
            report_fatal("can't open %s", source_path);
        }
        Tokens tokens = lex(source_path, source, length);
        print_tokens(&tokens);
        tokens_free(&tokens);
        free(source);
    }
    else
    {
        Arena arena = {0};
        Program program = program_load(source_path, &arena, mode != MODE_TREE); // --tree: the file's syntax alone
        if (mode != MODE_TREE)
        {
            types_initialize(&arena);
            check(&program, &arena);
        }
        if (mode == MODE_TREE || mode == MODE_CHECK)
        {
            // Every module (--check), each after its name when there's more than one
            for (size_t index = 0; index < program.count; index++)
            {
                if (program.count > 1)
                {
                    printf("// module %s\n", program.modules[index]->name);
                }
                tree_print(program.modules[index]->file, program.strings);
                // Then the copies of its generics (--check), each after its name
                Nodes const* const instances = &program.modules[index]->instances;
                for (size_t copy = 0; copy < instances->length; copy++)
                {
                    printf("// copy %s\n", instances->items[copy]->symbol->shown);
                    tree_print(instances->items[copy], program.strings);
                }
            }
        }
        else if (program.count > 1 && mode == MODE_C)
        {
            // Every file, each after its name
            Outputs outputs = emit_program(&program, &arena);
            for (size_t index = 0; index < outputs.count; index++)
            {
                if (strcmp(outputs.files[index].path, "cx.h") != 0)
                {
                    printf("%s// file %s\n", index == 0 ? "" : "\n", outputs.files[index].path);
                    fputs(outputs.files[index].text, stdout);
                }
            }
            outputs_free(&outputs);
        }
        else if (program.count > 1)
        {
            // -o DIR, or the root's folder: the files keep the modules' folders
            Outputs outputs = emit_program(&program, &arena);
            char const* const folder = output_path != NULL ? output_path : program.directory;
            for (size_t index = 0; index < outputs.count; index++)
            {
                char* const path = allocate(strlen(folder) + strlen(outputs.files[index].path) + 2);
                bool const separate = folder[0] != '\0' && folder[strlen(folder) - 1] != '/' && folder[strlen(folder) - 1] != '\\';
                sprintf(path, "%s%s%s", folder, separate ? "/" : "", outputs.files[index].path);
                make_folders(path);
                update_file(path, outputs.files[index].text);
                free(path);
            }
            outputs_free(&outputs);
        }
        else
        {
            Node const* const file = program.modules[0]->file;
            char* const c = emit(file, &program.modules[0]->instances, source_path, program.strings, &arena);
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
                update_file(path, c);
                update_file(header, runtime_header);
                free(header);
                free(directory);
                free(path);
            }
            free(c);
        }
        program_free(&program);
        arena_free(&arena);
    }
    return 0;
}
