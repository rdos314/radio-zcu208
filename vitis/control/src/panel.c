/*
 * Front panel: monitor, menu and keys. See panel.h.
 */
#include "xil_io.h"
#include "xgpio_l.h"
#include "xparameters.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "linuxapp.h"
#include "mailbox.h"
#include "monitor.h"
#include "panel.h"
#include "settings.h"
#include "simdir.h"

/* lcd.c */
bool LcdPresent(void);
uint8_t LcdGetKey(void);
bool LcdPicRestarted(void);

/* lcdqueue.c. MonitorUpdate calls LcdTask. */
void LcdQueueSmall(int lcd, int row, bool inverted, const char *text);
void LcdQueueLarge(int lcd, int row, const char *text);
void LcdQueueClear(bool lcd0, bool lcd1);
void LcdQueueFirst(int lcd);
void LcdTask(void);
bool LcdWorking(void);

/* Commands in the read pointer register of axi_dma.v. Linux writes its read position there,
   without bit 31, which does not start or stop the ADC. */
#define ADC_STOP        0x80000000
#define ADC_START       0x80000001

/* Key codes, see keymap_lut in pic/debug.c */
#define KEY_DEL         0x08
#define KEY_END         0x0D
#define KEY_ESC         0x1B
#define KEY_UP          0x81
#define KEY_DOWN        0x82
#define KEY_RIGHT       0x83
#define KEY_LEFT        0x84
#define KEY_F1          0x91
#define KEY_F2          0x92

/* Lines of the menu */
#define LINE_ADC        0
#define LINE_SETTINGS   1
#define LINE_SAVE       (LINE_SETTINGS + SETTING_COUNT)
#define LINE_DEFAULTS   (LINE_SAVE + 1)
#define LINE_DELAY      (LINE_DEFAULTS + 1)
#define LINE_COUNT      (LINE_DELAY + 1)

#define MENU_ROWS       4           // LCD rows 1 to 4; row 0 = title, row 5 = range or message

#define EDIT_SIZE       7
#define RETRY_COUNT     1000        // Calls between the attempts to read the EEPROM

/* Direction simulation */
#define DELAY_STEP      10          // Degrees
#define DELAY_RESULTS   2           // The first one may have signals from the last direction
#define DELAY_MAX_ERROR 10.0        // Degrees
#define DEGREE          "\x7F"      // Degree sign in the fonts of the PIC (pic/font.h)

static bool adc_on = false;
static bool loaded = false;         // The EEPROM has been read
static int retry = 0;

static bool menu_open = false;
static int menu_line = 0;
static int menu_top = 0;            // First line on the LCD
static int menu_band = 0;           // Also the LCD of the menu
static bool editing = false;
static bool edit_new = false;       // The first digit replaces the old value
static char edit[EDIT_SIZE + 1];
static const char *message = "";

static bool delay_open = false;         // The LCD of the menu controls the direction
static int delay_band;                  // Band under test, the one without the menu
static bool delay_auto;                 // Turns by itself
static int delay_set;                   // Degrees
static int delay_wait;                  // Results left until the direction is valid
static uint8_t delay_count;             // Number of the last result
static int delay_ok;
static int delay_bad;

static const char *adc_error = NULL;    // Set if the ADC does not work
static bool gain_error[2];
static bool gain_seen[2];               // ESC has removed the error from the LCD
static int gain_read[2][3];
static enum linux_app linux_app = LINUX_APP_STOPPED;

static char shown[2][6][18];        // Text on the LCDs, first character '1' if inverted

static bool IsSetting(int line)
{
    return line >= LINE_SETTINGS && line < LINE_SETTINGS + SETTING_COUNT;
}

/* 10 to the power of the number of decimals */
static int Scale(int id)
{
    int scale = 1;
    int i;

    for (i = 0; i < setting_info[id].decimals; i++)
        scale *= 10;
    return scale;
}

static void FormatValue(int id, int value, char *text, int size)
{
    int scale = Scale(id);

    if (setting_info[id].choices)
        snprintf(text, size, "%s", setting_info[id].choices[value]);
    else if (scale > 1)
        snprintf(text, size, "%d.%0*d", value / scale, setting_info[id].decimals, value % scale);
    else
        snprintf(text, size, "%d", value);
}

