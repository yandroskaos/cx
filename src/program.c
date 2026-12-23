#include "program.h"
#include "parser.h"
#include "report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char* read_file(char const* const path, size_t* const length)
{
    FILE* const file = fopen(path, "rb");
    if (file == NULL)
    {
        return NULL;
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

static char* copy_text(char const* const text, size_t const length)
{
    char* const result = allocate(length + 1);
    memcpy(result, text, length);
    result[length] = '\0';
    return result;
}

// names joined by separator: numbers.checked, numbers/checked
static char* join(Token const* const names, size_t const count, char const separator)
{
    size_t length = 0;
    for (size_t index = 0; index < count; index++)
    {
        length += names[index].length + 1;
    }
    char* const result = allocate(length + 1);
    size_t used = 0;
    for (size_t index = 0; index < count; index++)
    {
        if (index > 0)
        {
            result[used] = separator;
            used++;
        }
        memcpy(result + used, names[index].text, names[index].length);
        used += names[index].length;
    }
    result[used] = '\0';
    return result;
}

// Reads, lexes and parses one module; its string literals join the program's
static void load(Program* const program, Arena* const arena, Module* const module, Position const* const used_at)
{
    size_t length = 0;
    module->source = read_file(module->path, &length);
    if (module->source == NULL && used_at != NULL)
    {
        report_error(*used_at, "no module %s: %s isn't there", module->name, module->path);
    }
    if (module->source == NULL)
    {
        report_fatal("can't open %s", module->path);
    }
    module->tokens = lex(module->path, module->source, length);
    Tokens* const tokens = &module->tokens;
    size_t const base = program->strings_length;
    program->strings = reallocate(program->strings, base + tokens->strings_length + 1);
    if (tokens->strings_length > 0)
    {
        memcpy(program->strings + base, tokens->strings, tokens->strings_length);
    }
    program->strings_length += tokens->strings_length;
    for (size_t index = 0; index < tokens->length; index++)
    {
        if (tokens->items[index].kind == TOKEN_STRING)
        {
            tokens->items[index].string.offset += base;
        }
    }
    module->file = parse(tokens, arena);
}

static void add(Program* const program, Module* const module)
{
    if (program->count == program->capacity)
    {
        program->capacity = program->capacity == 0 ? 8 : program->capacity * 2;
        program->modules = reallocate(program->modules, program->capacity * sizeof(Module*));
    }
    program->modules[program->count] = module;
    program->count++;
}

Program program_load(char const* const root_path, Arena* const arena, bool const follow)
{
    Program program = {0};
    program.strings = allocate(1);
    char const* const slash = strrchr(root_path, '/');
    char const* const backslash = strrchr(root_path, '\\');
    char const* const separator = slash > backslash ? slash : backslash;
    size_t const directory_length = separator == NULL ? 0 : (size_t)(separator - root_path) + 1;
    program.directory = copy_text(root_path, directory_length);
    char const* const file_name = root_path + directory_length;
    char const* const dot = strrchr(file_name, '.');
    size_t const name_length = dot != NULL ? (size_t)(dot - file_name) : strlen(file_name);
    Module* const root = allocate(sizeof(Module));
    *root = (Module){.name = copy_text(file_name, name_length), .is_root = true, .path = copy_text(root_path, strlen(root_path))};
    root->last = root->name;
    root->relative = root->name;
    add(&program, root);
    load(&program, arena, root, NULL);
    // Every use of every module loaded, until none is new
    for (size_t loaded = 0; follow && loaded < program.count; loaded++)
    {
        Nodes const* const declarations = &program.modules[loaded]->file->as.file.declarations;
        for (size_t index = 0; index < declarations->length; index++)
        {
            Node const* const use = declarations->items[index];
            if (use->kind != NODE_USE || program_find(&program, use->as.use.path, use->as.use.path_length) != NULL)
            {
                continue;
            }
            Module* const module = allocate(sizeof(Module));
            char* const relative = join(use->as.use.path, use->as.use.path_length, '/');
            char* const path = allocate(strlen(program.directory) + strlen(relative) + sizeof ".cx");
            strcpy(path, program.directory);
            strcat(path, relative);
            strcat(path, ".cx");
            Token const* const last = &use->as.use.path[use->as.use.path_length - 1];
            *module = (Module){.name = join(use->as.use.path, use->as.use.path_length, '.'), .last = copy_text(last->text, last->length), .relative = relative, .path = path, .is_root = false};
            add(&program, module);
            load(&program, arena, module, &use->position);
        }
    }
    return program;
}

Module* program_find(Program const* const program, Token const* const names, size_t const count)
{
    for (size_t index = 0; index < program->count; index++)
    {
        char const* name = program->modules[index]->name;
        bool same = true;
        for (size_t part = 0; part < count && same; part++)
        {
            size_t const length = names[part].length;
            same = strncmp(name, names[part].text, length) == 0 && (name[length] == (part + 1 == count ? '\0' : '.'));
            name += length + 1;
        }
        if (same)
        {
            return program->modules[index];
        }
    }
    return NULL;
}

void program_free(Program* const program)
{
    for (size_t index = 0; index < program->count; index++)
    {
        Module* const module = program->modules[index];
        tokens_free(&module->tokens);
        free(module->source);
        free((void*)module->name);
        if (!module->is_root)
        {
            free((void*)module->last);
            free((void*)module->relative);
        }
        free((void*)module->path);
        free(module);
    }
    free(program->modules);
    free(program->strings);
    free(program->directory);
}
