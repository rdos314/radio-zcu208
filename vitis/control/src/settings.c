/*
 * Settings of the detector and the front panel, saved in the EEPROM of the front panel.
 *
 * EEPROM: one DWORD per setting, value in the low 16 bits and its complement in the high
 * 16 bits. An unprogrammed DWORD (0xFFFFFFFF) is never valid.
 */
#include "xil_io.h"
#include "xparameters.h"
#include <math.h>
#include <string.h>
#include "linuxapp.h"
#include "mailbox.h"
#include "settings.h"

#define PI              3.1415926535897932384626433832795028841971693993751
#define SPEED_OF_LIGHT  299792458.0 // m/s
#define FS              4000.0
#define DECIMATE        8
#define LOW_CENTER      46.0        // MHz, for the length of the shortest signal
#define HIGH_CENTER     189.0

#define CMD_CONFIG      5
#define CONFIG_COUNT    13

struct bram_config_t
{
    uint32_t cmd;
    uint32_t status;
    int32_t config_arr[255];
};

/* lcd.c */
bool LcdEepromRead(int index, uint32_t *val);
bool LcdEepromWrite(int index, uint32_t val);

/* In the application */
void SetGain(int band, int val);
int GetGain(int band, int device);

static const char *const linux_output_name[LINUX_OUTPUT_COUNT] = { "Ignore", "Stdout", "TCP" };

/* The defaults of "Max antdiff" and "Min periods" depend on the length of the detection filters
   (fir_doa_*): shorter filters let the phase change faster and extend the pulses less */
const struct setting_info setting_info[SETTING_COUNT] =
{
    /* name        unit   dec common   min             max               default */
    { "Min level", "",    0, false, {     1,    1 }, { 32767, 32767 }, {  100,  100 }, NULL },
    { "Min freq",  "MHz", 1, false, {   300, 1700 }, {   650,  2100 }, {  420, 1850 }, NULL },
    { "Max freq",  "MHz", 1, false, {   300, 1700 }, {   650,  2100 }, {  500, 1950 }, NULL },
    { "Max antdiff", "MHz", 2, false, {     1,    1 }, {   195,   195 }, {  143,  191 }, NULL },
    { "Min periods", "",    1, false, {     1,    1 }, {    50,    50 }, {    6,   10 }, NULL },
    { "Shadow",    "deg", 0, false, {     0,    0 }, {    90,    90 }, {   15,   15 }, NULL },
    { "Ant dist",  "cm",  0, false, {    20,   20 }, {   500,   500 }, {  200,   50 }, NULL },
    { "Ant error", "%",   1, false, {     0,    0 }, {   500,   500 }, {   70,  170 }, NULL },
    { "LED time",  "us",  0, false, {   500,  500 }, { 65535, 65535 }, { 1000, 1000 }, NULL },
    { "LCD time",  "ms",  0, true,  {    10,   10 }, { 65535, 65535 }, {  500,  500 }, NULL },
    { "Gain",      "dB",  0, false, {    -6,   -6 }, {    26,    26 }, {    0,    0 }, NULL },
    { "Linux out", "",    0, true,  {     0,    0 }, { LINUX_OUTPUT_COUNT - 1, LINUX_OUTPUT_COUNT - 1 },
      { LINUX_IGNORE, LINUX_IGNORE }, linux_output_name },
};

static int current[2][SETTING_COUNT];
static uint32_t stored[2][SETTING_COUNT];   // Contents of the EEPROM

static uint32_t Encode(int value)
{
    uint32_t low = (uint32_t)value & 0xFFFF;

    return ((~low & 0xFFFF) << 16) | low;
}

static bool InRange(int band, int id, int value)
{
    return value >= setting_info[id].min[band] && value <= setting_info[id].max[band];
}

static bool Decode(int band, int id, uint32_t data, int *value)
{
    uint32_t low = data & 0xFFFF;

    if ((data >> 16) != (~low & 0xFFFF))
        return false;

    *value = setting_info[id].min[band] < 0 ? (int)(int16_t)low : (int)low;
    return InRange(band, id, *value);
}

int SettingsGet(int band, int id)
{
    return current[band][id];
}

bool SettingsSet(int band, int id, int value)
{
    if (!InRange(band, id, value))
        return false;
    if (id == SETTING_MIN_FREQ && value >= current[band][SETTING_MAX_FREQ])
        return false;
    if (id == SETTING_MAX_FREQ && value <= current[band][SETTING_MIN_FREQ])
        return false;

    current[band][id] = value;
    if (setting_info[id].common)
        current[1 - band][id] = value;
    return true;
}

void SettingsDefaults(int band)
{
    int id;

    for (id = 0; id < SETTING_COUNT; id++)
    {
        current[band][id] = setting_info[id].def[band];
        if (setting_info[id].common)
            current[1 - band][id] = current[band][id];
    }
}