/* False if the text is not a number, or not one of the choices */
static bool ParseValue(int id, const char *text, int *value)
{
    const char *const *choices = setting_info[id].choices;
    char *end;
    long val = strtol(text, &end, 10);
    int scale = Scale(id);
    int i;

    if (choices)
    {
        for (i = 0; i <= setting_info[id].max[0]; i++)
        {
            if (strcmp(text, choices[i]) == 0)
            {
                *value = i;
                return true;
            }
        }
        return false;
    }

    if (end == text)
        return false;

    if (setting_info[id].decimals)
    {
        val *= scale;
        if (*end == '.')
        {
            end++;
            while (scale > 1 && *end >= '0' && *end <= '9')
            {
                scale /= 10;
                val += (*end++ - '0') * scale;
            }
        }
    }

    *value = (int)val;
    return *end == 0;
}

static void ShowRow(int lcd, int row, bool inverted, const char *text)
{
    char line[18];

    snprintf(line, sizeof(line), "%c%-16.16s", inverted ? '1' : '0', text);
    if (strcmp(line, shown[lcd][row]) == 0)
        return;

    strcpy(shown[lcd][row], line);
    LcdQueueSmall(lcd, row, inverted, line + 1);
}

static void ShowLarge(int lcd, int row, const char *text)
{
    char line[18];

    snprintf(line, sizeof(line), "L%-8.8s", text);
    if (strcmp(line, shown[lcd][2 * row]) == 0)
        return;

    strcpy(shown[lcd][2 * row], line);
    LcdQueueLarge(lcd, row, line + 1);
}

static const char *LinuxText(void)
{
    if (linux_app == LINUX_APP_STOPPED)
        return "App not running";
    if (SettingsGet(menu_band, SETTING_LINUX_OUT) != LINUX_TCP)
        return "App is running";
    return linux_app == LINUX_APP_CONNECTED ? "TCP connected" : "No TCP server";
}

static void ShowMenu(void)
{
    int lcd = menu_band;
    char text[40];
    char value[16];
    char low[16];
    char high[16];
    bool selected;
    int id;
    int line;
    int row;

    snprintf(text, sizeof(text), "%-9s%s", menu_band ? "HIGH" : "LOW", SettingsUnsaved(menu_band) ? "UNSAVED" : "");
    ShowRow(lcd, 0, false, text);

    for (row = 0; row < MENU_ROWS; row++)
    {
        line = menu_top + row;
        selected = line == menu_line;

        if (line == LINE_ADC)
            strcpy(text, adc_on ? "Stop ADC" : "Start ADC");
        else if (line == LINE_SAVE)
            strcpy(text, "Save");
        else if (line == LINE_DEFAULTS)
            strcpy(text, "Set defaults");
        else if (line == LINE_DELAY)
            strcpy(text, "Direction sim");
        else
        {
            id = line - LINE_SETTINGS;
            if (selected && editing)
                snprintf(value, sizeof(value), setting_info[id].choices ? "%s" : "%s_", edit);
            else
                FormatValue(id, SettingsGet(menu_band, id), value, sizeof(value));
            // 16 characters, with at least one space before the value
            snprintf(text, sizeof(text), "%-*.*s%s", 16 - (int)strlen(value), 15 - (int)strlen(value),
                     setting_info[id].name, value);
        }
        ShowRow(lcd, row + 1, selected, text);
    }

    if (message[0])
        ShowRow(lcd, 5, false, message);
    else if (IsSetting(menu_line))
    {
        id = menu_line - LINE_SETTINGS;
        if (setting_info[id].choices && editing)
            strcpy(text, "LEFT/RIGHT, END");
        else if (id == SETTING_LINUX_OUT)
            strcpy(text, LinuxText());
        else
        {
            FormatValue(id, setting_info[id].min[menu_band], low, sizeof(low));
            FormatValue(id, setting_info[id].max[menu_band], high, sizeof(high));
            snprintf(text, sizeof(text), "%s..%s %s", low, high, setting_info[id].unit);
        }
        ShowRow(lcd, 5, false, text);
    }
    else
        ShowRow(lcd, 5, false, "");
}

