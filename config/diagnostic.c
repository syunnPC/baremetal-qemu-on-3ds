/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "diagnostic.h"
#include "Display.h"

enum {
    MARGIN = 8,
    GLYPH_WIDTH = 5,
    GLYPH_HEIGHT = 7,
    SCALE = 2,
    CELL_WIDTH = (GLYPH_WIDTH + 1) * SCALE,
    CELL_HEIGHT = (GLYPH_HEIGHT + 1) * SCALE,
    COLUMNS = (CTR_DISPLAY_BOTTOM_WIDTH - 2 * MARGIN) / CELL_WIDTH,
    ROWS = (CTR_DISPLAY_HEIGHT - 2 * MARGIN) / CELL_HEIGHT,
    WIDTH = MARGIN + COLUMNS * CELL_WIDTH,
    HEIGHT = MARGIN + ROWS * CELL_HEIGHT,
};

static const uint8_t Letters[26][GLYPH_HEIGHT] = {
    { 14, 17, 17, 31, 17, 17, 17 }, /* A */
    { 30, 17, 17, 30, 17, 17, 30 },
    { 14, 17, 16, 16, 16, 17, 14 },
    { 30, 17, 17, 17, 17, 17, 30 },
    { 31, 16, 16, 30, 16, 16, 31 },
    { 31, 16, 16, 30, 16, 16, 16 },
    { 14, 17, 16, 23, 17, 17, 15 },
    { 17, 17, 17, 31, 17, 17, 17 },
    { 14,  4,  4,  4,  4,  4, 14 },
    {  7,  2,  2,  2,  2, 18, 12 },
    { 17, 18, 20, 24, 20, 18, 17 },
    { 16, 16, 16, 16, 16, 16, 31 },
    { 17, 27, 21, 21, 17, 17, 17 },
    { 17, 25, 21, 19, 17, 17, 17 },
    { 14, 17, 17, 17, 17, 17, 14 },
    { 30, 17, 17, 30, 16, 16, 16 },
    { 14, 17, 17, 17, 21, 18, 13 },
    { 30, 17, 17, 30, 20, 18, 17 },
    { 15, 16, 16, 14,  1,  1, 30 },
    { 31,  4,  4,  4,  4,  4,  4 },
    { 17, 17, 17, 17, 17, 17, 14 },
    { 17, 17, 17, 17, 17, 10,  4 },
    { 17, 17, 17, 21, 21, 27, 17 },
    { 17, 17, 10,  4, 10, 17, 17 },
    { 17, 17, 10,  4,  4,  4,  4 },
    { 31,  1,  2,  4,  8, 16, 31 }, /* Z */
};

static const uint8_t Digits[10][GLYPH_HEIGHT] = {
    { 14, 17, 19, 21, 25, 17, 14 },
    {  4, 12,  4,  4,  4,  4, 14 },
    { 14, 17,  1,  6,  8, 16, 31 },
    { 30,  1,  1, 14,  1,  1, 30 },
    {  2,  6, 10, 18, 31,  2,  2 },
    { 31, 16, 16, 30,  1,  1, 30 },
    { 14, 16, 16, 30, 17, 17, 14 },
    { 31,  1,  2,  4,  8,  8,  8 },
    { 14, 17, 17, 14, 17, 17, 14 },
    { 14, 17, 17, 15,  1,  1, 14 },
};

struct Glyph {
    char    Character;
    uint8_t Rows[GLYPH_HEIGHT];
};

