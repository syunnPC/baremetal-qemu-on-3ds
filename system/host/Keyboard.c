/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "Input.h"

#include <stddef.h>

#include "KeyboardFont.h"

enum {
    WIDTH = 320,
    HEIGHT = 240,
    ROW_HEIGHT = 35,
    FIRST_ROW = 29,
    MODIFIERS = 8,
};

struct Key {
    const char *label;
    const char *code;
    uint8_t weight;
    uint8_t modifier;
};

#define KEY(label, code) { label, code, 4, 0 }
#define WIDE(label, code, width) { label, code, width, 0 }
#define MOD(label, code, width, index) { label, code, width, index }
#define GAP { NULL, NULL, 4, 0 }

static const struct Key tabs[] = {
    WIDE("US", NULL, 1), WIDE("FUNCTION", NULL, 1),
    WIDE("NUMPAD", NULL, 1), WIDE("CLEAR", NULL, 1),
};

static const struct Key main_rows[][15] = {
    { KEY("~`", "grave_accent"), KEY("!1", "1"), KEY("@2", "2"), KEY("#3", "3"),
      KEY("$4", "4"), KEY("%5", "5"), KEY("^6", "6"), KEY("&7", "7"),
      KEY("*8", "8"), KEY("(9", "9"), KEY(")0", "0"), KEY("_-", "minus"),
      KEY("+=", "equal"), WIDE("BKSP", "backspace", 6) },
    { WIDE("TAB", "tab", 6), KEY("Q", "q"), KEY("W", "w"), KEY("E", "e"),
      KEY("R", "r"), KEY("T", "t"), KEY("Y", "y"), KEY("U", "u"),
      KEY("I", "i"), KEY("O", "o"), KEY("P", "p"), KEY("{[", "bracket_left"),
      KEY("}]", "bracket_right"), KEY("|\\", "backslash") },
    { WIDE("CAPS", "caps_lock", 7), KEY("A", "a"), KEY("S", "s"), KEY("D", "d"),
      KEY("F", "f"), KEY("G", "g"), KEY("H", "h"), KEY("J", "j"), KEY("K", "k"),
      KEY("L", "l"), KEY(":;", "semicolon"), KEY("\"'", "apostrophe"),
      WIDE("ENTER", "ret", 7) },
    { MOD("SHIFT", "shift", 9, 1), KEY("Z", "z"), KEY("X", "x"), KEY("C", "c"),
      KEY("V", "v"), KEY("B", "b"), KEY("N", "n"), KEY("M", "m"),
      KEY("<,", "comma"), KEY(">.", "dot"), KEY("?/", "slash"),
      MOD("SHIFT", "shift_r", 9, 2) },
    { MOD("CTRL", "ctrl", 6, 3), MOD("WIN", "meta_l", 5, 4),
      MOD("ALT", "alt", 5, 5), WIDE("SPACE", "spc", 20),
      MOD("ALT", "alt_r", 5, 6), MOD("WIN", "meta_r", 5, 7),
      WIDE("MENU", "menu", 6), MOD("CTRL", "ctrl_r", 6, 8) },
};

static const struct Key function_rows[][15] = {
    { WIDE("ESC", "esc", 5), KEY("F1", "f1"), KEY("F2", "f2"),
      KEY("F3", "f3"), KEY("F4", "f4"), KEY("F5", "f5"), KEY("F6", "f6"),
      KEY("F7", "f7"), KEY("F8", "f8"), KEY("F9", "f9"), KEY("F10", "f10"),
      KEY("F11", "f11"), KEY("F12", "f12") },
    { KEY("PRINT", "print"), KEY("SCROLL", "scroll_lock"), KEY("PAUSE", "pause") },
    { KEY("INSERT", "insert"), KEY("HOME", "home"), KEY("PG UP", "pgup") },
    { KEY("DELETE", "delete"), KEY("END", "end"), KEY("PG DN", "pgdn") },
    { KEY("LEFT", "left"), KEY("UP", "up"), KEY("DOWN", "down"),
      KEY("RIGHT", "right") },
};

static const struct Key numpad_rows[][15] = {
    { KEY("NUM", "num_lock"), KEY("/", "kp_divide"), KEY("*", "kp_multiply"),
      KEY("-", "kp_subtract") },
    { KEY("7", "kp_7"), KEY("8", "kp_8"), KEY("9", "kp_9"), KEY("+", "kp_add") },
    { KEY("4", "kp_4"), KEY("5", "kp_5"), KEY("6", "kp_6"), GAP },
    { KEY("1", "kp_1"), KEY("2", "kp_2"), KEY("3", "kp_3"), KEY("ENTER", "kp_enter") },
    { WIDE("0", "kp_0", 8), KEY(".", "kp_decimal"), GAP },
};

static const struct Key (*const pages[])[15] = {
    main_rows, function_rows, numpad_rows,
};

static const char *latched[MODIFIERS];
static unsigned page;
static bool touching;
static const struct Key *pressed;

static void release_modifiers(CtrKeyboardEvent event, void *opaque)
{
    for (unsigned i = MODIFIERS; i > 0; i--) {
        if (latched[i - 1]) {
            event(latched[i - 1], false, opaque);
            latched[i - 1] = NULL;
        }
    }
}