static void ShowGainError(int band)
{
    char text[40];

    LcdQueueClear(band == 0, band == 1);
    LcdQueueLarge(band, 0, "GAIN ERR");
    snprintf(text, sizeof(text), "Set %d dB, read:", SettingsGet(band, SETTING_GAIN));
    LcdQueueSmall(band, 2, false, text);
    snprintf(text, sizeof(text), "%d %d %d", gain_read[band][0], gain_read[band][1], gain_read[band][2]);
    LcdQueueSmall(band, 3, false, text);
    LcdQueueSmall(band, 5, false, "ESC = continue");
}

/* Shows the monitor or the gain error on an LCD without a menu */
static void ShowLcd(int band)
{
    if (gain_error[band] && !gain_seen[band])
    {
        MonitorShow(band, false);
        ShowGainError(band);
    }
    else
        MonitorShow(band, true);
}

/* Uses the settings, and checks the gain */
static void Apply(void)
{
    bool old;
    int band;

    SettingsApply();

    for (band = 0; band < 2; band++)
    {
        old = gain_error[band];
        gain_error[band] = !SettingsGainOk(band, gain_read[band]);
        if (!gain_error[band])
            gain_seen[band] = false;
        if (gain_error[band] != old && !(menu_open && menu_band == band))
            ShowLcd(band);
    }
}

/* Error: what row 4 shows after the band under test; angle < 0 = no direction */
static void ShowDelay(double angle, const char *error)
{
    char text[40];

    snprintf(text, sizeof(text), "Set%4d" DEGREE, delay_set);
    ShowLarge(menu_band, 0, text);

    if (angle >= 0.0)
        snprintf(text, sizeof(text), "Got%4d" DEGREE, (int)(angle + 0.5) % 360);
    else
        strcpy(text, "Got ---" DEGREE);
    ShowLarge(menu_band, 1, text);

    snprintf(text, sizeof(text), "%s %s", delay_band ? "HIGH" : "LOW", error);
    ShowRow(menu_band, 4, false, text);

    snprintf(text, sizeof(text), delay_auto ? "OK %d BAD %d" : "PAUSED %d/%d", delay_ok, delay_bad);
    ShowRow(menu_band, 5, false, text);
}

static bool SetDelay(void)
{
    delay_wait = DELAY_RESULTS;
    return SimDirSet(delay_set, (double)SettingsGet(delay_band, SETTING_ANT_DIST) / 100.0);
}

static void ClearMenuLcd(void)
{
    LcdQueueClear(menu_band == 0, menu_band == 1);
    memset(shown, 0, sizeof(shown));
}

static void OpenDelay(void)
{
    delay_band = 1 - menu_band;
    delay_set = 0;
    delay_auto = true;
    delay_ok = 0;
    delay_bad = 0;

    if (!SetDelay())
    {
        message = delay_band ? "HIGH dist > 280" : "LOW dist > 280";
        return;
    }

    delay_open = true;
    ClearMenuLcd();
    ShowDelay(-1.0, adc_on ? "" : "ADC is off");
}

static void CloseDelay(void)
{
    if (delay_open)
    {
        delay_open = false;
        SimDirOff();
        ClearMenuLcd();
    }
}

static void DelayKey(uint8_t key)
{
    switch (key)
    {
        case KEY_LEFT:
        case KEY_RIGHT:
            delay_auto = false;
            delay_set = (delay_set + (key == KEY_RIGHT ? DELAY_STEP : 360 - DELAY_STEP)) % 360;
            SetDelay();
            ShowDelay(-1.0, adc_on ? "" : "ADC is off");
            break;

        case KEY_END:
            delay_auto = !delay_auto;
            delay_wait = DELAY_RESULTS;
            ShowDelay(-1.0, adc_on ? "" : "ADC is off");
            break;

        case KEY_ESC:
            CloseDelay();
            ShowMenu();
            break;
    }
}