static const struct Glyph Symbols[] = {
    { ' ', {  0,  0,  0,  0,  0,  0,  0 } },
    { '.', {  0,  0,  0,  0,  0,  0,  4 } },
    { ',', {  0,  0,  0,  0,  0,  4,  8 } },
    { ':', {  0,  0,  4,  0,  4,  0,  0 } },
    { ';', {  0,  0,  4,  0,  0,  4,  8 } },
    { '-', {  0,  0,  0, 14,  0,  0,  0 } },
    { '+', {  0,  4,  4, 31,  4,  4,  0 } },
    { '_', {  0,  0,  0,  0,  0,  0, 31 } },
    { '/', {  1,  1,  2,  4,  8, 16, 16 } },
    { '=', {  0,  0, 31,  0, 31,  0,  0 } },
    { '#', {  0, 10, 31, 10, 31, 10,  0 } },
    { '$', {  4, 15, 20, 14,  5, 30,  4 } },
    { '%', { 25, 26,  2,  4,  8, 11, 19 } },
    { '&', { 12, 18, 20,  8, 21, 18, 13 } },
    { '@', { 14, 17, 23, 21, 23, 16, 14 } },
    { '[', { 14,  8,  8,  8,  8,  8, 14 } },
    { ']', { 14,  2,  2,  2,  2,  2, 14 } },
    { '(', {  2,  4,  8,  8,  8,  4,  2 } },
    { ')', {  8,  4,  2,  2,  2,  4,  8 } },
    { '{', {  6,  8,  8, 16,  8,  8,  6 } },
    { '}', { 12,  2,  2,  1,  2,  2, 12 } },
    { '^', {  4, 10, 17,  0,  0,  0,  0 } },
    { '~', {  0,  0,  9, 22,  0,  0,  0 } },
    { '`', {  8,  4,  0,  0,  0,  0,  0 } },
    { '\'', { 4,  4,  8,  0,  0,  0,  0 } },
    { '!', {  4,  4,  4,  4,  4,  0,  4 } },
    { '?', { 14, 17,  1,  2,  4,  0,  4 } },
};

static uint32_t Pixels[HEIGHT][WIDTH];
static unsigned Row;
static unsigned Column;
static bool ProgressVisible;

static const uint8_t *
GetGlyph(char Character)
{
    if (Character >= 'a' && Character <= 'z') {
        Character -= 'a' - 'A';
    }
    if (Character >= 'A' && Character <= 'Z') {
        return Letters[Character - 'A'];
    }
    if (Character >= '0' && Character <= '9') {
        return Digits[Character - '0'];
    }

    for (unsigned Index = 0; Index < sizeof(Symbols) / sizeof(Symbols[0]); Index++) {
        if (Symbols[Index].Character == Character) {
            return Symbols[Index].Rows;
        }
    }

    return Symbols[sizeof(Symbols) / sizeof(Symbols[0]) - 1].Rows;
}

static void
DrawGlyph(char Character)
{
    const uint8_t *Glyph = GetGlyph(Character);
    unsigned Top = MARGIN + Row * CELL_HEIGHT;
    unsigned Left = MARGIN + Column++ * CELL_WIDTH;
    for (unsigned Y = 0; Y < GLYPH_HEIGHT * SCALE; Y++) {
        for (unsigned X = 0; X < GLYPH_WIDTH * SCALE; X++) {
            uint8_t Bit = 1U << (GLYPH_WIDTH - 1 - X / SCALE);
            Pixels[Top + Y][Left + X] = Glyph[Y / SCALE] & Bit ? 0x00ffffffU : 0;
        }
    }
}

static void
DrawText(const char *Text)
{
    while (*Text != '\0' && Row < ROWS) {
        if (Column == COLUMNS) {
            Row++;
            Column = 0;
            if (Row == ROWS) {
                return;
            }
        }
        DrawGlyph(*Text++);
    }
}

static void
EraseProgressPixels(void)
{
    for (unsigned Y = MARGIN; Y < MARGIN + CELL_HEIGHT; Y++) {
        for (unsigned X = MARGIN; X < WIDTH; X++) {
            Pixels[Y][X] = 0;
        }
    }
}

static void
PresentProgress(void)
{
    ctr_display_present_at(CTR_DISPLAY_BOTTOM, MARGIN, MARGIN,
                           (const uint8_t *)&Pixels[MARGIN][MARGIN],
                           COLUMNS * CELL_WIDTH, CELL_HEIGHT, sizeof(Pixels[0]));
}

void
ctrboot_diag_progress(const char *Text)
{
    if (Row != 0 || Column != 0) {
        return;
    }
    EraseProgressPixels();
    for (; *Text && Column < COLUMNS; Text++) {
        DrawGlyph(*Text);
    }
    Column = 0;
    PresentProgress();
    ProgressVisible = true;
}

static void
ClearProgress(void)
{
    if (ProgressVisible) {
        EraseProgressPixels();
        PresentProgress();
        ProgressVisible = false;
    }
}

