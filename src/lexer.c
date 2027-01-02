// The lexer: Cx source to tokens (see lexer.h). The source must be UTF-8; outside strings and comments only
// ASCII is allowed. Comments are // to the end of the line.
#include "lexer.h"

#include <stdlib.h>
#include <string.h>

struct Lexer
{
    char const* file;
    char const* source;
    size_t length;
    size_t position; // the next byte to read
    size_t line;
    size_t column;
    Tokens tokens;
};
typedef struct Lexer Lexer;

static char const* const kind_names[TOKEN_KIND_COUNT] = {
    [TOKEN_END] = "end",
    [TOKEN_IDENTIFIER] = "identifier",
    [TOKEN_INTEGER] = "integer",
    [TOKEN_FLOAT] = "float",
    [TOKEN_CHARACTER] = "character",
    [TOKEN_STRING] = "string",
    [TOKEN_AS] = "as",
    [TOKEN_BREAK] = "break",
    [TOKEN_CATCH] = "catch",
    [TOKEN_CONTINUE] = "continue",
    [TOKEN_DEFER] = "defer",
    [TOKEN_ELSE] = "else",
    [TOKEN_ENUM] = "enum",
    [TOKEN_ERRDEFER] = "errdefer",
    [TOKEN_EXTERN] = "extern",
    [TOKEN_FALSE] = "false",
    [TOKEN_FN] = "fn",
    [TOKEN_FOR] = "for",
    [TOKEN_IF] = "if",
    [TOKEN_IS] = "is",
    [TOKEN_LET] = "let",
    [TOKEN_LOOP] = "loop",
    [TOKEN_MATCH] = "match",
    [TOKEN_NULL] = "null",
    [TOKEN_PUB] = "pub",
    [TOKEN_RETURN] = "return",
    [TOKEN_STRUCT] = "struct",
    [TOKEN_TRUE] = "true",
    [TOKEN_TRY] = "try",
    [TOKEN_UNSAFE] = "unsafe",
    [TOKEN_VAR] = "var",
    [TOKEN_WHILE] = "while",
    [TOKEN_PLUS] = "+",
    [TOKEN_MINUS] = "-",
    [TOKEN_STAR] = "*",
    [TOKEN_SLASH] = "/",
    [TOKEN_PERCENT] = "%",
    [TOKEN_AS_WRAP] = "as%",
    [TOKEN_PLUS_WRAP] = "+%",
    [TOKEN_MINUS_WRAP] = "-%",
    [TOKEN_STAR_WRAP] = "*%",
    [TOKEN_AMPERSAND] = "&",
    [TOKEN_BAR] = "|",
    [TOKEN_CARET] = "^",
    [TOKEN_TILDE] = "~",
    [TOKEN_BANG] = "!",
    [TOKEN_SHIFT_LEFT] = "<<",
    [TOKEN_SHIFT_RIGHT] = ">>",
    [TOKEN_AND] = "&&",
    [TOKEN_OR] = "||",
    [TOKEN_EQUAL] = "==",
    [TOKEN_NOT_EQUAL] = "!=",
    [TOKEN_LESS] = "<",
    [TOKEN_LESS_EQUAL] = "<=",
    [TOKEN_GREATER] = ">",
    [TOKEN_GREATER_EQUAL] = ">=",
    [TOKEN_ASSIGN] = "=",
    [TOKEN_PLUS_ASSIGN] = "+=",
    [TOKEN_MINUS_ASSIGN] = "-=",
    [TOKEN_STAR_ASSIGN] = "*=",
    [TOKEN_SLASH_ASSIGN] = "/=",
    [TOKEN_PERCENT_ASSIGN] = "%=",
    [TOKEN_AMPERSAND_ASSIGN] = "&=",
    [TOKEN_BAR_ASSIGN] = "|=",
    [TOKEN_CARET_ASSIGN] = "^=",
    [TOKEN_SHIFT_LEFT_ASSIGN] = "<<=",
    [TOKEN_SHIFT_RIGHT_ASSIGN] = ">>=",
    [TOKEN_PLUS_WRAP_ASSIGN] = "+%=",
    [TOKEN_MINUS_WRAP_ASSIGN] = "-%=",
    [TOKEN_STAR_WRAP_ASSIGN] = "*%=",
    [TOKEN_ARROW] = "->",
    [TOKEN_DOT] = ".",
    [TOKEN_RANGE] = "..",
    [TOKEN_RANGE_OPEN] = "..<",
    [TOKEN_RANGE_CLOSED] = "..=",
    [TOKEN_ELLIPSIS] = "...",
    [TOKEN_COMMA] = ",",
    [TOKEN_SEMICOLON] = ";",
    [TOKEN_COLON] = ":",
    [TOKEN_QUESTION] = "?",
    [TOKEN_AT] = "@",
    [TOKEN_LEFT_PARENTHESIS] = "(",
    [TOKEN_RIGHT_PARENTHESIS] = ")",
    [TOKEN_LEFT_BRACE] = "{",
    [TOKEN_RIGHT_BRACE] = "}",
    [TOKEN_LEFT_BRACKET] = "[",
    [TOKEN_RIGHT_BRACKET] = "]",
};

