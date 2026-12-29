#include "xil_io.h"
#include "xgpio_l.h"

#include "xparameters.h"
#include "xtmrctr.h"
#include "sleep.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "math.h"
#include "memory.h"
#include "../control/src/monitor.h"
#include "../control/src/panel.h"

/* In ../control/src/lcd.c */
bool LcdPresent(void);
void LcdWriteSmall(int lcd, int row, bool inverted, const char *text);
void LcdWriteLarge(int lcd, int row, const char *text);
void LcdClear(bool lcd0, bool lcd1);
uint8_t LcdGetKey(void);
bool LcdPicRestarted(void);
bool LcdEepromRead(int index, uint32_t *val);
bool LcdEepromWrite(int index, uint32_t val);


#define PI              3.1415926535897932384626433832795028841971693993751
#define DEG2RAD         (PI / 180.0)
#define RAD2DEG         (180.0 / PI)
#define SPEED_OF_LIGHT  299792458.0 // m/s
#define LOW_DIST        2.0 // m
#define HIGH_DIST       0.5 // m
#define FS              4000.0

// Simulator delay line: 8 binary-weighted bits per channel
#define SIM_MAX_DELAY   9.35 // ns, measured with all bits set
#define SIM_DELAY_STEP  (SIM_MAX_DELAY / 255.0) // ns, about 0.035

#define CMD_LOAD		1
#define CMD_START_ADC	2
#define CMD_START_SIM	3
#define CMD_STOP		4
#define CMD_CONFIG		5

// The detector settings must be the same as in control.c
#define CONFIG_MIN_ENV             0
#define CONFIG_MIN_INCR            1
#define CONFIG_MAX_INCR            2
#define CONFIG_MAX_DOA_DIFF        3
#define CONFIG_MIN_SAMPLES         4
#define CONFIG_INV_SAMPLE_DIST     5
#define CONFIG_SHADOW_ANGLE        6
#define CONFIG_SAMPLE_FACTOR       7
#define CONFIG_SAMPLE_DIST         8
#define CONFIG_ANTENNA_PROMILLE    9
#define CONFIG_MAX_ANTENNA_ERROR  10
#define CONFIG_MONITOR_US         11

#define MONITOR_US      1000    // LED interval
#define LCD_MS          500     // LCD interval

struct bram_control_t
{
	uint32_t cmd;
	uint32_t status;
	int16_t sample_arr[4092];
};


static int16_t sample_arr[4092];

void LoadSamples(volatile struct bram_control_t *control, char channel, uint16_t *arr, int size)
{
	int i;
	char counter = control->status & 0xFF;
	
	for (i = 0;  i < size; i++)
		control->sample_arr[i] = arr[i];
	
	control->cmd = CMD_LOAD | (channel << 8) | (size << 16);
	
	while ((control->status & 0xFF) == counter)
		;
	
	control->cmd = 0;
}

int GenerateMorlet(double f, double periods, int16_t amp, double mdiff)
{
    int p;
    int size;
    double dval;
    double rho;
    double mult;
    double gaus;
    double incr;
    double i, r;
    double diff;

    // Extra path length in samples, positive arrives later
    diff = 1000000.0 * FS / SPEED_OF_LIGHT * mdiff;

    incr = 2.0 * PI * f / FS;

    dval = periods * FS / f;
    size = (int)(dval + 0.5);
    if ((size % 2) == 0)
        size++;

    size = size / 2;

    rho = periods / incr;
    mult = -0.5 / rho / rho;

    for (p = 0; p <= size; p++)
    {
        dval = (double)p - diff;
        gaus = exp(mult * dval * dval);
        r = gaus * cos(dval * incr);
        sample_arr[size+p] = (int16_t)(r * amp);

        dval = -(double)p - diff;
        gaus = exp(mult * dval * dval);
        r = gaus * cos(dval * incr);
        sample_arr[size-p] = (int16_t)(r * amp);
    }
	return 2 * size + 1;
}

int GenerateCos(double f, double periods, int16_t amp, double mdiff)
{
    int p;
    int size;
    double dval;
    double incr;
    double r;
    double diff;

    // Extra path length in samples, positive arrives later
    diff = 1000000.0 * FS / SPEED_OF_LIGHT * mdiff;

    incr = 2.0 * PI * f / FS;

    dval = periods * FS / f;
    size = (int)(dval + 0.5);

    for (p = 0; p < size; p++)
    {
        dval = (double)p - diff;
        r = cos(dval * incr);
        sample_arr[p] = (int16_t)(r * amp);
    }
	return size;
}

