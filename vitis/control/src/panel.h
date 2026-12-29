#ifndef PANEL_H
#define PANEL_H

#include <stdbool.h>

/*
 * Front panel: monitor, and a menu for each band with all settings and start and stop of
 * the ADC. The menu uses the LCD of its band; the other LCD goes on with the monitor.
 *
 *   F1            Opens and closes the menu of the low band, on LCD 0
 *   F2            Opens and closes the menu of the high band, on LCD 1
 *   UP, DOWN      Selects a line
 *   END           Edits the setting or runs the command, and confirms a new value
 *   ESC           Cancels the new value, or closes the menu
 *
 * While editing, digits and '.' enter a value, DEL removes the last character, and LEFT
 * and RIGHT decrease and increase it. A new value is used at once, but it is only kept
 * after a restart if it is saved with "Save". "Save" and "Set defaults" are for the band
 * of the menu, and "Start ADC" and "Stop ADC" for both bands.
 */

/* Stops the ADC, reads the settings from the EEPROM and uses them. The ADC is off until it
   is started from a menu or with PanelAdc. */
void PanelInit(void);

/* Call this often from the main loop */
void PanelUpdate(void);

/* Starts or stops the samples from the ADC */
void PanelAdc(bool on);

#endif