char const* token_kind_name(TokenKind const kind)
{
    return kind_names[kind];
}

static bool is_letter(int const byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '_';
}

static bool is_digit(int const byte)
{
    return byte >= '0' && byte <= '9';
}

static int digit_value(int const byte)
{
    if (is_digit(byte))
    {
        return byte - '0';
    }
    if (byte >= 'a' && byte <= 'f')
    {
        return byte - 'a' + 10;
    }
    if (byte >= 'A' && byte <= 'F')
    {
        return byte - 'A' + 10;
    }
    return -1;
}

// The byte offset bytes ahead, or 0 past the end
static int peek(Lexer const* const lexer, size_t const offset)
{
    if (lexer->position + offset >= lexer->length)
    {
        return 0;
    }
    return (unsigned char)lexer->source[lexer->position + offset];
}

static bool at_end(Lexer const* const lexer)
{
    return lexer->position >= lexer->length;
}

static Position here(Lexer const* const lexer)
{
    return (Position){.file = lexer->file, .line = lexer->line, .column = lexer->column};
}

// Consumes one byte. Columns count characters: a UTF-8 continuation byte doesn't move them.
static void advance(Lexer* const lexer)
{
    int const byte = peek(lexer, 0);
    lexer->position++;
    if (byte == '\n')
    {
        lexer->line++;
        lexer->column = 1;
    }
    else if ((byte & 0xC0) != 0x80)
    {
        lexer->column++;
    }
}

// Every byte of the file must be UTF-8: overlong forms and surrogates refused
static void check_utf8(char const* const file, char const* const source, size_t const length)
{
    Position position = {.file = file, .line = 1, .column = 1};
    size_t index = 0;
    while (index < length)
    {
        unsigned char const first = (unsigned char)source[index];
        size_t size = 0;
        uint32_t minimum = 0;
        uint32_t code = 0;
        if (first < 0x80)
        {
            size = 1;
            code = first;
        }
        else if ((first & 0xE0) == 0xC0)
        {
            size = 2;
            minimum = 0x80;
            code = first & 0x1F;
        }
        else if ((first & 0xF0) == 0xE0)
        {
            size = 3;
            minimum = 0x800;
            code = first & 0x0F;
        }
        else if ((first & 0xF8) == 0xF0)
        {
            size = 4;
            minimum = 0x10000;
            code = first & 0x07;
        }
        else
        {
            report_error(position, "this file isn't valid UTF-8");
        }
        if (index + size > length)
        {
            report_error(position, "this file isn't valid UTF-8");
        }
        for (size_t next = 1; next < size; next++)
        {
            unsigned char const byte = (unsigned char)source[index + next];
            if ((byte & 0xC0) != 0x80)
            {
                report_error(position, "this file isn't valid UTF-8");
            }
            code = (code << 6) | (byte & 0x3F);
        }
        if (size > 1 && (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)))
        {
            report_error(position, "this file isn't valid UTF-8");
        }
        if (first == '\n')
        {
            position.line++;
            position.column = 1;
        }
        else
        {
            position.column++;
        }
        index += size;
    }
}