int GenerateZero(double f, double periods)
{
    int p;
    int size;
    double dval;

    dval = periods * FS / f;
    size = (int)(dval + 0.5);

    for (p = 0; p < size; p++)
        sample_arr[p] = 0;

	return size;
}

/* Relative path length in m to the N, E and W antennas, for a signal coming
   from the given compass direction. The antennas form an equilateral triangle
   with side antenna_dist. The antenna closest to the source gets the lowest
   value, and the average is zero. */
void CalcDist(double compass_deg, double antenna_dist, double dist[3])
{
    double angle_rad = compass_deg * DEG2RAD;
    double xc = sin(angle_rad);
    double yc = cos(angle_rad);
    double xp[3];
    double yp[3];
    int i;
    double val;
    double avg;

    xp[0] = 0.0;
    yp[0] = antenna_dist / sqrt(3.0);
    
    xp[1] = 0.5 * antenna_dist;
    yp[1] = -0.5 * yp[0];
    
    xp[2] = -xp[1];
    yp[2] =  yp[1];

    avg = 0.0;
    for (i = 0; i < 3; i++)
    {
        val = -(xc * xp[i] + yc * yp[i]);
        avg += val;
        dist[i] = val;
    }
    
    avg = avg / 3.0;

    for (i = 0; i < 3; i++)
        dist[i] -= avg;    
}

void CalcLowDist(double compass_deg, double dist[3])
{
    CalcDist(compass_deg, LOW_DIST, dist);
}

void CalcHighDist(double compass_deg, double dist[3])
{
    CalcDist(compass_deg, HIGH_DIST, dist);
}

void LoadLowZero(double f, double periods)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
    int size;
    
	size = GenerateZero(f, periods);
	LoadSamples(control, 0, sample_arr, size);
	LoadSamples(control, 1, sample_arr, size);
	LoadSamples(control, 2, sample_arr, size);
}

void LoadHighZero(double f, double periods)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
    int size;
    
	size = GenerateZero(f, periods);
	LoadSamples(control, 4, sample_arr, size);
	LoadSamples(control, 5, sample_arr, size);
	LoadSamples(control, 6, sample_arr, size);
}

void LoadLowMorlet(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcLowDist(angle, dist);

    size = GenerateMorlet(f, periods, amp, dist[0]);
	LoadSamples(control, 0, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[1]);
	LoadSamples(control, 1, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[2]);
	LoadSamples(control, 2, sample_arr, size);
}

void LoadHighMorlet(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcHighDist(angle, dist);

    size = GenerateMorlet(f, periods, amp, dist[0]);
	LoadSamples(control, 4, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[1]);
	LoadSamples(control, 5, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[2]);
	LoadSamples(control, 6, sample_arr, size);
}

void LoadLowCos(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcLowDist(angle, dist);

    size = GenerateCos(f, periods, amp, dist[0]);
    LoadSamples(control, 0, sample_arr, size);

    size = GenerateCos(f, periods, amp, dist[1]);
	LoadSamples(control, 1, sample_arr, size);

    size = GenerateCos(f, periods, amp, dist[2]);
	LoadSamples(control, 2, sample_arr, size);
}

void LoadHighCos(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcHighDist(angle, dist);

    size = GenerateCos(f, periods, amp, dist[0]);
	LoadSamples(control, 4, sample_arr, size);

    size = GenerateCos(f, periods, amp, dist[1]);
	LoadSamples(control, 5, sample_arr, size);
    
    size = GenerateCos(f, periods, amp, dist[2]);
	LoadSamples(control, 6, sample_arr, size);
}

void StartSim()
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;

	control->cmd = CMD_START_SIM;
	control->cmd = 0;
}

void WriteGain(int band, int address, uint8_t val)
{
    int data = 0;

    data |= val;
    data |= address << 8;
    data |= band << 13;

    while ((XGpio_ReadReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA2_OFFSET) & 0x8000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data | 0x8000);
    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data);
}

