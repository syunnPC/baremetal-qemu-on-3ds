/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "boot_options.h"

#include <stdbool.h>

struct lexer {
    const char *text;
    size_t size;
    size_t pos;
    uint32_t line;
    uint32_t column;
};

struct token {
    char text[CTRBOOT_KERNEL_PATH_MAX + 1];
    uint32_t line;
    uint32_t column;
};

static bool
space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool
printable(unsigned char c)
{
    return c >= 0x20 && c <= 0x7e;
}

static char
take(struct lexer *lexer)
{
    char c = lexer->text[lexer->pos++];

    if (c == '\r' || c == '\n') {
        if (c == '\r' || lexer->pos < 2 || lexer->text[lexer->pos - 2] != '\r') {
            lexer->line++;
        }
        lexer->column = 1;
    } else {
        lexer->column++;
    }
    return c;
}

static int
fail(struct ctrboot_option_error *error, uint32_t line, uint32_t column,
     const char *message)
{
    if (error != NULL) {
        error->line = line;
        error->column = column;
        error->message = message;
    }
    return -1;
}

static int
unsupported(struct ctrboot_option_error *error, const struct token *token,
            const char *message)
{
    if (error != NULL) {
        error->unsupported = true;
    }
    return fail(error, token->line, token->column, message);
}

static int
next_token(struct lexer *lexer, struct token *token, struct ctrboot_option_error *error)
{
    while (lexer->pos < lexer->size) {
        char c = lexer->text[lexer->pos];
        if (space(c)) {
            take(lexer);
        } else if (c == '#') {
            while (lexer->pos < lexer->size) {
                c = lexer->text[lexer->pos];
                if (c == '\n' || c == '\r') {
                    break;
                }
                if (c == '\0') {
                    return fail(error, lexer->line, lexer->column, "null byte in config");
                }
                take(lexer);
            }
        } else {
            break;
        }
    }

    if (lexer->pos == lexer->size) {
        return 0;
    }
    token->line = lexer->line;
    token->column = lexer->column;

    char quote = '\0';
    size_t length = 0;

    while (lexer->pos < lexer->size) {
        char c = lexer->text[lexer->pos];
        if (quote == '\0' && space(c)) {
            break;
        }
        if (!printable(c)) {
            return fail(error, lexer->line, lexer->column, "invalid character in token");
        }
        uint32_t column = lexer->column;
        take(lexer);
        if (c == quote) {
            quote = '\0';
            continue;
        }
        if (quote == '\0' && (c == '\'' || c == '"')) {
            quote = c;
            continue;
        }
        if (quote != '\'' && c == '\\') {
            if (lexer->pos == lexer->size || !printable(lexer->text[lexer->pos])) {
                return fail(error, lexer->line, column, "invalid escape");
            }
            c = take(lexer);
        }
        if (length == sizeof(token->text) - 1) {
            return fail(error, token->line, token->column, "option or argument too long");
        }
        token->text[length++] = c;
    }

    if (quote != '\0') {
        return fail(error, token->line, token->column, "unterminated quote");
    }
    token->text[length] = '\0';
    return 1;
}

static bool
equal(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static bool
memory_size(const char *value, uint32_t *bytes)
{
    const uint32_t mib = 1024U * 1024U;
    uint32_t number = 0;

    while (*value >= '0' && *value <= '9') {
        number = number * 10U + (*value++ - '0');
        if (number > CTRBOOT_GUEST_MAX_MEMORY / mib) {
            return false;
        }
    }
    if (*value == 'M' || *value == 'm') {
        value++;
    }
    if (*value != '\0' || number < CTRBOOT_GUEST_MIN_MEMORY / mib) {
        return false;
    }
    *bytes = number * mib;
    return true;
}

static bool
kernel_path(const char *value, char *kernel)
{
    const char forbidden[] = "\"*:<>?\\|";

    if (*value == '/') {
        value++;
    }
    *kernel++ = '/';
    size_t length = 1;
    const char *component = value;

    for (;; value++) {
        char c = *value;
        if (c == '\0' || c == '/') {
            if (value == component || value[-1] == '.' || value[-1] == ' ') {
                return false;
            }
            if (c == '\0') {
                *kernel = '\0';
                return true;
            }
            component = value + 1;
        } else {
            for (const char *invalid = forbidden; *invalid != '\0'; invalid++) {
                if (c == *invalid) {
                    return false;
                }
            }
        }
        if (length == CTRBOOT_KERNEL_PATH_MAX) {
            return false;
        }
        *kernel++ = c;
        length++;
    }
}

int
ctrboot_parse_boot_options(const char *text, size_t size,
                           struct ctrboot_boot_options *options,
                           struct ctrboot_option_error *error)
{
    enum { MACHINE = 1, MEMORY = 2, KERNEL = 4 };
    unsigned seen = 0;
    struct lexer lexer = { .text = text, .size = size, .line = 1, .column = 1 };
    struct ctrboot_boot_options parsed = { .memory_bytes = 8U * 1024U * 1024U };
    struct token option, argument;
    int status;

    if (error != NULL) {
        *error = (struct ctrboot_option_error){ 0 };
    }
    if (size > CTRBOOT_CONFIG_MAX_BYTES) {
        return fail(error, 1, 1, "config exceeds 4096 bytes");
    }
    if (size >= 3 && (unsigned char)text[0] == 0xef &&
        (unsigned char)text[1] == 0xbb && (unsigned char)text[2] == 0xbf) {
        lexer.pos = 3;
    }
    while ((status = next_token(&lexer, &option, error)) > 0) {
        unsigned kind;

        if (equal(option.text, "-M") || equal(option.text, "-machine")) {
            kind = MACHINE;
        } else if (equal(option.text, "-m")) {
            kind = MEMORY;
        } else if (equal(option.text, "-kernel")) {
            kind = KERNEL;
        } else {
            return unsupported(error, &option, "unsupported option");
        }
        if (seen & kind) {
            return fail(error, option.line, option.column, "duplicate option");
        }

        status = next_token(&lexer, &argument, error);
        if (status < 0) {
            return status;
        }
        if (status == 0) {
            return fail(error, option.line, option.column, "missing option argument");
        }
        if (argument.text[0] == '-') {
            return fail(error, argument.line, argument.column, "missing option argument");
        }
        if (kind == MACHINE && !equal(argument.text, "ctrboot-flat")) {
            return unsupported(error, &argument, "expected machine ctrboot-flat");
        }
        if (kind == MEMORY && !memory_size(argument.text, &parsed.memory_bytes)) {
            return fail(error, argument.line, argument.column, "expected 1 to 16 MiB of RAM");
        }
        if (kind == KERNEL && !kernel_path(argument.text, parsed.kernel)) {
            return fail(error, argument.line, argument.column, "expected a relative or absolute FAT path");
        }
        seen |= kind;
    }
    if (status < 0) {
        return status;
    }
    if (!(seen & KERNEL)) {
        return fail(error, 1, 1, "missing -kernel");
    }
    *options = parsed;
    return 0;
}
