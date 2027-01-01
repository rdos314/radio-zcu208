#include <sys/types.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include "mailbox.h"    // In vitis/control/src

#define MAP_SIZE     0x4000000
#define MAP_ENTRIES  (MAP_SIZE >> 5)

#define WAIT_MS      200     // Longest time until a new setting is used
#define ALIVE_MS     200

#define FLAG_PAD         0x40
#define FLAG_CONTINUOUS  0x02

struct AdcEntry
{
    short int env;
    short int phase;
};

struct AdcHeader
{
    long long sample;
    unsigned char blocks;
    unsigned char flags;
    short int size;
    short int angle;
    short int doa_error;
    int freq;
    short int max_env;
    short int max_pos;
    short int env_mean;
    short int env_std;
    short int phase_std;
    short int freq_std;
};

// False if the position is not at the start of a block
static bool valid(volatile struct AdcHeader *header)
{
    if (header->flags & FLAG_PAD)
        return true;

    if (header->freq < 40000)
        return false;

    if (header->freq > 195000)
        return false;

    if (header->freq > 50000 && header->freq < 185000)
        return false;

    return true;
}

static void print_one(volatile struct AdcHeader *header)
{
    volatile struct AdcEntry *entry;
    int i;
    double angle;
    double perc;
    long long s2;
    int part;
    int s;
    int ns;
    int ms;
    int us;

    if (header->flags & FLAG_PAD)
    {
        printf("  pad: %d\n", header->blocks);
        return;
    }

    printf("{\n");

    s2 = header->sample / 2;
    part = (int)(s2 % 1000000000);
    s = (int)(s2 / 1000000000);
    ms = part / 1000000;
    us = (part % 1000000) / 1000;
    ns = part % 1000;
    printf("  sample: %d.%03d %03d %03d\n", s, ms, us, ns);

    angle = 180.0 / 32768.0 * (double)header->angle;
    printf("  angle: %2.1f\n", angle);

    perc = 0.1 * (double)header->doa_error;
    printf("  doa_error: %2.1f%%\n", perc);

    printf("  freq: %d\n", header->freq);
    printf("  freq_std: %d\n", header->freq_std);
    printf("  phase_std: %d\n", header->phase_std);
    printf("  max_pos: %d\n", header->max_pos);
    printf("  max_env: %d\n", header->max_env);
    printf("  env_mean: %d\n", header->env_mean);
    printf("  env_std: %d\n", header->env_std);
    printf("  size: %d\n", header->size);
    printf("  continuous: %s\n", (header->flags & FLAG_CONTINUOUS) ? "true" : "false");

    // Continuous signals, and pulses when the FPGA buffers are full, have no samples
    if (header->blocks == 0)
    {
        printf("}\n\n");
        return;
    }

    entry = (volatile struct AdcEntry *)(header+1);
    printf("  env: [");
    for (i = 0; i < header->size; i++)
    {
        if (i != header->size - 1)
            printf("%d, ", entry->env);
        else
            printf("%d", entry->env);
        entry += 1;
    }
    printf("]\n");

    entry = (volatile struct AdcEntry *)(header+1);
    printf("  phase: [");
    for (i = 0; i < header->size; i++)
    {
        angle = 180.0 / 32768.0 * (double)entry->phase;
        if (i != header->size - 1)
            printf("%2.1f, ", angle);
        else
            printf("%2.1f", angle);
        entry += 1;
    }
    printf("]\n");

    printf("}\n\n");
}

// What to do with the data, from the front panel. Ignored until the R5 has set it.
static uint32_t get_output(volatile struct mailbox *mbox)
{
    if (mbox->magic != MAILBOX_MAGIC || mbox->version != MAILBOX_VERSION)
        return LINUX_IGNORE;

    return mbox->output;
}

// Shows the R5 that the app is running. Nothing is written if the R5 program does not know
// the mailbox.
static void set_alive(volatile struct mailbox *mbox, uint32_t output)
{
    static int64_t last = 0;
    struct timespec ts;
    int64_t now;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;

    if (now - last >= ALIVE_MS && mbox->magic == MAILBOX_MAGIC && mbox->version == MAILBOX_VERSION)
    {
        last = now;
        mbox->used_output = output;
        mbox->alive = mbox->alive + 1;
    }
}

int main()
{
    int fd;
    struct pollfd fds[1];
    void *data_map;
    void *regs_map;
    void *mbox_map;
    char *data_buf;
    int *regs;
    volatile struct mailbox *mbox;
    uint32_t output;
    uint32_t old_output = LINUX_IGNORE;
    int pos;
    volatile struct AdcHeader *header;
    volatile int* write_ptr_reg; // Input from PL
    volatile int* read_ptr_reg; // Output to PL
    char dummy;

    fd = open("/dev/axidma", O_RDWR | O_SYNC);
    if (fd < 0)
    {
        perror("/dev/axidma");
        return 1;
    }

    // Two programs would both move the read pointer
    if (flock(fd, LOCK_EX | LOCK_NB))
    {
        fprintf(stderr, "Already running. The service is stopped with: systemctl stop analyze\n");
        return 1;
    }

    data_map = mmap(NULL, MAP_SIZE, PROT_READ, MAP_SHARED, fd, 0);
    regs_map = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 4096);
    mbox_map = mmap(NULL, MAILBOX_SIZE, PROT_READ|PROT_WRITE, MAP_SHARED, fd, MAILBOX_MMAP);
    if (data_map == MAP_FAILED || regs_map == MAP_FAILED || mbox_map == MAP_FAILED)
    {
        perror("mmap");
        return 1;
    }

    data_buf = (char *)data_map;
    regs = (int *)regs_map;
    mbox = (volatile struct mailbox *)mbox_map;

    fds[0].fd = fd;
    fds[0].events = POLLIN; // Wait for "read" readiness (set in driver mask)

    // AXI GPIO Offsets: Channel 1 is 0x0, Channel 2 is 0x8
    write_ptr_reg = &regs[0];
    read_ptr_reg  = &regs[2];

    // The front panel starts and stops the ADC, so it may have been running for a while.
    // Skip the old data. The write pointer is always at the start of a block.
    pos = *write_ptr_reg;
    *read_ptr_reg = pos;

    while (true)
    {
        output = get_output(mbox);
        if (output != old_output)
        {
            fprintf(stderr, "Output: %u\n", output);
            old_output = output;
        }
        set_alive(mbox, output);

        // 1. If we are lagging, process immediately without polling
        if (pos == *write_ptr_reg)
        {
            // Standard output is not always a terminal
            fflush(stdout);

            // Tell the driver we are ready for a new interrupt signal
            read(fd, &dummy, 1);

            // Double check after arming to avoid a race condition
            if (pos == *write_ptr_reg)
                poll(fds, 1, WAIT_MS);

            // Check the pointer again; there may be no data while the ADC is stopped
            continue;
        }

        header = (volatile struct AdcHeader *)(data_buf + ((size_t)pos << 5));

        if (valid(header))
        {
            // The data is always read, so that it is new when the output is turned on
            if (output == LINUX_STDOUT)
                print_one(header);

            pos = (pos + header->blocks + 1) % MAP_ENTRIES;
        }
        else
        {
            fprintf(stderr, "Invalid data at pos %d\n", pos);
            pos = *write_ptr_reg;
        }
        *read_ptr_reg = pos;
    }
}