uint8_t ReadGain(int band, int device, int address)
{
    uint32_t reg;
    int data = 0x4000;

    data |= address << 8;
    data |= device << 11;
    data |= band << 13;

    while ((XGpio_ReadReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA2_OFFSET) & 0x8000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data | 0x8000);
    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data);

    do 
    {
        reg = XGpio_ReadReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA2_OFFSET);
    } while ((reg & 0x8000) != 0);

    return (char)(reg & 0xFF);
}


void SetGain(int band, int val)
{
    uint8_t dval;
    
    if (val < -6)
        val = -6;
    
    if (val > 26)
        val = 26;

    dval = 26 - (uint8_t)val;
    
    WriteGain(band, 2, dval);
}

int GetGain(int band, int device)
{
    uint8_t dval;
    int val;

    if (device < 0 || device > 2)
        return -999; // Invalid device (3 is NOP)

    dval = ReadGain(band, device, 2);

    val = 26 - (int)dval;
    
    return val;
}

/* Convert a delay in ns to the nearest delay line setting */
static uint8_t SimDelayToCode(double ns)
{
    if (ns <= 0.0)
        return 0;

    if (ns >= SIM_MAX_DELAY)
        return 255;

    return (uint8_t)(ns / SIM_DELAY_STEP + 0.5);
}

void WriteSim(uint8_t n, uint8_t e, uint8_t w)
{
    int data = 0;

    data |= n;
    data |= e << 8;
    data |= w << 16;

    while ((XGpio_ReadReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA2_OFFSET) & 0x80000000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA_OFFSET, data | 0x80000000);
    XGpio_WriteReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA_OFFSET, data);

    while ((XGpio_ReadReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA2_OFFSET) & 0x80000000) != 0)
        ;
}

/* Set the delay of each channel in ns, 0 to SIM_MAX_DELAY */
void SetSim(double n, double e, double w)
{
    WriteSim(SimDelayToCode(n), SimDelayToCode(e), SimDelayToCode(w));
}

/* Set the delays for a signal coming from the given compass direction, with
   antenna_dist m between the antennas. The antenna closest to the source gets
   zero delay. antenna_dist can be at most 2.8 m, or the delays will saturate. */
void SetSimAngle(double compass_deg, double antenna_dist)
{
    double dist[3];
    double ns[3];
    double min;
    int i;

    CalcDist(compass_deg, antenna_dist, dist);

    min = dist[0];
    for (i = 1; i < 3; i++)
        if (dist[i] < min)
            min = dist[i];

    for (i = 0; i < 3; i++)
        ns[i] = (dist[i] - min) * 1.0e9 / SPEED_OF_LIGHT;

    SetSim(ns[0], ns[1], ns[2]);
}

/*****************************************************************************/
/* Detector settings, same as in control.c                                   */
/*****************************************************************************/
static int config_count = 0;
static int32_t config_arr[2][32];

void SetConfig(int index, int low_value, int high_value)
{
    if (index >= config_count)
        config_count = index + 1;

    config_arr[0][index] = low_value;
    config_arr[1][index] = high_value;
}

void LoadConfig()
{
    volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
    volatile int32_t *data = (volatile int32_t *)control->sample_arr;
    uint8_t counter;
    int band;
    int i;

    for (band = 0; band < 2; band++)
    {
        counter = control->status & 0xFF;

        for (i = 0; i < config_count; i++)
            data[i] = config_arr[band][i];

        control->cmd = CMD_CONFIG | (band << 8) | (config_count << 16);

        while ((control->status & 0xFF) == counter)
            ;

        control->cmd = 0;
    }
}

int CalcIncr(double f, int decimate)
{
    return (int)((double)decimate * f / FS * (double)0x100000);
}

int CalcSamples(double f, double periods)
{
    return (int)(FS / f * periods);
}

/* Distance in samples after decimation */
double CalcDistSamples(double dist, int decimate)
{
    return dist * FS / (double)decimate * 1000.0 * 1000.0 / SPEED_OF_LIGHT;
}

int CalcSampleDistance(double dist, int decimate)
{
    return (int)(CalcDistSamples(dist, decimate) * (1 << 16) + 0.5);
}

int CalcInvSampleDistance(double dist, int decimate)
{
    return (int)(1.0 / CalcDistSamples(dist, decimate) * (1 << 28) + 0.5);
}