bool SettingsLoad(void)
{
    uint32_t data[2][SETTING_COUNT];
    int band;
    int id;

    for (band = 0; band < 2; band++)
        for (id = 0; id < SETTING_COUNT; id++)
            if (!LcdEepromRead(32 * band + id, &data[band][id]))
                return false;

    memcpy(stored, data, sizeof(stored));

    for (band = 0; band < 2; band++)
    {
        for (id = 0; id < SETTING_COUNT; id++)
            if (!Decode(band, id, data[band][id], &current[band][id]))
                current[band][id] = setting_info[id].def[band];

        if (current[band][SETTING_MIN_FREQ] >= current[band][SETTING_MAX_FREQ])
        {
            current[band][SETTING_MIN_FREQ] = setting_info[SETTING_MIN_FREQ].def[band];
            current[band][SETTING_MAX_FREQ] = setting_info[SETTING_MAX_FREQ].def[band];
        }
    }

    // The FPGA uses the common ones of the low band
    for (id = 0; id < SETTING_COUNT; id++)
        if (setting_info[id].common)
            current[1][id] = current[0][id];

    return true;
}

static bool SaveOne(int band, int id)
{
    uint32_t data = Encode(current[band][id]);

    if (data == stored[band][id])
        return true;
    if (!LcdEepromWrite(32 * band + id, data))
        return false;

    stored[band][id] = data;
    return true;
}

bool SettingsSave(int band)
{
    bool ok = true;
    int id;

    for (id = 0; id < SETTING_COUNT; id++)
    {
        if (!SaveOne(band, id))
            ok = false;
        if (setting_info[id].common && !SaveOne(1 - band, id))
            ok = false;
    }
    return ok;
}

bool SettingsUnsaved(int band)
{
    int id;

    for (id = 0; id < SETTING_COUNT; id++)
        if (Encode(current[band][id]) != stored[band][id])
            return true;

    return false;
}

static double DistSamples(double dist, int decimate)
{
    return dist * FS / (double)decimate * 1000.0 * 1000.0 / SPEED_OF_LIGHT;
}

/* The values for the FPGA, in the order of the configuration index */
static void CalcConfig(int band, int32_t config[CONFIG_COUNT])
{
    const int *set = current[band];
    double dist = (double)set[SETTING_ANT_DIST] / 100.0;
    double center = band ? HIGH_CENTER : LOW_CENTER;

    config[0] = set[SETTING_MIN_ENV];
    config[1] = (int32_t)((double)DECIMATE * ((double)set[SETTING_MIN_FREQ] / 10.0) / FS * (double)0x100000);
    config[2] = (int32_t)((double)DECIMATE * ((double)set[SETTING_MAX_FREQ] / 10.0) / FS * (double)0x100000);
    config[3] = (int32_t)((double)DECIMATE * ((double)set[SETTING_MAX_DOA_DIFF] / 100.0) / FS * (double)0x100000);  // Phase change per sample, max 4095
    config[4] = (int32_t)(FS / center * ((double)set[SETTING_MIN_PERIODS] / 10.0));
    config[5] = (int32_t)(1.0 / DistSamples(dist, DECIMATE) * (1 << 28) + 0.5);
    config[6] = (int32_t)((1.0 - cos((double)set[SETTING_SHADOW] * PI / 180.0)) * (1 << 19) + 0.5);
    config[7] = (int32_t)(DistSamples(dist, 1) / 3.0 * (1 << 12) + 0.5);
    config[8] = (int32_t)(DistSamples(dist, DECIMATE) * (1 << 16) + 0.5);
    config[9] = (int32_t)(1000.0 * SPEED_OF_LIGHT / (center * 1000.0 * 1000.0) / dist + 0.5);  // Cycles to 0.1 % of dist
    config[10] = set[SETTING_ANT_ERROR];
    config[11] = set[SETTING_LED_US];
    config[12] = set[SETTING_LCD_MS];
}

void SettingsApply(void)
{
    volatile struct bram_config_t *bram = (volatile struct bram_config_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
    int32_t config[CONFIG_COUNT];
    uint8_t counter;
    int band;
    int i;

    for (band = 0; band < 2; band++)
    {
        CalcConfig(band, config);

        counter = bram->status & 0xFF;

        for (i = 0; i < CONFIG_COUNT; i++)
            bram->config_arr[i] = config[i];

        bram->cmd = CMD_CONFIG | (band << 8) | (CONFIG_COUNT << 16);

        while ((bram->status & 0xFF) == counter)
            ;

        bram->cmd = 0;

        SetGain(band, current[band][SETTING_GAIN]);
    }

    LinuxAppSetOutput(current[0][SETTING_LINUX_OUT]);
}

bool SettingsGainOk(int band, int read[3])
{
    bool ok = true;
    int i;

    for (i = 0; i < 3; i++)
    {
        read[i] = GetGain(band, i);
        if (read[i] != current[band][SETTING_GAIN])
            ok = false;
    }
    return ok;
}
