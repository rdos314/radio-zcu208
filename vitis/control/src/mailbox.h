#ifndef MAILBOX_H
#define MAILBOX_H

#include <stdint.h>

/*
 * Communication between the R5 (vitis/control) and the Linux app (analyze). Both include
 * this file.
 *
 * It is in the second half of the BRAM that the R5 uses to send the configuration to the
 * FPGA. The FPGA only uses the start of it (control.v), and the BRAM is not cached, so
 * nothing more is needed than that each word is only written by one side. The simulation
 * command of control.v must not be used with more than 1022 words, as it starts at word 2.
 *
 * Linux maps it with /dev/axidma, at file offset MAILBOX_MMAP. New fields are added at the
 * end of each part. Change the version if something else changes.
 */
#define MAILBOX_OFFSET      0x1000          // In the BRAM
#define MAILBOX_SIZE        0x1000
#define MAILBOX_MMAP        0x2000          // File offset in /dev/axidma

#define MAILBOX_MAGIC       0x4C4D4258
#define MAILBOX_VERSION     1

/* What the Linux app does with the data. Also saved in the EEPROM of the front panel, so
   add new ones at the end. */
enum linux_output
{
    LINUX_IGNORE,
    LINUX_STDOUT,
    LINUX_TCP,              // Sent to a server on a PC, see analyze/record.h
    LINUX_OUTPUT_COUNT
};

struct mailbox
{
    /* Written by the R5 */
    uint32_t magic;             // Written last
    uint32_t version;
    uint32_t output;            // enum linux_output
    uint32_t r5_free[253];

    /* Written by Linux, only if the magic number and the version are right */
    uint32_t alive;             // Changes at least twice a second while the app is running
    uint32_t used_output;       // What the app does now
    uint32_t connected;         // 1 if the server on the PC is connected
    uint32_t linux_free[253];
};

#endif