/* Called for new results of the monitor */
static void UpdateDelay(const struct monitor_result *res)
{
    char text[40];
    double error;

    if (res->count == delay_count)
        return;
    delay_count = res->count;

    if (!res->samples)
    {
        delay_wait = DELAY_RESULTS;
        ShowDelay(-1.0, adc_on ? "no samples" : "ADC is off");
        return;
    }

    if (delay_wait > 1)
    {
        delay_wait--;
        return;
    }

    if (res->signal)
    {
        error = remainder(res->angle - (double)delay_set, 360.0);
        snprintf(text, sizeof(text), "err %6.1f" DEGREE, error);
    }
    else
    {
        error = 360.0;
        strcpy(text, "no signal");
    }

    if (delay_auto)
    {
        if (fabs(error) <= DELAY_MAX_ERROR)
            delay_ok++;
        else
            delay_bad++;
    }

    ShowDelay(res->signal ? res->angle : -1.0, text);

    if (delay_auto)
    {
        delay_set = (delay_set + DELAY_STEP) % 360;
        SetDelay();
    }
}

/* Opens the menu on the LCD of a band; the other LCD shows the monitor */
static void OpenMenu(int band)
{
    bool other = menu_open;

    CloseDelay();
    menu_open = true;
    menu_band = band;
    if (other)
        ShowLcd(1 - band);
    editing = false;
    MonitorShow(band, false);
    LcdQueueClear(band == 0, band == 1);
    LcdQueueFirst(band);
    memset(shown, 0, sizeof(shown));
    ShowMenu();
}

static void CloseMenu(void)
{
    CloseDelay();
    menu_open = false;
    editing = false;
    LcdQueueFirst(-1);
    ShowLcd(menu_band);
}

static void EditKey(uint8_t key)
{
    int id = menu_line - LINE_SETTINGS;
    int len = strlen(edit);
    int value;

    // A choice is only changed with LEFT and RIGHT
    if (setting_info[id].choices && ((key >= '0' && key <= '9') || key == '.' || key == KEY_DEL))
        return;

    if ((key >= '0' && key <= '9') || key == '.')
    {
        if (edit_new)
            len = 0;
        if (key == '.' && (!setting_info[id].decimals || memchr(edit, '.', len)))
            return;
        if (len < EDIT_SIZE - 1)
        {
            edit[len] = key;
            edit[len + 1] = 0;
        }
        edit_new = false;
        return;
    }

    edit_new = false;

    switch (key)
    {
        case KEY_DEL:
            if (len)
                edit[len - 1] = 0;
            break;

        case KEY_LEFT:
        case KEY_RIGHT:
            if (!ParseValue(id, edit, &value))
                value = SettingsGet(menu_band, id);
            value += key == KEY_RIGHT ? 1 : -1;
            if (value >= setting_info[id].min[menu_band] && value <= setting_info[id].max[menu_band])
                FormatValue(id, value, edit, sizeof(edit));
            break;

        case KEY_END:
            if (ParseValue(id, edit, &value) && SettingsSet(menu_band, id, value))
            {
                if (id == SETTING_GAIN)
                    gain_seen[menu_band] = false;
                Apply();
                if (id == SETTING_GAIN && gain_error[menu_band])
                    message = "GAIN FAILED";
                editing = false;
            }
            else
                message = "Not allowed";
            break;

        case KEY_ESC:
            editing = false;
            break;
    }
}

static void RunLine(void)
{
    int id;

    switch (menu_line)
    {
        case LINE_ADC:
            PanelAdc(!adc_on);
            message = adc_on ? "ADC started" : "ADC stopped";
            break;

        case LINE_SAVE:
            message = loaded && SettingsSave(menu_band) ? "Saved" : "SAVE FAILED";
            break;

        case LINE_DEFAULTS:
            SettingsDefaults(menu_band);
            gain_seen[menu_band] = false;
            Apply();
            message = gain_error[menu_band] ? "GAIN FAILED" : "Defaults set";
            break;

        case LINE_DELAY:
            OpenDelay();
            break;

        default:
            id = menu_line - LINE_SETTINGS;
            FormatValue(id, SettingsGet(menu_band, id), edit, sizeof(edit));
            editing = true;
            edit_new = true;
            break;
    }
}

