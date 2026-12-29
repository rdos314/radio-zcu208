/*
 * Front panel: monitor, menu and keys. See panel.h.
 */
#include "xil_io.h"
#include "xgpio_l.h"
#include "xparameters.h"
#include "sleep.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "monitor.h"
#include "panel.h"
#include "settings.h"

/* lcd.c */
bool LcdPresent(void);
void LcdWriteSmall(int lcd, int row, bool inverted, const char *text);
void LcdClear(bool lcd0, bool lcd1);
uint8_t LcdGetKey(void);
bool LcdPicRestarted(void);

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
#define LINE_COUNT      (LINE_DEFAULTS + 1)

#define MENU_ROWS       4           // LCD rows 1 to 4; row 0 = title, row 5 = range or message
/* The PIC needs about 40 ms to draw a row. Rows that arrive while it draws are damaged; the
   cause is not known yet (see TestLink in adctest). */
#define ROW_US          50000

#define EDIT_SIZE       7
#define RETRY_COUNT     1000        // Calls between the attempts to read the EEPROM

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

static char shown[2][6][18];        // Text on the LCDs, first character '1' if inverted

static bool IsSetting(int line)
{
    return line >= LINE_SETTINGS && line < LINE_SETTINGS + SETTING_COUNT;
}

static void FormatValue(int id, int value, char *text, int size)
{
    if (setting_info[id].decimals)
        snprintf(text, size, "%d.%d", value / 10, value % 10);
    else
        snprintf(text, size, "%d", value);
}

/* False if the text is not a number */
static bool ParseValue(int id, const char *text, int *value)
{
    char *end;
    long val = strtol(text, &end, 10);

    if (end == text)
        return false;

    if (setting_info[id].decimals)
    {
        val *= 10;
        if (*end == '.')
        {
            end++;
            if (*end >= '0' && *end <= '9')
                val += *end++ - '0';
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
    LcdWriteSmall(lcd, row, inverted, line + 1);
    usleep(ROW_US);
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
        else
        {
            id = line - LINE_SETTINGS;
            if (selected && editing)
                snprintf(value, sizeof(value), "%s_", edit);
            else
                FormatValue(id, SettingsGet(menu_band, id), value, sizeof(value));
            snprintf(text, sizeof(text), "%-9s%7s", setting_info[id].name, value);
        }
        ShowRow(lcd, row + 1, selected, text);
    }

    if (message[0])
        ShowRow(lcd, 5, false, message);
    else if (IsSetting(menu_line))
    {
        id = menu_line - LINE_SETTINGS;
        FormatValue(id, setting_info[id].min[menu_band], low, sizeof(low));
        FormatValue(id, setting_info[id].max[menu_band], high, sizeof(high));
        snprintf(text, sizeof(text), "%s..%s %s", low, high, setting_info[id].unit);
        ShowRow(lcd, 5, false, text);
    }
    else
        ShowRow(lcd, 5, false, "");
}

/* Opens the menu on the LCD of a band; the other LCD shows the monitor */
static void OpenMenu(int band)
{
    if (menu_open)
        MonitorShow(1 - band, true);
    menu_open = true;
    menu_band = band;
    editing = false;
    MonitorShow(band, false);
    LcdClear(band == 0, band == 1);
    memset(shown, 0, sizeof(shown));
    ShowMenu();
}

static void CloseMenu(void)
{
    menu_open = false;
    editing = false;
    MonitorShow(menu_band, true);
}

static void EditKey(uint8_t key)
{
    int id = menu_line - LINE_SETTINGS;
    int len = strlen(edit);
    int value;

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
                SettingsApply();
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
            SettingsApply();
            message = "Defaults set";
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
    else if (menu_open)
    {
        if (editing)
            EditKey(key);
        else
            MenuKey(key);

        if (menu_open)
            ShowMenu();
    }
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
        SettingsApply();
    }
}

void PanelInit(void)
{
    PanelAdc(false);    // It may still be running from before a restart of the R5

    loaded = false;
    SettingsDefaults(0);
    SettingsDefaults(1);
    LoadSettings();
    if (!loaded)
        SettingsApply();

    menu_open = false;
    editing = false;
    LcdPicRestarted();
    MonitorShow(0, true);
    MonitorShow(1, true);
}

void PanelUpdate(void)
{
    uint8_t key;

    if (!loaded && ++retry >= RETRY_COUNT)
    {
        retry = 0;
        LoadSettings();
        if (loaded && menu_open)
            ShowMenu();
    }

    // The PIC has lost the text
    if (LcdPicRestarted())
    {
        MonitorReset();
        if (menu_open)
        {
            memset(shown, 0, sizeof(shown));
            ShowMenu();
        }
    }

    key = LcdGetKey();
    if (key)
        HandleKey(key);

    MonitorUpdate(NULL);
}