int CalcShadowAngle(double angle)
{
    return (int)((1.0 - cos(angle * PI / 180.0)) * (1 << 19) + 0.5);
}

int CalcSampleFactor(double dist)
{
    return (int)(CalcDistSamples(dist, 1) / 3.0 * (1 << 12) + 0.5);
}

int CalcAntennaPromille(double dist, int decimate)
{
    return (int)(SPEED_OF_LIGHT / FS * (double)decimate / 1000.0 / 2.0 / dist * (1 << 4) + 0.5);
}

void ConfigDetector()
{
    SetConfig(CONFIG_MIN_ENV, 100, 100);
    SetConfig(CONFIG_MIN_INCR, CalcIncr(42.0, 8), CalcIncr(185.0, 8));
    SetConfig(CONFIG_MAX_INCR, CalcIncr(50.0, 8), CalcIncr(195.0, 8));
    SetConfig(CONFIG_MAX_DOA_DIFF, 3000, 4000);
    SetConfig(CONFIG_MIN_SAMPLES, CalcSamples(46.0, 0.6), CalcSamples(189.0, 1.0));
    SetConfig(CONFIG_INV_SAMPLE_DIST, CalcInvSampleDistance(LOW_DIST, 8), CalcInvSampleDistance(HIGH_DIST, 8));
    SetConfig(CONFIG_SHADOW_ANGLE, CalcShadowAngle(15.0), CalcShadowAngle(15.0));
    SetConfig(CONFIG_SAMPLE_FACTOR, CalcSampleFactor(LOW_DIST), CalcSampleFactor(HIGH_DIST));
    SetConfig(CONFIG_SAMPLE_DIST, CalcSampleDistance(LOW_DIST, 8), CalcSampleDistance(HIGH_DIST, 8));
    SetConfig(CONFIG_ANTENNA_PROMILLE, CalcAntennaPromille(LOW_DIST, 8), CalcAntennaPromille(HIGH_DIST, 8));
    SetConfig(CONFIG_MAX_ANTENNA_ERROR, 50, 100);
    SetConfig(CONFIG_MONITOR_US, MONITOR_US, MONITOR_US);
    SetConfig(CONFIG_LCD_MS, LCD_MS, LCD_MS);

    LoadConfig();
}

/*****************************************************************************/
/* LCD monitor test: loads signals with known values into the simulator and   */
/* compares them with what mon_lcd reports. The result is also on the LCDs.   */
/* All signals of a test must fit in the simulator FIFOs (8 us).              */
/*****************************************************************************/
#define TEST_SECONDS    3

struct lcd_test_t
{
    double low_freq;    // MHz
    double high_freq;   // MHz
    int blocks;         // Length in blocks of 0.25 us
    int16_t amp;
    double angle;       // Degrees
};

/* Each block is a whole number of periods, so the blocks fit together */
static const struct lcd_test_t lcd_tests[] =
{
    { 44.0, 188.0,  1,  8000,  30.0 },
    { 48.0, 192.0,  2,  4000, 120.0 },
    { 44.0, 192.0,  4,  2000, 210.0 },
    { 48.0, 188.0, 16,  8000, 300.0 },
};

#define LCD_TESTS       ((int)(sizeof(lcd_tests) / sizeof(lcd_tests[0])))

/* For the debugger */
volatile int lcd_test;                              // Current test
struct monitor_result lcd_result[2];                // Last result
volatile int lcd_ok[LCD_TESTS][2];                  // Results with the right values
volatile int lcd_wrong[LCD_TESTS][2];               // Results with wrong values
volatile int lcd_missing[LCD_TESTS][2];             // Results without a signal
volatile int lcd_present_ok;                        // Device ID replies from the PIC: right
volatile int lcd_present_bad;                       // and wrong (no reply or wrong polarity)

