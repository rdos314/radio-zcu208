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
 *
 * "Linux out" is what the Linux app (analyze) does with the data, for both bands: "Ignore",
 * "Stdout" to write it to standard output, or "TCP" to send it to the server on a PC. LEFT and
 * RIGHT change it. The last row shows if the app is running, and if the server is connected.
 *
 * "Direction sim" controls the delay PCB, which is connected to the other band than the one of
 * the menu: use the menu of the high band to test the low band. The LCD of the band under
 * test goes on with the monitor (frequency, length and direction). The direction turns 10
 * degrees at a time, using the antenna distance of the band under test, and is compared with
 * the measured one. The ADC must be on.
 *
 *   END           Pauses and continues
 *   LEFT, RIGHT   Pauses, and turns the direction
 *   ESC           Back to the menu
 *
 * If the gain of a band cannot be set, its LCD shows this instead of the monitor until ESC
 * is pressed.
 */

/* Stops the ADC, reads the settings from the EEPROM and uses them. The ADC is off until it
   is started from a menu or with PanelAdc. */
void PanelInit(void);

/* Shows on both LCDs that the ADC does not work, instead of the monitor and the menus.
   Use this instead of PanelInit. Text: up to 16 characters. */
void PanelAdcFailed(const char *text);

/* Call this often from the main loop */
void PanelUpdate(void);

/* True if the front panel answers. It takes about 3 s to see that it has stopped. */
bool PanelWorking(void);

/* Starts or stops the samples from the ADC */
void PanelAdc(bool on);

#endif