static void push_token(Lexer* const lexer, Token const token)
{
    Tokens* const tokens = &lexer->tokens;
    if (tokens->length == tokens->capacity)
    {
        tokens->capacity = tokens->capacity == 0 ? 256 : tokens->capacity * 2;
        tokens->items = reallocate(tokens->items, tokens->capacity * sizeof(Token));
    }
    tokens->items[tokens->length] = token;
    tokens->length++;
}

static void push_string_byte(Lexer* const lexer, unsigned char const byte)
{
    Tokens* const tokens = &lexer->tokens;
    if (tokens->strings_length == tokens->strings_capacity)
    {
        tokens->strings_capacity = tokens->strings_capacity == 0 ? 1024 : tokens->strings_capacity * 2;
        tokens->strings = reallocate(tokens->strings, tokens->strings_capacity);
    }
    tokens->strings[tokens->strings_length] = (char)byte;
    tokens->strings_length++;
}

static void push_utf8(Lexer* const lexer, uint32_t const code)
{
    if (code < 0x80)
    {
        push_string_byte(lexer, (unsigned char)code);
    }
    else if (code < 0x800)
    {
        push_string_byte(lexer, (unsigned char)(0xC0 | (code >> 6)));
        push_string_byte(lexer, (unsigned char)(0x80 | (code & 0x3F)));
    }
    else if (code < 0x10000)
    {
        push_string_byte(lexer, (unsigned char)(0xE0 | (code >> 12)));
        push_string_byte(lexer, (unsigned char)(0x80 | ((code >> 6) & 0x3F)));
        push_string_byte(lexer, (unsigned char)(0x80 | (code & 0x3F)));
    }
    else
    {
        push_string_byte(lexer, (unsigned char)(0xF0 | (code >> 18)));
        push_string_byte(lexer, (unsigned char)(0x80 | ((code >> 12) & 0x3F)));
        push_string_byte(lexer, (unsigned char)(0x80 | ((code >> 6) & 0x3F)));
        push_string_byte(lexer, (unsigned char)(0x80 | (code & 0x3F)));
    }
}

// Spaces, tabs, line ends and // comments
static void skip_blank(Lexer* const lexer)
{
    while (!at_end(lexer))
    {
        int const byte = peek(lexer, 0);
        if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n')
        {
            advance(lexer);
        }
        else if (byte == '/' && peek(lexer, 1) == '/')
        {
            while (!at_end(lexer) && peek(lexer, 0) != '\n')
            {
                advance(lexer);
            }
        }
        else
        {
            return;
        }
    }
}

static void lex_word(Lexer* const lexer, Token* const token)
{
    while (is_letter(peek(lexer, 0)) || is_digit(peek(lexer, 0)))
    {
        advance(lexer);
    }
    size_t const length = lexer->position - (size_t)(token->text - lexer->source);
    token->kind = TOKEN_IDENTIFIER;
    for (int kind = TOKEN_AS; kind <= TOKEN_WHILE; kind++)
    {
        char const* const name = kind_names[kind];
        if (strlen(name) == length && memcmp(name, token->text, length) == 0)
        {
            token->kind = (TokenKind)kind;
            if (kind == TOKEN_AS && peek(lexer, 0) == '%')
            {
                advance(lexer); // as%: a conversion that cuts bits on purpose
                token->kind = TOKEN_AS_WRAP;
            }
            return;
        }
    }
}

