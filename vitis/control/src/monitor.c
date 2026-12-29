/*
 * Shows the strongest signal of each band on the front panel LCDs. The data comes
 * from the mon_lcd module in the FPGA, which reports once per interval
 * (CONFIG_LCD_MS). The low band uses LCD 0 and the high band LCD 1:
 *
 *   189.045            Frequency in MHz (large font), one decimal below 2 us
 *   237°               Direction (large font)
 *   Length   1.25 us   or "Continuous" if it lasted the whole interval
 *   Level -23.4 dBFS   Highest envelope, 0 dBFS = 32767
 *
 * Without a signal, the values are replaced by dashes.
 */
#include "xil_io.h"
#include "xgpio_l.h"
#include "xparameters.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "monitor.h"

#define DEGREE  "\x7F"     // Degree sign in the fonts of the PIC (pic/font.h)

/* lcd.c */
bool LcdPicRestarted(void);

/* lcdqueue.c */
void LcdQueueSmall(int lcd, int row, bool inverted, const char *text);
void LcdQueueLarge(int lcd, int row, const char *text);
void LcdQueueClear(bool lcd0, bool lcd1);
void LcdTask(void);

/* mon_lcd.v: axi_in */
#define MON_LATCH           0x8000
#define MON_HIGH_BAND       0x0004

/* mon_lcd.v: word 0 */
#define MON_SAMPLES         0x0100
#define MON_SIGNAL          0x0200
#define MON_CONTINUOUS      0x0400

#define ROWS                4       // 2 large and 2 small

static char shown[2][ROWS][17];     // Text on the LCDs
static uint8_t last_count[2];
static bool hidden[2];              // The LCD is used for something else

static uint32_t ReadWord(int band, int word)
{
    XGpio_WriteReg(XPAR_AXI_MON_LCD_BASEADDR, XGPIO_DATA_OFFSET, (band ? MON_HIGH_BAND : 0) | word);
    return XGpio_ReadReg(XPAR_AXI_MON_LCD_BASEADDR, XGPIO_DATA2_OFFSET);
}

void MonitorRead(struct monitor_result res[2])
{
    int band;
    uint32_t val;

    // Both bands are latched, so the words of a result always belong together
    XGpio_WriteReg(XPAR_AXI_MON_LCD_BASEADDR, XGPIO_DATA_OFFSET, MON_LATCH);
    XGpio_WriteReg(XPAR_AXI_MON_LCD_BASEADDR, XGPIO_DATA_OFFSET, 0);

    for (band = 0; band < 2; band++)
    {
        memset(&res[band], 0, sizeof(res[band]));

        val = ReadWord(band, 0);
        res[band].count = (uint8_t)val;
        res[band].samples = (val & MON_SAMPLES) != 0;
        res[band].signal = (val & MON_SIGNAL) != 0;
        res[band].continuous = (val & MON_CONTINUOUS) != 0;

        if (res[band].signal)
        {
            val = ReadWord(band, 1);
            res[band].freq = (double)val * 500.0 / 1048576.0;

            val = ReadWord(band, 2);
            res[band].angle = (double)(val & 0xFFFF) * 360.0 / 65536.0;
            res[band].level = 20.0 * log10((double)(val >> 16) / 32767.0);

            val = ReadWord(band, 3);
            res[band].length = (double)val * 0.002;
        }
    }
}

static void FormatResult(const struct monitor_result *res, char text[ROWS][17])
{
    const char *unit = "us";
    double length = res->length;
    int deg;

    if (!res->signal)
    {
        strcpy(text[0], "---.---");
        strcpy(text[1], "---" DEGREE);
        strcpy(text[2], res->samples ? "No signal" : "No samples");
        strcpy(text[3], "");
        return;
    }

    // The edges of a signal disturb the frequency of short ones by a few 100 kHz
    if (length >= 2.0)
        snprintf(text[0], 17, "%7.3f", res->freq);
    else
        snprintf(text[0], 17, "%5.1f", res->freq);

    deg = (int)(res->angle + 0.5);
    if (deg >= 360)
        deg -= 360;
    snprintf(text[1], 17, "%3d" DEGREE, deg);

    if (res->continuous)
        strcpy(text[2], "Continuous");
    else
    {
        if (length >= 1000.0)
        {
            length = length / 1000.0;
            unit = "ms";
        }
        snprintf(text[2], 17, "Length %6.*f %s", length < 100.0 ? 2 : 1, length, unit);
    }

    snprintf(text[3], 17, "Level %5.1f dBFS", res->level);
}

void MonitorReset(void)
{
    LcdQueueClear(true, true);
    memset(shown, 0, sizeof(shown));
    last_count[0] = 0;
    last_count[1] = 0;
}

void MonitorShow(int band, bool show)
{
    hidden[band] = !show;
    if (show)
    {
        LcdQueueClear(band == 0, band == 1);
        memset(shown[band], 0, sizeof(shown[band]));
        last_count[band] = 0;
    }
}

bool MonitorUpdate(struct monitor_result res[2])
{
    struct monitor_result now[2];
    char text[ROWS][17];
    bool updated = false;
    int band;
    int row;

    // The PIC has lost the text: clear the displays and write all rows again. Whoever uses
    // a hidden LCD must check this, because it also has to write its text again.
    if (!hidden[0] && !hidden[1] && LcdPicRestarted())
        MonitorReset();

    MonitorRead(now);

    for (band = 0; band < 2; band++)
    {
        if (now[band].count == last_count[band])
            continue;

        last_count[band] = now[band].count;
        updated = true;
        if (hidden[band])
            continue;

        FormatResult(&now[band], text);

        for (row = 0; row < ROWS; row++)
        {
            if (strcmp(text[row], shown[band][row]) == 0)
                continue;

            strcpy(shown[band][row], text[row]);
            if (row < 2)
                LcdQueueLarge(band, row, text[row]);
            else
                LcdQueueSmall(band, row + 2, false, text[row]);
        }
    }

    LcdTask();

    if (updated && res)
        memcpy(res, now, sizeof(now));

    return updated;
}
