#ifndef MONITOR_H
#define MONITOR_H

#include <stdbool.h>
#include <stdint.h>

#define MONITOR_LOW         0
#define MONITOR_HIGH        1

/* Configuration index of the LCD interval in ms (10 to 65535), for LoadConfig */
#define CONFIG_LCD_MS       12

/* Strongest signal of one band during the last interval */
struct monitor_result
{
    uint8_t count;          // Interval number, changes with each result
    bool samples;           // Samples arrived during the interval
    bool signal;            // There was a signal, the fields below are valid
    bool continuous;        // The signal went on during the whole interval
    double freq;            // MHz
    double length;          // us, so far if the signal still goes on
    double angle;           // Degrees, 0 to 360
    double level;           // Highest envelope, dB relative to full scale
};

/* Read the last result of both bands ([MONITOR_LOW] and [MONITOR_HIGH]) */
void MonitorRead(struct monitor_result res[2]);

/* Show new results: low band on LCD 0, high band on LCD 1. Call it often. Returns
   true if there were new results; they are copied to res unless it is NULL. */
bool MonitorUpdate(struct monitor_result res[2]);

/* Clear both LCDs and show the next results in full, after the PIC has lost the text */
void MonitorReset(void);

/* False: the LCD of the band is used for something else and is left alone. True: clear it
   and show the monitor again. */
void MonitorShow(int band, bool show);

#endif