// At a _ in a number: it must sit between two digits of the base (1_000, 0xFFFF_FFFF)
static void lex_separator(Lexer* const lexer, size_t const count, int const base)
{
    int const next = digit_value(peek(lexer, 1));
    if (count == 0 || next < 0 || next >= base)
    {
        report_error(here(lexer), "a _ in a number goes between two digits: 1_000, 0xFFFF_FFFF");
    }
    advance(lexer);
}

// Decimal digits, with _ between them: a fraction's or an exponent's
static void skip_digits(Lexer* const lexer)
{
    size_t count = 0;
    while (is_digit(peek(lexer, 0)) || peek(lexer, 0) == '_')
    {
        if (peek(lexer, 0) == '_')
        {
            lex_separator(lexer, count, 10);
            continue;
        }
        advance(lexer);
        count++;
    }
}

// Digits of the given base into an exact value (at most 128 bits), with _ between them
static unsigned __int128 lex_digits(Lexer* const lexer, Token const* const token, int const base)
{
    unsigned __int128 const maximum = ~(unsigned __int128)0;
    unsigned __int128 value = 0;
    size_t count = 0;
    while (true)
    {
        if (peek(lexer, 0) == '_')
        {
            lex_separator(lexer, count, base);
            continue;
        }
        int const digit = digit_value(peek(lexer, 0));
        if (digit < 0 || digit >= base)
        {
            break;
        }
        if (value > (maximum - (unsigned)digit) / (unsigned)base)
        {
            report_error(token->position, "this number doesn't fit in 128 bits");
        }
        value = value * (unsigned)base + (unsigned)digit;
        count++;
        advance(lexer);
    }
    if (count == 0)
    {
        report_error(token->position, "a number needs digits after its base: 0x1F, 0b101");
    }
    return value;
}

static void lex_number(Lexer* const lexer, Token* const token)
{
    token->kind = TOKEN_INTEGER;
    int const second = peek(lexer, 1);
    if (peek(lexer, 0) == '0' && (second == 'x' || second == 'X' || second == 'b' || second == 'B'))
    {
        advance(lexer);
        advance(lexer);
        token->integer = lex_digits(lexer, token, second == 'x' || second == 'X' ? 16 : 2);
    }
    else
    {
        if (peek(lexer, 0) == '0' && is_digit(second))
        {
            report_error(token->position, "a number can't start with 0 (C would read it as octal): write it without");
        }
        token->integer = lex_digits(lexer, token, 10);
        // A fraction needs a digit after the dot: 0..n is 0, then a range
        bool const fraction = peek(lexer, 0) == '.' && is_digit(peek(lexer, 1));
        if (fraction)
        {
            advance(lexer);
            skip_digits(lexer);
        }
        int const mark = peek(lexer, 0);
        if (mark == 'e' || mark == 'E')
        {
            size_t const sign = peek(lexer, 1) == '+' || peek(lexer, 1) == '-' ? 1 : 0;
            if (!is_digit(peek(lexer, 1 + sign)))
            {
                report_error(here(lexer), "an exponent needs digits: 1e9, 2.5e-3");
            }
            advance(lexer);
            if (sign == 1)
            {
                advance(lexer);
            }
            skip_digits(lexer);
            token->kind = TOKEN_FLOAT;
        }
        if (fraction)
        {
            token->kind = TOKEN_FLOAT;
        }
        if (token->kind == TOKEN_FLOAT)
        {
            // strtod reads it without its separators
            size_t const length = lexer->position - (size_t)(token->text - lexer->source);
            char* const text = allocate(length + 1);
            size_t used = 0;
            for (size_t index = 0; index < length; index++)
            {
                if (token->text[index] != '_')
                {
                    text[used] = token->text[index];
                    used++;
                }
            }
            text[used] = '\0';
            token->number = strtod(text, NULL);
            free(text);
            token->integer = 0;
        }
    }
    if (is_letter(peek(lexer, 0)) || is_digit(peek(lexer, 0)))
    {
        report_error(here(lexer), "numbers take no suffix: give the type in the declaration, or use as (5 as u8)");
    }
}

