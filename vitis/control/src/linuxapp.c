/*
 * The Linux app: see linuxapp.h.
 */
#include "xparameters.h"
#include <stdbool.h>
#include <stdint.h>
#include "linuxapp.h"
#include "mailbox.h"

#define ALIVE_CALLS     2000        // Calls without a change until the app has stopped

static volatile struct mailbox *const mailbox =
    (volatile struct mailbox *)(XPAR_AXI_BRAM_CTRL_0_BASEADDR + MAILBOX_OFFSET);

void LinuxAppSetOutput(int output)
{
    mailbox->output = (uint32_t)output;
    mailbox->version = MAILBOX_VERSION;
    mailbox->magic = MAILBOX_MAGIC;
}

enum linux_app LinuxAppState(void)
{
    static bool started = false;
    static uint32_t last;
    static int left = 0;
    uint32_t alive = mailbox->alive;

    if (!started)
    {
        started = true;
        last = alive;       // May be from before a restart of the R5
    }
    else if (alive != last)
    {
        last = alive;
        left = ALIVE_CALLS;
    }
    else if (left)
        left--;

    if (!left)
        return LINUX_APP_STOPPED;
    return mailbox->connected == 1 ? LINUX_APP_CONNECTED : LINUX_APP_RUNNING;
}
