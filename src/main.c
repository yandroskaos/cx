// cx: the Cx transpiler. For now: cx --tokens FILE prints the tokens of FILE, one per line.
#include "lexer.h"
#include "report.h"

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

static void print_integer(unsigned __int128 value)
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

// The bytes as a Cx string literal: printable ASCII as it is, the rest escaped
static void print_string(char const* const bytes, size_t const length)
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
                print_string(tokens->strings + token->string.offset, token->string.length);
                break;
            default:
                break;
        }
        putchar('\n');
    }
}

int main(int const argc, char** const argv)
{
    if (argc != 3 || strcmp(argv[1], "--tokens") != 0)
    {
        fputs("usage: cx --tokens FILE\n", stderr);
        return 2;
    }
    size_t length = 0;
    char* const source = read_file(argv[2], &length);
    Tokens tokens = lex(argv[2], source, length);
    print_tokens(&tokens);
    tokens_free(&tokens);
    free(source);
    return 0;
}