// At a backslash: one escape. A byte (\xFF) sets *byte; a character (\n, \u{E9}) gives its code point.
static uint32_t lex_escape(Lexer* const lexer, bool* const byte)
{
    Position const position = here(lexer);
    advance(lexer);
    int const letter = peek(lexer, 0);
    *byte = false;
    if (at_end(lexer) || letter == '\n')
    {
        report_error(position, "an escape needs a letter after the backslash");
    }
    advance(lexer);
    switch (letter)
    {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case '\\': return '\\';
        case '"': return '"';
        case '\'': return '\'';
        case '0':
            if (is_digit(peek(lexer, 0)))
            {
                report_error(position, "no octal escapes (C would read \\0%c... as one): write \\x.. for a byte", peek(lexer, 0));
            }
            return 0;
        case 'x':
        {
            int const high = digit_value(peek(lexer, 0));
            int const low = digit_value(peek(lexer, 1));
            if (high < 0 || low < 0)
            {
                report_error(position, "\\x takes two hexadecimal digits: \\x0A");
            }
            advance(lexer);
            advance(lexer);
            *byte = true;
            return (uint32_t)(high * 16 + low);
        }
        case 'u':
        {
            if (peek(lexer, 0) != '{')
            {
                report_error(position, "\\u takes a code point in braces: \\u{1F600}");
            }
            advance(lexer);
            uint32_t code = 0;
            size_t count = 0;
            while (digit_value(peek(lexer, 0)) >= 0 && count < 6)
            {
                code = code * 16 + (uint32_t)digit_value(peek(lexer, 0));
                count++;
                advance(lexer);
            }
            if (count == 0 || peek(lexer, 0) != '}')
            {
                report_error(position, "\\u takes one to six hexadecimal digits in braces: \\u{1F600}");
            }
            advance(lexer);
            if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
            {
                report_error(position, "\\u{%X} isn't a Unicode code point", code);
            }
            return code;
        }
        default:
            report_error(position, "unknown escape: \\n \\t \\r \\\\ \\\" \\' \\0 \\xFF and \\u{...} are the escapes (no octal)");
    }
}

static void lex_character(Lexer* const lexer, Token* const token)
{
    advance(lexer);
    int const byte = peek(lexer, 0);
    if (byte == '\'')
    {
        report_error(token->position, "a character literal holds one character");
    }
    if (byte == '\\')
    {
        bool is_byte = false;
        token->integer = lex_escape(lexer, &is_byte);
    }
    else if (byte >= 0x80)
    {
        report_error(token->position, "a character literal holds one ASCII character: write the code point ('\\u{...}') or the byte (0x..)");
    }
    else if (byte < 0x20 || byte == 0x7F)
    {
        report_error(token->position, "a character literal can't hold a control character: use an escape ('\\n', '\\x00')");
    }
    else
    {
        token->integer = (unsigned)byte;
        advance(lexer);
    }
    if (peek(lexer, 0) != '\'')
    {
        report_error(token->position, "a character literal holds one character: use \"...\" for text");
    }
    advance(lexer);
    token->kind = TOKEN_CHARACTER;
}

static void lex_string(Lexer* const lexer, Token* const token)
{
    advance(lexer);
    token->kind = TOKEN_STRING;
    token->string.offset = lexer->tokens.strings_length;
    while (true)
    {
        int const byte = peek(lexer, 0);
        if (at_end(lexer) || byte == '\n' || byte == '\r')
        {
            report_error(token->position, "this string has no closing quote on its line (\\\\ lines are for text on several lines)");
        }
        if (byte == '"')
        {
            advance(lexer);
            break;
        }
        if (byte == '\\')
        {
            bool is_byte = false;
            uint32_t const code = lex_escape(lexer, &is_byte);
            if (is_byte)
            {
                push_string_byte(lexer, (unsigned char)code);
            }
            else
            {
                push_utf8(lexer, code);
            }
        }
        else
        {
            push_string_byte(lexer, (unsigned char)byte);
            advance(lexer);
        }
    }
    token->string.length = lexer->tokens.strings_length - token->string.offset;
}