static void
Scroll(void)
{
    for (unsigned Y = MARGIN; Y < HEIGHT - CELL_HEIGHT; Y++) {
        for (unsigned X = MARGIN; X < WIDTH; X++) {
            Pixels[Y][X] = Pixels[Y + CELL_HEIGHT][X];
        }
    }
    for (unsigned Y = HEIGHT - CELL_HEIGHT; Y < HEIGHT; Y++) {
        for (unsigned X = MARGIN; X < WIDTH; X++) {
            Pixels[Y][X] = 0;
        }
    }
    Row = ROWS - 1;
}

void
ctrboot_diag_write(const char *Data, size_t Size)
{
    ClearProgress();
    unsigned FirstRow = ROWS;
    unsigned LastRow = 0;
    unsigned FirstColumn = COLUMNS;
    unsigned LastColumn = 0;
    for (size_t Index = 0; Index < Size; Index++) {
        unsigned char Character = Data[Index];
        if (Character == '\r') {
            Column = 0;
        } else if (Character == '\n') {
            Column = 0;
            Row++;
        } else if (Character == '\b') {
            if (Column != 0) {
                Column--;
            }
        } else if (Character == '\t') {
            unsigned Next = (Column + 8) & ~7U;
            Column = Next < COLUMNS ? Next : COLUMNS;
        } else if (Character >= ' ' && Character <= '~') {
            if (Column == COLUMNS) {
                Column = 0;
                Row++;
            }
            if (Row < FirstRow) {
                FirstRow = Row;
            }
            if (Row > LastRow) {
                LastRow = Row;
            }
            if (Column < FirstColumn) {
                FirstColumn = Column;
            }
            if (Column > LastColumn) {
                LastColumn = Column;
            }
            if (Row < ROWS) {
                DrawGlyph(Character);
            }
        }
        if (Row >= ROWS) {
            Scroll();
            if (Character >= ' ' && Character <= '~') {
                DrawGlyph(Character);
            }
            FirstRow = 0;
            LastRow = ROWS - 1;
            FirstColumn = 0;
            LastColumn = COLUMNS - 1;
        }
    }
    if (FirstRow <= LastRow && FirstColumn <= LastColumn) {
        unsigned Top = MARGIN + FirstRow * CELL_HEIGHT;
        unsigned Left = MARGIN + FirstColumn * CELL_WIDTH;
        ctr_display_present_at(CTR_DISPLAY_BOTTOM, Left, Top,
                               (const uint8_t *)&Pixels[Top][Left],
                               (LastColumn - FirstColumn + 1) * CELL_WIDTH,
                               (LastRow - FirstRow + 1) * CELL_HEIGHT, sizeof(Pixels[0]));
    }
}

static void
EndLine(void)
{
    if (Row < ROWS) {
        Row++;
    }
    Column = 0;
    ctr_display_present(CTR_DISPLAY_BOTTOM, (const uint8_t *)Pixels,
                        WIDTH, MARGIN + Row * CELL_HEIGHT, sizeof(Pixels[0]));
}

void
ctrboot_diag_reset(void)
{
    ProgressVisible = false;
    Row = 0;
    Column = 0;
    for (unsigned Y = 0; Y < HEIGHT; Y++) {
        for (unsigned X = 0; X < WIDTH; X++) {
            Pixels[Y][X] = 0;
        }
    }
    ctr_display_fill(CTR_DISPLAY_BOTTOM, 0, 0, 0);
}

void
ctrboot_diag_line(const char *Text)
{
    ClearProgress();
    DrawText(Text);
    EndLine();
}

void
ctrboot_diag_hex(const char *Label, uint32_t Value)
{
    static const char HexDigits[] = "0123456789ABCDEF";
    char Number[9];

    for (unsigned Index = 0; Index < sizeof(Number) - 1; Index++) {
        Number[Index] = HexDigits[(Value >> (28 - 4 * Index)) & 15U];
    }
    Number[8] = '\0';
    ClearProgress();
    DrawText(Label);
    ctrboot_diag_line(Number);
}

void
ctrboot_diag_dec(const char *Label, uint32_t Value)
{
    char Number[11];
    char *Start = Number + sizeof(Number) - 1;

    *Start = '\0';
    do {
        *--Start = '0' + Value % 10U;
        Value /= 10U;
    } while (Value != 0);

    ClearProgress();
    DrawText(Label);
    ctrboot_diag_line(Start);
}