/* A weaker signal from another direction, and then the test signal */
void LoadLcdTest(const struct lcd_test_t *test)
{
    double block = 0.25;    // us
    int i;

    LoadLowZero(48.0, 48.0 * block);
    LoadLowCos(48.0, 48.0 * block, test->amp / 4, test->angle + 90.0);
    LoadLowZero(48.0, 48.0 * 2.0 * block);
    for (i = 0; i < test->blocks; i++)
        LoadLowCos(test->low_freq, test->low_freq * block, test->amp, test->angle);
    LoadLowZero(48.0, 48.0 * 2.0 * block);

    LoadHighZero(188.0, 188.0 * block);
    LoadHighCos(188.0, 188.0 * block, test->amp / 4, test->angle + 90.0);
    LoadHighZero(188.0, 188.0 * 2.0 * block);
    for (i = 0; i < test->blocks; i++)
        LoadHighCos(test->high_freq, test->high_freq * block, test->amp, test->angle);
    LoadHighZero(188.0, 188.0 * 2.0 * block);
}

bool CheckLcdResult(const struct monitor_result *res, double freq, double length, double angle)
{
    double diff = fabs(res->angle - angle);

    if (diff > 180.0)
        diff = 360.0 - diff;

    // The filters of the detector make the pulses a bit longer or shorter
    return fabs(res->freq - freq) < 0.5 && fabs(res->length - length) < 0.15 && diff < 3.0;
}

void TestLcd()
{
    const struct lcd_test_t *test;
    struct monitor_result res[2];
    double freq;
    int updates;
    int band;

    ConfigDetector();

    for (;;)
    {
        for (lcd_test = 0; lcd_test < LCD_TESTS; lcd_test++)
        {
            test = &lcd_tests[lcd_test];
            updates = 0;

            // Tests the reply line, PIC -> FPGA
            if (LcdPresent())
                lcd_present_ok++;
            else
                lcd_present_bad++;

            // Repeat the signals, so there are some in every interval
            while (updates < TEST_SECONDS * 1000 / LCD_MS)
            {
                LoadLcdTest(test);
                StartSim();
                usleep(100);

                if (!MonitorUpdate(res))
                    continue;

                memcpy(lcd_result, res, sizeof(res));
                updates++;

                // The first interval may have signals from the last test
                if (updates == 1)
                    continue;

                for (band = 0; band < 2; band++)
                {
                    freq = band ? test->high_freq : test->low_freq;

                    if (!res[band].signal)
                        lcd_missing[lcd_test][band]++;
                    else if (CheckLcdResult(&res[band], freq, 0.25 * test->blocks, test->angle))
                        lcd_ok[lcd_test][band]++;
                    else
                        lcd_wrong[lcd_test][band]++;
                }
            }
        }
    }
}

/*****************************************************************************/
/* Keypad and EEPROM test of the front panel. LCD 0 shows the keys and LCD 1  */
/* the EEPROM test. Uses EEPROM DWORD 63 and restores it at the end.          */
/*****************************************************************************/
#define TEST_DWORD      63

struct key_test_t
{
    uint8_t code;
    char mark;          // In the list of keys that are left
    const char *name;
};

/* Same codes as keymap_lut in pic/debug.c */
static const struct key_test_t key_tests[] =
{
    { '0', '0', "0" }, { '1', '1', "1" }, { '2', '2', "2" }, { '3', '3', "3" },
    { '4', '4', "4" }, { '5', '5', "5" }, { '6', '6', "6" }, { '7', '7', "7" },
    { '8', '8', "8" }, { '9', '9', "9" }, { '.', '.', "." },
    { 0x81, 'U', "UP" }, { 0x82, 'D', "DOWN" }, { 0x84, 'L', "LEFT" }, { 0x83, 'R', "RIGHT" },
    { 0x08, 'X', "DEL" }, { 0x1B, 'E', "ESC" }, { 0x0D, 'N', "END" },
    { 0x91, 'A', "F1" }, { 0x92, 'B', "F2" },
};

#define KEY_COUNT       ((int)(sizeof(key_tests) / sizeof(key_tests[0])))

/* For the debugger */
volatile int key_hits[KEY_COUNT];       // Presses of each key
volatile int key_unknown;               // Codes that no key has
volatile uint8_t key_last;              // Last code
volatile int eeprom_ok;                 // Write and read back: right
volatile int eeprom_bad;                // and wrong
volatile int eeprom_saved;              // After a PIC restart: 1 = right, -1 = wrong, 0 = not done
volatile bool eeprom_restored;          // The old value is back

void ShowPanelRow(int lcd, int row, const char *text)
{
    LcdWriteSmall(lcd, row, false, text);
    usleep(5000);       // Room in the receive FIFO of the PIC
}

