/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "boot_options.h"

#include <assert.h>
#include <string.h>

static void
Accept(const char *text, uint32_t memory_bytes, const char *kernel)
{
    struct ctrboot_boot_options options;
    struct ctrboot_option_error error;

    assert(ctrboot_parse_boot_options(text, strlen(text), &options, &error) == 0);
    assert(options.memory_bytes == memory_bytes);
    assert(strcmp(options.kernel, kernel) == 0);
}

static void
Reject(const char *text, size_t size, uint32_t line, uint32_t column, bool unsupported)
{
    struct ctrboot_boot_options options;
    struct ctrboot_option_error error;

    assert(ctrboot_parse_boot_options(text, size, &options, &error) == -1);
    assert(error.message != NULL);
    assert(error.line == line);
    assert(error.column == column);
    assert(error.unsupported == unsupported);
}

#define MIB (1024U * 1024U)
#define BAD(text, line, column) Reject(text, sizeof(text) - 1, line, column, false)
#define UNSUPPORTED(text, line, column) Reject(text, sizeof(text) - 1, line, column, true)

int
main(void)
{
    Accept("-kernel GUEST.BIN", 8 * MIB, "/GUEST.BIN");
    Accept("\xef\xbb\xbf# config\r\n-machine ctrboot-flat\t-m '16M'\r\n"
           "-kernel \"/GUEST-1.BIN\" # image\r\n",
           16 * MIB, "/GUEST-1.BIN");
    Accept("-M ctrboot-flat -kernel Guest\\#1.bin -m 1", MIB, "/Guest#1.bin");
    Accept("-kernel 'Guest#1.bin' -m 2m", 2 * MIB, "/Guest#1.bin");
    UNSUPPORTED("-kernel x -machine virt", 1, 20);
    UNSUPPORTED("# comment\r\n-cpu arm1176", 2, 1);
    BAD("-kernel x\n-kernel y", 2, 1);
    BAD("-M ctrboot-flat -machine ctrboot-flat -kernel x", 1, 17);
    BAD("-kernel x -m 0", 1, 14);
    BAD("-kernel x -m 17M", 1, 14);
    BAD("-kernel x -m 2G", 1, 14);
    BAD("-kernel x -m 999999999999999999999", 1, 14);
    BAD("-kernel x -m 2M,slots=1", 1, 14);
    BAD("-kernel x -m", 1, 11);
    BAD("-kernel -m 2", 1, 9);
    BAD("-kernel \"\"", 1, 9);
    BAD("-kernel \"unterminated", 1, 9);
    BAD("-kernel x\\", 1, 10);
    BAD("-kernel x\0hidden", 1, 10);
    BAD("-M ctrboot-flat", 1, 1);
    BAD("-kernel /", 1, 9);
    Accept("-kernel /sub/a.bin", 8 * MIB, "/sub/a.bin");
    Accept("-kernel \"Guest Files/Long image file.bin\"", 8 * MIB,
           "/Guest Files/Long image file.bin");
    Accept("-kernel space\\ x.bin", 8 * MIB, "/space x.bin");
    Accept("-kernel /-boot", 8 * MIB, "/-boot");
    BAD("-kernel /sub//a.bin", 1, 9);
    BAD("-kernel /sub/../a.bin", 1, 9);
    BAD("-kernel /sub/./a.bin", 1, 9);
    BAD("-kernel /sub/a.bin/", 1, 9);
    BAD("-kernel /sub/a:bin", 1, 9);
    BAD("-kernel /sub./a.bin", 1, 9);
    BAD("-kernel \"/sub /a.bin\"", 1, 9);
    BAD("-kernel '/sub\\a.bin'", 1, 9);
    BAD("-kernel /sub/\xc3\xa9.bin", 1, 14);

    char maximum_path[256];
    char largest_config[264] = "-kernel ";
    maximum_path[0] = '/';
    memset(maximum_path + 1, 'a', sizeof(maximum_path) - 2);
    maximum_path[sizeof(maximum_path) - 1] = '\0';
    strcat(largest_config, maximum_path);
    Accept(largest_config, 8 * MIB, maximum_path);
    largest_config[8] = 'a';
    Reject(largest_config, strlen(largest_config), 1, 9, false);

    static char oversized[CTRBOOT_CONFIG_MAX_BYTES + 1];
    Reject(oversized, sizeof(oversized), 1, 1, false);
    return 0;
}
