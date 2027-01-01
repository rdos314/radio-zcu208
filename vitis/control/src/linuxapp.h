#ifndef LINUXAPP_H
#define LINUXAPP_H

#include <stdbool.h>

/* The Linux app (analyze), through the mailbox: see mailbox.h */

/* What the app does with the data, enum linux_output */
void LinuxAppSetOutput(int output);

/* True if the app is running. Call it about once per ms; it takes a few seconds to see that
   the app has stopped. */
bool LinuxAppRunning(void);

#endif
