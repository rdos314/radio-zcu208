/*
 * Queue for the text on the LCDs of the front panel. The PIC needs about 40 ms to draw a row,
 * and rows that arrive while it draws are damaged (the cause is not known). So the rows are
 * sent one at a time, with time to draw between them. Nothing here waits: LcdTask sends the
 * next row when it is time. A new text replaces one that has not been sent yet.
 */
#include "xil_io.h"
#include "xiltimer.h"
#include "xparameters.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* lcd.c */
bool LcdPresent(void);
void LcdWriteSmall(int lcd, int row, bool inverted, const char *text);
void LcdWriteLarge(int lcd, int row, const char *text);
void LcdClear(bool lcd0, bool lcd1);

/* Time to draw, with some margin */
#define SMALL_MS        50
#define LARGE_MS        100
#define CLEAR_MS        200         // One LCD

/* The front panel is checked this often, and has failed after this many bad answers in a row */
#define CHECK_MS        1000
#define CHECK_FAILURES  3

#define TICKS_PER_MS    (XPAR_R5_TIMER_CLOCK_FREQUENCY / 1000)

#define SLOTS           6           // Small rows; a large row uses two

struct lcd_row
{
    bool pending;
    bool large;
    bool inverted;
    char text[17];
};

static struct lcd_row queue[2][SLOTS];
static bool clear[2];
static int next_slot[2];            // The slots take turns
static int next_lcd = 0;            // The LCDs take turns
static int first_lcd = -1;          // Except that this one goes first
static uint32_t sent_time;
static uint32_t wait_ms = 0;
static bool checked = false;
static uint32_t check_time;
static int failures = CHECK_FAILURES;   // Not working until it has answered

static void Queue(int lcd, int slot, bool large, bool inverted, const char *text)
{
    struct lcd_row *row = &queue[lcd][slot];

    row->large = large;
    row->inverted = inverted;
    snprintf(row->text, sizeof(row->text), "%s", text);
    row->pending = true;
}

void LcdQueueSmall(int lcd, int row, bool inverted, const char *text)
{
    Queue(lcd, row, false, inverted, text);
}

void LcdQueueLarge(int lcd, int row, const char *text)
{
    Queue(lcd, 2 * row, true, false, text);
}

/* Also removes the text that has not been sent yet */
void LcdQueueClear(bool lcd0, bool lcd1)
{
    int lcd;

    for (lcd = 0; lcd < 2; lcd++)
    {
        if (lcd ? lcd1 : lcd0)
        {
            memset(queue[lcd], 0, sizeof(queue[lcd]));
            clear[lcd] = true;
            next_slot[lcd] = 0;
        }
    }
}

/* This LCD goes before the other one; -1 = they take turns */
void LcdQueueFirst(int lcd)
{
    first_lcd = lcd;
}

/* Sends one row or clears one LCD; returns the time to draw it, 0 if there was nothing */
static uint32_t SendNext(int lcd)
{
    struct lcd_row *row;
    int slot;
    int i;

    if (clear[lcd])
    {
        clear[lcd] = false;
        LcdClear(lcd == 0, lcd == 1);
        return CLEAR_MS;
    }

    for (i = 0; i < SLOTS; i++)
    {
        slot = (next_slot[lcd] + i) % SLOTS;
        row = &queue[lcd][slot];
        if (!row->pending)
            continue;

        row->pending = false;
        next_slot[lcd] = (slot + 1) % SLOTS;
        if (row->large)
        {
            LcdWriteLarge(lcd, slot / 2, row->text);
            return LARGE_MS;
        }
        LcdWriteSmall(lcd, slot, row->inverted, row->text);
        return SMALL_MS;
    }
    return 0;
}

/* True if the front panel answers */
bool LcdWorking(void)
{
    return failures < CHECK_FAILURES;
}

/* Call this often from the main loop */
void LcdTask(void)
{
    XTime now;
    int lcd;
    int i;

    // The timer has 32 bits (43 s); the differences are right when it wraps
    XTime_GetTime(&now);
    if (wait_ms && (uint32_t)now - sent_time < wait_ms * TICKS_PER_MS)
        return;
    wait_ms = 0;

    // The PIC does not draw now, so this cannot disturb it
    if (!checked || (uint32_t)now - check_time >= CHECK_MS * TICKS_PER_MS)
    {
        checked = true;
        check_time = (uint32_t)now;
        if (LcdPresent())
            failures = 0;
        else if (failures < CHECK_FAILURES)
            failures++;
    }

    for (i = 0; i < 2 && !wait_ms; i++)
    {
        lcd = first_lcd >= 0 ? first_lcd ^ i : next_lcd ^ i;
        wait_ms = SendNext(lcd);
        if (wait_ms)
            next_lcd = 1 - lcd;
    }

    if (wait_ms)
    {
        XTime_GetTime(&now);
        sent_time = (uint32_t)now;
    }
}
