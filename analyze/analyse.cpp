/*
 * Receives the records from the FPGA. What is done with them is set on the front panel, see
 * mailbox.h: they are ignored, written to standard output, or sent to a server on a PC.
 */
#include <sys/types.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include "mailbox.h"    // In vitis/control/src
#include "record.h"
#include "tcp.h"

#define MAP_SIZE     0x4000000
#define MAP_ENTRIES  (MAP_SIZE / BLOCK_SIZE)

#define BATCH_BLOCKS 8192    // Read at a time

#define WAIT_MS      200     // Longest time until a new setting is used
#define ALIVE_MS     200

/* The DMA buffer is slow to read, as it is not cached, so the records are copied here */
alignas(64) static char batch[BATCH_BLOCKS * BLOCK_SIZE];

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
        mbox->connected = tcp_connected();
        mbox->alive = mbox->alive + 1;
    }
}

// Copies complete records to batch, without the pad records, and moves the position past
// them. Returns the number of bytes. Invalid data moves it to the write position, which is
// always at the start of a record.
static size_t read_batch(const char *data_buf, int write_pos, int *pos)
{
    const struct AdcHeader *header;
    int count = write_pos - *pos;
    int from = 0;
    int to = 0;
    int size;

    if (count < 0)
        count = MAP_ENTRIES - *pos;     // No record continues at the start of the buffer
    if (count > BATCH_BLOCKS)
        count = BATCH_BLOCKS;

    memcpy(batch, data_buf + (size_t)*pos * BLOCK_SIZE, (size_t)count * BLOCK_SIZE);

    while (from < count)
    {
        header = (const struct AdcHeader *)(batch + from * BLOCK_SIZE);
        size = header->blocks + 1;

        if (!record_valid(header) || (from == 0 && size > count))
        {
            fprintf(stderr, "Invalid data at pos %d\n", *pos + from);
            *pos = write_pos;
            return (size_t)to * BLOCK_SIZE;
        }

        if (from + size > count)
            break;

        if (!(header->flags & FLAG_PAD))
        {
            if (to != from)
                memmove(batch + to * BLOCK_SIZE, header, (size_t)size * BLOCK_SIZE);
            to += size;
        }
        from += size;
    }

    *pos = (*pos + from) % MAP_ENTRIES;
    return (size_t)to * BLOCK_SIZE;
}

static void print_batch(volatile struct mailbox *mbox, size_t size)
{
    const struct AdcHeader *header;
    size_t at = 0;

    // This can take long, so the setting is checked for each record
    while (at < size && get_output(mbox) == LINUX_STDOUT)
    {
        header = (const struct AdcHeader *)(batch + at);
        record_print(header);
        at += (size_t)(header->blocks + 1) * BLOCK_SIZE;
        set_alive(mbox, LINUX_STDOUT);
    }
}

int main()
{
    int fd;
    struct pollfd fds[2];
    void *data_map;
    void *regs_map;
    void *mbox_map;
    const char *data_buf;
    int *regs;
    volatile struct mailbox *mbox;
    uint32_t output;
    uint32_t old_output = LINUX_IGNORE;
    int pos;
    int write_pos;
    size_t send_pos = 0;
    size_t send_size = 0;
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

    data_buf = (const char *)data_map;
    regs = (int *)regs_map;
    mbox = (volatile struct mailbox *)mbox_map;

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

        if (output == LINUX_TCP)
            tcp_update();
        else
            tcp_close();
        set_alive(mbox, output);

        // The rest of the last batch. A new connection starts with a new batch.
        if (!tcp_connected())
            send_size = 0;
        if (send_size)
        {
            send_pos += tcp_send(batch + send_pos, send_size - send_pos);
            if (send_pos == send_size)
                send_size = 0;
            else
            {
                // The PC is behind. The data is kept in the DMA buffer, and when it is full
                // the FPGA does not send more.
                if (tcp_connected())
                    tcp_wait_send(WAIT_MS);
                continue;
            }
        }

        write_pos = *write_ptr_reg;

        // 1. If we are lagging, process immediately without polling
        if (pos == write_pos)
        {
            // Standard output is not always a terminal
            fflush(stdout);

            // Tell the driver we are ready for a new interrupt signal
            read(fd, &dummy, 1);

            // Double check after arming to avoid a race condition
            if (pos == *write_ptr_reg)
            {
                fds[0].fd = fd;
                fds[0].events = POLLIN; // Wait for "read" readiness (set in driver mask)
                fds[1].fd = tcp_fd(&fds[1].events);     // Not used if it is -1
                poll(fds, 2, WAIT_MS);
            }

            // Check the pointer again; there may be no data while the ADC is stopped
            continue;
        }

        if (output == LINUX_STDOUT)
            print_batch(mbox, read_batch(data_buf, write_pos, &pos));
        else if (tcp_connected())
        {
            send_pos = 0;
            send_size = read_batch(data_buf, write_pos, &pos);
        }
        else
            pos = write_pos;    // Ignored, so that the data is new when the output is turned on

        *read_ptr_reg = pos;
    }
}