static void MenuKey(uint8_t key)
{
    switch (key)
    {
        case KEY_UP:
            menu_line = (menu_line + LINE_COUNT - 1) % LINE_COUNT;
            break;

        case KEY_DOWN:
            menu_line = (menu_line + 1) % LINE_COUNT;
            break;

        case KEY_END:
            RunLine();
            break;

        case KEY_ESC:
            CloseMenu();
            break;
    }

    if (menu_line < menu_top)
        menu_top = menu_line;
    if (menu_line >= menu_top + MENU_ROWS)
        menu_top = menu_line - MENU_ROWS + 1;
}

static void HandleKey(uint8_t key)
{
    int band;

    message = "";

    if (key == KEY_F1 || key == KEY_F2)
    {
        band = key == KEY_F2 ? 1 : 0;
        if (menu_open && menu_band == band)
            CloseMenu();
        else
            OpenMenu(band);
    }
    else if (delay_open)
        DelayKey(key);
    else if (menu_open)
    {
        if (editing)
            EditKey(key);
        else
            MenuKey(key);

        if (menu_open && !delay_open)
            ShowMenu();
    }
    else if (key == KEY_ESC)
    {
        for (band = 0; band < 2; band++)
        {
            if (gain_error[band] && !gain_seen[band])
            {
                gain_seen[band] = true;
                ShowLcd(band);
            }
        }
    }
}

bool PanelWorking(void)
{
    return LcdWorking();
}

void PanelAdc(bool on)
{
    XGpio_WriteReg(XPAR_GPIO_LINUX_PTR_BASEADDR, XGPIO_DATA2_OFFSET, on ? ADC_START : ADC_STOP);
    adc_on = on;
}

/* The front panel can be started after the FPGA, so this is repeated until it answers */
static void LoadSettings(void)
{
    if (LcdPresent() && SettingsLoad())
    {
        loaded = true;
        Apply();
    }
}

void PanelInit(void)
{
    PanelAdc(false);    // It may still be running from before a restart of the R5

    adc_error = NULL;
    gain_seen[0] = false;
    gain_seen[1] = false;
    menu_open = false;
    editing = false;
    delay_open = false;
    SimDirOff();

    loaded = false;
    SettingsDefaults(0);
    SettingsDefaults(1);
    LoadSettings();
    if (!loaded)
        Apply();

    LcdPicRestarted();
    ShowLcd(0);
    ShowLcd(1);
}

static void ShowAdcError(void)
{
    int lcd;

    LcdQueueClear(true, true);
    for (lcd = 0; lcd < 2; lcd++)
    {
        LcdQueueLarge(lcd, 0, "ADC");
        LcdQueueLarge(lcd, 1, "FAILED");
        LcdQueueSmall(lcd, 5, false, adc_error);
    }
}

void PanelAdcFailed(const char *text)
{
    PanelAdc(false);
    adc_error = text;
    ShowAdcError();
}

void PanelUpdate(void)
{
    struct monitor_result res[2];
    uint8_t key;
    int band;
    enum linux_app app;

    if (adc_error)
    {
        // The front panel can be started later
        if (LcdPicRestarted())
            ShowAdcError();
        LcdGetKey();
        LcdTask();
        return;
    }

    if (!loaded && ++retry >= RETRY_COUNT)
    {
        retry = 0;
        LoadSettings();
        if (loaded && menu_open && !delay_open)
            ShowMenu();
    }

    // The PIC has lost the text
    if (LcdPicRestarted())
    {
        MonitorReset();
        for (band = 0; band < 2; band++)
        {
            if (menu_open && menu_band == band)
            {
                memset(shown, 0, sizeof(shown));
                if (delay_open)
                    ShowDelay(-1.0, "");
                else
                    ShowMenu();
            }
            else if (gain_error[band] && !gain_seen[band])
                ShowGainError(band);
        }
    }

    // Without the front panel, the line can have anything
    key = LcdGetKey();
    if (key && LcdWorking())
        HandleKey(key);

    app = LinuxAppState();
    if (app != linux_app)
    {
        linux_app = app;
        if (menu_open && !delay_open)
            ShowMenu();
    }

    if (MonitorUpdate(res) && delay_open)
        UpdateDelay(&res[delay_band]);
}