void ShowKeys()
{
    char left[KEY_COUNT + 1];
    char text[24];
    const char *name = "-";
    int count = 0;
    int i;

    for (i = 0; i < KEY_COUNT; i++)
    {
        if (key_tests[i].code == key_last)
            name = key_tests[i].name;
        if (key_hits[i] == 0)
            left[count++] = key_tests[i].mark;
    }
    left[count] = 0;

    LcdWriteLarge(0, 0, name);
    usleep(5000);
    snprintf(text, sizeof(text), "Code %02X", key_last);
    ShowPanelRow(0, 2, text);
    ShowPanelRow(0, 3, count ? "Keys left:" : "All keys OK");
    snprintf(text, sizeof(text), "%.16s", left);
    ShowPanelRow(0, 4, text);
    if (count > 16)
        ShowPanelRow(0, 5, left + 16);
    else
    {
        snprintf(text, sizeof(text), "Unknown %d", key_unknown);
        ShowPanelRow(0, 5, key_unknown ? text : "");
    }
}

void ShowEeprom()
{
    char text[24];

    ShowPanelRow(1, 0, "EEPROM test");
    snprintf(text, sizeof(text), "OK %d BAD %d", eeprom_ok, eeprom_bad);
    ShowPanelRow(1, 1, text);

    if (eeprom_bad)
        ShowPanelRow(1, 2, "Write/read fails");
    else if (eeprom_saved == 0)
        ShowPanelRow(1, 2, "Restart the PIC");
    else
        ShowPanelRow(1, 2, eeprom_saved > 0 ? "Saved OK" : "NOT SAVED");

    if (eeprom_restored)
        ShowPanelRow(1, 3, "Restored");
    else
        ShowPanelRow(1, 3, eeprom_saved ? "NOT RESTORED" : "");
}

/* Waits until the PIC has answered for 200 ms. While the front panel has no power the reply
   line floats, which can look like a restart. */
void WaitPanel()
{
    int count = 0;

    while (count < 10)
    {
        usleep(20000);
        count = LcdPresent() ? count + 1 : 0;
    }
}

void TestPanel()
{
    static const uint32_t patterns[] = { 0x00000000, 0xFFFFFFFF, 0xA55A3CC3, 0x01020304 };
    uint32_t old = 0;
    uint32_t val;
    uint8_t key;
    bool wait_restart = false;
    int i;

    LcdPicRestarted();      // Ignore a restart before the test
    LcdClear(true, true);

    // The PIC answers reads from its RAM, so this tests the link and the CRC. Without
    // the old value nothing is written, because it could not be restored.
    if (LcdEepromRead(TEST_DWORD, &old))
    {
        for (i = 0; i < (int)(sizeof(patterns) / sizeof(patterns[0])); i++)
        {
            if (LcdEepromWrite(TEST_DWORD, patterns[i]))
                eeprom_ok++;
            else
                eeprom_bad++;
        }

        // Only a restart of the PIC shows if a value is really in the EEPROM. The
        // inverse of the old value can't be there from before.
        if (LcdEepromWrite(TEST_DWORD, ~old))
            eeprom_ok++;
        else
            eeprom_bad++;

        usleep(100000);     // The PIC needs ~4 ms per byte

        if (eeprom_bad)
            eeprom_restored = LcdEepromWrite(TEST_DWORD, old);
        else
            wait_restart = true;
    }
    else
        eeprom_bad++;

    ShowEeprom();
    ShowKeys();

    for (;;)
    {
        if (LcdPicRestarted())
        {
            WaitPanel();
            LcdPicRestarted();  // The real restart, if the first one was the power going off

            if (wait_restart)
            {
                wait_restart = false;
                eeprom_saved = (LcdEepromRead(TEST_DWORD, &val) && val == ~old) ? 1 : -1;
                eeprom_restored = LcdEepromWrite(TEST_DWORD, old);
            }

            // The PIC has lost the text
            ShowEeprom();
            ShowKeys();
        }

        key = LcdGetKey();
        if (key)
        {
            key_last = key;
            for (i = 0; i < KEY_COUNT; i++)
                if (key_tests[i].code == key)
                    break;

            if (i < KEY_COUNT)
                key_hits[i]++;
            else
                key_unknown++;

            ShowKeys();
        }

        usleep(10000);
    }
}

