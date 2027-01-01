#ifndef LINUXAPP_H
#define LINUXAPP_H

/* The Linux app (analyze), through the mailbox: see mailbox.h */

/* What the app does with the data, enum linux_output */
void LinuxAppSetOutput(int output);

enum linux_app
{
    LINUX_APP_STOPPED,
    LINUX_APP_RUNNING,
    LINUX_APP_CONNECTED     // Running, and connected to the server on the PC
};

/* Call it about once per ms; it takes a few seconds to see that the app has stopped */
enum linux_app LinuxAppState(void);

#endif