// A run of lines each starting with \\ (after their indentation): each gives the rest of its line, raw, and the
// lines are joined with \n (none after the last)
static void lex_lines(Lexer* const lexer, Token* const token)
{
    token->kind = TOKEN_STRING;
    token->string.offset = lexer->tokens.strings_length;
    while (true)
    {
        advance(lexer);
        advance(lexer);
        while (!at_end(lexer) && peek(lexer, 0) != '\n' && !(peek(lexer, 0) == '\r' && peek(lexer, 1) == '\n'))
        {
            push_string_byte(lexer, (unsigned char)peek(lexer, 0));
            advance(lexer);
        }
        if (at_end(lexer))
        {
            break;
        }
        size_t const newline = peek(lexer, 0) == '\r' ? 2 : 1;
        size_t indentation = 0;
        while (peek(lexer, newline + indentation) == ' ' || peek(lexer, newline + indentation) == '\t')
        {
            indentation++;
        }
        if (peek(lexer, newline + indentation) != '\\' || peek(lexer, newline + indentation + 1) != '\\')
        {
            break;
        }
        for (size_t skipped = 0; skipped < newline + indentation; skipped++)
        {
            advance(lexer);
        }
        push_string_byte(lexer, '\n');
    }
    token->string.length = lexer->tokens.strings_length - token->string.offset;
}

// The longest operator or punctuation at the current position, or TOKEN_END if none
static TokenKind lex_punctuation(Lexer* const lexer)
{
    TokenKind best = TOKEN_END;
    size_t best_length = 0;
    for (int kind = TOKEN_PLUS; kind < TOKEN_KIND_COUNT; kind++)
    {
        char const* const text = kind_names[kind];
        size_t const length = strlen(text);
        if (length > best_length && lexer->position + length <= lexer->length && memcmp(text, lexer->source + lexer->position, length) == 0)
        {
            best = (TokenKind)kind;
            best_length = length;
        }
    }
    for (size_t consumed = 0; consumed < best_length; consumed++)
    {
        advance(lexer);
    }
    return best;
}

Tokens lex(char const* const file, char const* const source, size_t const length)
{
    check_utf8(file, source, length);
    Lexer lexer = {.file = file, .source = source, .length = length, .position = 0, .line = 1, .column = 1, .tokens = {0}};
    while (true)
    {
        skip_blank(&lexer);
        Token token = {.kind = TOKEN_END, .position = here(&lexer), .text = source + lexer.position, .length = 0, .integer = 0, .number = 0, .string = {0}};
        if (at_end(&lexer))
        {
            push_token(&lexer, token);
            return lexer.tokens;
        }
        int const byte = peek(&lexer, 0);
        if (is_letter(byte))
        {
            lex_word(&lexer, &token);
        }
        else if (is_digit(byte))
        {
            lex_number(&lexer, &token);
        }
        else if (byte == '\'')
        {
            lex_character(&lexer, &token);
        }
        else if (byte == '"')
        {
            lex_string(&lexer, &token);
        }
        else if (byte == '\\' && peek(&lexer, 1) == '\\')
        {
            lex_lines(&lexer, &token);
        }
        else
        {
            token.kind = lex_punctuation(&lexer);
            if (token.kind == TOKEN_END)
            {
                if (byte >= 0x80)
                {
                    report_error(token.position, "outside strings and comments, only ASCII is allowed");
                }
                if (byte == '\\')
                {
                    report_error(token.position, "a backslash alone means nothing here (\\\\ starts a line of text)");
                }
                report_error(token.position, "unexpected character '%c'", byte);
            }
        }
        token.length = lexer.position - (size_t)(token.text - source);
        push_token(&lexer, token);
    }
}

void tokens_free(Tokens* const tokens)
{
    free(tokens->items);
    free(tokens->strings);
    *tokens = (Tokens){0};
}
