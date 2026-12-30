#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Settings of the detector and the front panel, one value per band, in the units of the
 * menu. The number is also the position in the EEPROM of the front panel (+ 32 for the
 * high band): add new ones at the end and never change the order.
 */
enum setting_id
{
    SETTING_MIN_ENV,        // Minimum envelope
    SETTING_MIN_FREQ,       // 0.1 MHz
    SETTING_MAX_FREQ,       // 0.1 MHz
    SETTING_MAX_DOA_DIFF,   // Maximum phase difference error
    SETTING_MIN_PERIODS,    // Shortest signal, 0.1 periods
    SETTING_SHADOW,         // Shadow angle, degrees
    SETTING_ANT_DIST,       // Distance between the antennas, cm
    SETTING_ANT_ERROR,      // Maximum antenna error
    SETTING_LED_US,         // Interval of the LEDs, us
    SETTING_LCD_MS,         // Interval of the LCDs, ms, common for both bands
    SETTING_GAIN,           // dB
    SETTING_DAC_BAND,       // Composite signal on the DAC: 0 = low band, 1 = high band, common
    SETTING_COUNT
};

struct setting_info
{
    const char *name;       // Up to 9 characters
    const char *unit;
    int decimals;           // 0 or 1
    bool common;            // Same value for both bands
    int min[2];
    int max[2];
    int def[2];
};

extern const struct setting_info setting_info[SETTING_COUNT];

int SettingsGet(int band, int id);

/* False, and no change, if the value is not allowed. Call SettingsApply to use it. */
bool SettingsSet(int band, int id, int value);

void SettingsDefaults(int band);

/* Writes all settings to the FPGA and the amplifiers */
void SettingsApply(void);

/* Reads the gain back from the three amplifiers of a band; false if one of them is wrong */
bool SettingsGainOk(int band, int read[3]);

/* Reads the EEPROM. Settings that are not programmed or not valid get the default. False,
   and no change, if the front panel does not answer. */
bool SettingsLoad(void);

/* Writes the settings of a band that have changed to the EEPROM, and the common ones for
   both bands. False if any of them failed. */
bool SettingsSave(int band);

/* True if some settings of the band are not in the EEPROM */
bool SettingsUnsaved(int band);

#endif