void ctr_host_keyboard_reset(CtrKeyboardEvent event, void *opaque)
{
    if (pressed) {
        event(pressed->code, false, opaque);
        pressed = NULL;
    }
    release_modifiers(event, opaque);
    touching = false;
    page = 0;
}

static int row_edge(const struct Key *row, unsigned index)
{
    unsigned full = 0, before = 0;

    for (unsigned i = 0; row[i].weight; i++) {
        full += row[i].weight;
        if (i < index) {
            before += row[i].weight;
        }
    }
    return before * WIDTH / full;
}

bool ctr_host_keyboard_update(bool touch, int x, int y,
                              CtrKeyboardEvent event, void *opaque)
{
    const struct Key *row;

    if (touch == touching) {
        return false;
    }
    touching = touch;
    if (!touch) {
        if (!pressed) {
            return false;
        }
        event(pressed->code, false, opaque);
        pressed = NULL;
        release_modifiers(event, opaque);
        return true;
    }
    if (x < 0 || x >= WIDTH || y < 0 || y >= FIRST_ROW + 5 * ROW_HEIGHT) {
        return false;
    }
    if (y < FIRST_ROW) {
        unsigned tab = x / (WIDTH / 4);

        if (tab == 3) {
            release_modifiers(event, opaque);
        } else {
            page = tab;
        }
        return true;
    }

    row = pages[page][(y - FIRST_ROW) / ROW_HEIGHT];
    for (unsigned i = 0; row[i].weight; i++) {
        const struct Key *key = &row[i];

        if (x >= row_edge(row, i + 1)) {
            continue;
        }
        if (!key->code) {
            return false;
        }
        if (key->modifier) {
            const unsigned slot = key->modifier - 1;
            bool down = !latched[slot];

            latched[slot] = down ? key->code : NULL;
            event(key->code, down, opaque);
        } else {
            pressed = key;
            event(key->code, true, opaque);
        }
        return true;
    }
    return false;
}

static void rect(CtrKeyboardPixel pixel, void *opaque, int x, int y,
                 int width, int height, uint32_t color)
{
    for (int dy = 0; dy < height; dy++) {
        for (int dx = 0; dx < width; dx++) {
            pixel(x + dx, y + dy, color, opaque);
        }
    }
}

static void text(CtrKeyboardPixel pixel, void *opaque, const char *label,
                 int x, int y, int width, int height)
{
    int count = 0;

    while (label[count]) {
        count++;
    }
    int scale = count * 10 <= width - 4 && height >= 17 ? 2 : 1;
    x += (width - count * 5 * scale + scale) / 2;
    y += (height - 7 * scale) / 2;
    for (int i = 0; i < count; i++) {
        uint32_t glyph = keyboard_font[(unsigned char)label[i] - ' '];

        for (int row = 0; row < 7; row++) {
            for (int col = 0; col < 4; col++) {
                if (glyph & (UINT32_C(1) << ((6 - row) * 4 + 3 - col))) {
                    rect(pixel, opaque, x + (i * 5 + col) * scale,
                         y + row * scale, scale, scale, 0xf5f8fc);
                }
            }
        }
    }
}

static void button(CtrKeyboardPixel pixel, void *opaque, const char *label,
                   int x, int y, int width, int height, bool selected,
                   bool pair)
{
    rect(pixel, opaque, x + 1, y + 1, width - 2, height - 2,
         selected ? 0x28579a : 0x28364a);
    if (pair) {
        char shifted[] = { label[0], '\0' };

        text(pixel, opaque, shifted, x, y + 1, width, height / 2);
        text(pixel, opaque, label + 1, x, y + height / 2, width, height / 2);
    } else {
        text(pixel, opaque, label, x, y, width, height);
    }
}

void ctr_host_keyboard_draw(CtrKeyboardPixel pixel, void *opaque)
{
    rect(pixel, opaque, 0, 0, WIDTH, HEIGHT, 0x131b28);
    for (unsigned i = 0; i < 4; i++) {
        button(pixel, opaque, tabs[i].label, i * WIDTH / 4, 0,
               WIDTH / 4, FIRST_ROW, i == page, false);
    }
    for (unsigned r = 0; r < 5; r++) {
        const struct Key *row = pages[page][r];

        for (unsigned i = 0; row[i].weight; i++) {
            const struct Key *key = &row[i];
            int left = row_edge(row, i);
            int width = row_edge(row, i + 1) - left;

            if (key->label) {
                button(pixel, opaque, key->label, left, FIRST_ROW + r * ROW_HEIGHT,
                       width, ROW_HEIGHT, pressed == key ||
                       (key->modifier && latched[key->modifier - 1]),
                       page == 0 && key->weight == 4 && key->label[1]);
            }
        }
    }

    static const char *const mods[] = {
        "SHIFT", "R SHIFT", "CTRL", "WIN", "ALT", "R ALT", "R WIN", "R CTRL",
    };
    bool any = false;
    for (unsigned i = 0; i < MODIFIERS; i++) {
        if (latched[i]) {
            button(pixel, opaque, mods[i], i * WIDTH / MODIFIERS,
                   210, WIDTH / MODIFIERS, 25, true, false);
            any = true;
        }
    }
    if (!any) {
        text(pixel, opaque, "TAP MODIFIERS TO HOLD", 0, 210, WIDTH, 25);
    }
}