/*****************************************************************************/
/* Real ADC: starts the samples and shows the strongest signal of each band on  */
/* the LCDs. Run control first, it sets up the clocks, the converters and the  */
/* gain. The samples go on until the FPGA is reset.                           */
/*****************************************************************************/
#define ADC_START       0x80000001  // To the read pointer register of Linux

/* For the debugger */
volatile int adc_updates;               // LCD intervals
volatile int adc_no_samples[2];         // Intervals without samples, should not go up
volatile int adc_signals[2];            // Intervals with a signal

static void StartSamples()
{
    // The samples also go to the buffer of Linux at 0x74000000, which nobody reads here.
    // It gets full, but the monitor does not depend on it.
    XGpio_WriteReg(XPAR_GPIO_LINUX_PTR_BASEADDR, XGPIO_DATA2_OFFSET, ADC_START);
}

void TestAdc()
{
    struct monitor_result res[2];
    int band;

    ConfigDetector();

    StartSamples();

    LcdClear(true, true);

    for (;;)
    {
        if (MonitorUpdate(res))
        {
            memcpy(lcd_result, res, sizeof(res));
            adc_updates++;

            for (band = 0; band < 2; band++)
            {
                if (!res[band].samples)
                    adc_no_samples[band]++;
                if (res[band].signal)
                    adc_signals[band]++;
            }
        }

        usleep(1000);
    }
}

/*****************************************************************************/
/* Delay PCB with the real ADC: turns the direction in steps of 10 degrees and */
/* compares it with the measured one. Run control first. The LCD of the tested */
/* band shows the monitor and the other one the comparison.                   */
/*****************************************************************************/
#define DIR_BAND        MONITOR_LOW // Band that the delay PCB is connected to
#define DIR_STEPS       36
#define DIR_MAX_ERROR   10.0        // Degrees

/* For the debugger */
volatile double dir_angle[DIR_STEPS];   // Measured direction, last turn
volatile double dir_error[DIR_STEPS];   // Measured - set, -180 to 180
volatile int dir_ok;                    // Error up to DIR_MAX_ERROR
volatile int dir_wrong;                 // Larger error
volatile int dir_missing;               // No signal

static void ShowDir(int set, const struct monitor_result *res, double error)
{
    int lcd = DIR_BAND == MONITOR_LOW ? 1 : 0;
    char text[24];

    snprintf(text, sizeof(text), "Set%4d\x7F", set);
    LcdWriteLarge(lcd, 0, text);
    usleep(5000);

    if (res->signal)
        snprintf(text, sizeof(text), "Got%4d\x7F", (int)(res->angle + 0.5) % 360);
    else
        strcpy(text, "Got ---\x7F");
    LcdWriteLarge(lcd, 1, text);
    usleep(5000);

    if (res->signal)
        snprintf(text, sizeof(text), "Error %6.1f\x7F", error);
    else
        strcpy(text, "No signal");
    ShowPanelRow(lcd, 4, text);

    snprintf(text, sizeof(text), "OK %d BAD %d", dir_ok, dir_wrong + dir_missing);
    ShowPanelRow(lcd, 5, text);
}

void TestDir()
{
    struct monitor_result res[2];
    double error;
    int updates;
    int i;

    ConfigDetector();
    StartSamples();
    LcdClear(true, true);

    for (;;)
    {
        for (i = 0; i < DIR_STEPS; i++)
        {
            SetSimAngle((double)i * 10.0, DIR_BAND == MONITOR_LOW ? LOW_DIST : HIGH_DIST);

            // The first interval also has signals from the last direction
            updates = 0;
            while (updates < 2)
            {
                if (MonitorUpdate(res))
                    updates++;
                usleep(1000);
            }
            memcpy(lcd_result, res, sizeof(res));

            error = 0.0;
            if (res[DIR_BAND].signal)
            {
                error = res[DIR_BAND].angle - (double)i * 10.0;
                if (error > 180.0)
                    error -= 360.0;
                if (error < -180.0)
                    error += 360.0;

                dir_angle[i] = res[DIR_BAND].angle;
                dir_error[i] = error;

                if (fabs(error) <= DIR_MAX_ERROR)
                    dir_ok++;
                else
                    dir_wrong++;
            }
            else
                dir_missing++;

            ShowDir(i * 10, &res[DIR_BAND], error);
        }
    }
}

