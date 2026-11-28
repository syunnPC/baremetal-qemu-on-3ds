/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "diagnostic.h"
#include "Display.h"

#include <assert.h>

static unsigned presentations;
static unsigned last_height;
static unsigned last_top;

void
ctr_display_fill(enum CtrDisplay screen, uint8_t blue, uint8_t green, uint8_t red)
{
    assert(screen == CTR_DISPLAY_BOTTOM);
    assert((blue | green | red) == 0);
}

bool
ctr_display_present(enum CtrDisplay screen, const uint8_t *pixels,
                    unsigned width, unsigned height, size_t stride)
{
    unsigned white_pixels = 0;

    assert(screen == CTR_DISPLAY_BOTTOM);
    assert(width <= CTR_DISPLAY_BOTTOM_WIDTH && height <= CTR_DISPLAY_HEIGHT);
    assert(stride >= width * 4U);
    assert(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 0);
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x++) {
            const uint8_t *pixel = pixels + y * stride + x * 4U;
            assert(pixel[0] == pixel[1] && pixel[0] == pixel[2]);
            white_pixels += pixel[0] != 0;
        }
    }
    assert(white_pixels != 0);
    last_height = height;
    presentations++;
    return true;
}

bool
ctr_display_present_at(enum CtrDisplay screen, unsigned left, unsigned top,
                       const uint8_t *pixels, unsigned width, unsigned height,
                       size_t stride)
{
    assert(screen == CTR_DISPLAY_BOTTOM);
    assert(left + width <= CTR_DISPLAY_BOTTOM_WIDTH);
    assert(top + height <= CTR_DISPLAY_HEIGHT);
    assert(pixels != NULL && stride >= width * 4U);
    last_top = top;
    presentations++;
    return true;
}

int
main(void)
{
    ctrboot_diag_reset();
    ctrboot_diag_line("CONFIG");
    assert(presentations == 1);
    unsigned single_line = last_height;
    ctrboot_diag_hex("R0=", 0x1234abcd);
    assert(presentations == 2 && last_height > single_line);
    unsigned two_lines = last_height;
    ctrboot_diag_dec("LINE ", UINT32_MAX);
    assert(presentations == 3 && last_height > two_lines);

    ctrboot_diag_reset();
    ctrboot_diag_line("ABCDEF0123456789 ABCDEF0123456789 ABCDEF0123456789");
    assert(presentations == 4 && last_height == two_lines);
    ctrboot_diag_write("boot", 4);
    assert(presentations == 5);
    ctrboot_diag_write("\n", 1);
    assert(presentations == 5);

    ctrboot_diag_reset();
    ctrboot_diag_progress("MOUNTING SD CARD");
    unsigned progress_top = last_top;
    ctrboot_diag_progress("READING QEMU.CFG");
    assert(presentations == 7 && last_top == progress_top);
    ctrboot_diag_write("CBF43926\n", 9);
    assert(presentations == 9 && last_top == progress_top);
    ctrboot_diag_progress("RUNNING GUEST");
    assert(presentations == 9);
    return 0;
}