/* Turns the direction of the delay line simulator (sim_spi PCB) */
void TestSimDir()
{
    int i;

    for (;;)
    {
        for (i = 0; i < 36; i++)
        {
            SetSimAngle((double)i * 10.0, LOW_DIST);
            sleep(1);
        }
    }
}

void TestGain()
{
    int val;

    SetGain(1, 0);
    
    val = GetGain(1, 0);
    val = GetGain(1, 1);
    val = GetGain(1, 2);

    SetGain(1, 0);
    val = GetGain(1, 0);
    val = GetGain(1, 1);
    val = GetGain(1, 2);

    SetGain(1, 6);
    val = GetGain(1, 0);
    val = GetGain(1, 1);
    val = GetGain(1, 2);
    (void)val;
}

/* Pulses with different levels and frequencies from all directions */
void TestPulses()
{
    int i;
    double a;

    for (i = 0; i < 36; i++)
    {
        a = (double)i * 10.0;

//    	LoadLowZero(46.0, 10.0);
//	    LoadLowMorlet(46.0, 20.0, 5000, a);
//	    LoadLowCos(46.0, 30.0, 25000, 45.0);
//    	LoadLowZero(46.0, 30.0);

	    LoadHighZero(189.0, 50.0);
	    LoadHighMorlet(189.0, 15.0, 1000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(189.5, 25.0, 5000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(190.0, 5.0, 8000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(190.5, 25.0, 2000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(188.5, 40.0, 500, a);
	    LoadHighZero(189.0, 40.0);
	    LoadHighMorlet(188.0, 10.0, 2000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(189.0, 15.0, 4000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(190.6, 19.0, 1000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(188.8, 10.0, 1000, a);
	    LoadHighZero(189.0, 50.0);

    	StartSim();
    }
}

/* Finds out why text on the LCDs is wrong. A marked row moves down and up on both LCDs, like in
   the menu, with 5 ms between the rows on LCD 0 (as the menu has) and 50 ms on LCD 1. In
   between, the link is tested with EEPROM reads, which have a CRC (LCD text has none). Row 5
   shows the number of bad reads / all reads. Nothing is written to the EEPROM. */
bool LcdLinkOk(int index);

volatile uint32_t link_reads;
volatile uint32_t link_bad;

void TestLink()
{
    char text[24];
    int pos = 0;
    int step = 1;
    int old;
    int lcd;
    int row;
    int i;

    LcdClear(true, true);
    usleep(200000);

    for (lcd = 0; lcd < 2; lcd++)
    {
        for (row = 0; row < 5; row++)
        {
            snprintf(text, sizeof(text), "Row %d ABCDEFGHIJ", row);
            LcdWriteSmall(lcd, row, row == 0, text);
            usleep(50000);
        }
    }

    for (;;)
    {
        for (i = 0; i < 100; i++)
        {
            link_reads++;
            if (!LcdLinkOk(i % 64))
                link_bad++;
        }

        old = pos;
        if (pos + step < 0 || pos + step > 4)
            step = -step;
        pos += step;

        for (lcd = 0; lcd < 2; lcd++)
        {
            // Top row first, like the menu
            for (row = 0; row < 5; row++)
            {
                if (row != old && row != pos)
                    continue;
                snprintf(text, sizeof(text), "Row %d ABCDEFGHIJ", row);
                LcdWriteSmall(lcd, row, row == pos, text);
                usleep(lcd ? 50000 : 5000);
            }
            snprintf(text, sizeof(text), "%u/%u", (unsigned)link_bad, (unsigned)link_reads);
            LcdWriteSmall(lcd, 5, false, text);
            usleep(50000);
        }
        usleep(300000);
    }
}

/* Front panel with the real ADC: monitor and menus (F1 = low band, F2 = high band). The ADC
   is off until it is started from a menu. Run control
   first. The keys are described in ../control/src/panel.h. */
void TestMenu()
{
    PanelInit();

    for (;;)
    {
        PanelUpdate();
        usleep(1000);
    }
}

int main()
{
    TestLink();
//    TestMenu();
//    TestDir();
//    TestAdc();
//    TestPanel();
//    TestLcd();

    return 0;
}
