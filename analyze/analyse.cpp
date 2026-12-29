#include <sys/types.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <poll.h>
#include <fcntl.h>

#define MAP_SIZE     0x4000000
#define MAP_ENTRIES  (MAP_SIZE >> 5)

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

bool print_one(volatile struct AdcHeader *header)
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
        return true;
    }

    if (header->freq < 40000)
        return false;

    if (header->freq > 195000)
        return false;

    if (header->freq > 50000 && header->freq < 185000)
        return false;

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
        return true;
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

   return true;
}

int main()
{
    int fd;
    struct pollfd fds[1];
    char* data_buf;
    int* regs;
    bool ok;
    int pos = 0;
    struct AdcHeader *header;
    volatile int* write_ptr_reg; // Input from PL
    volatile int* read_ptr_reg; // Output to PL
    char dummy;

    fd = open("/dev/axidma", O_RDWR | O_SYNC);

    if (fd > 0)
    {
        data_buf = (char*)mmap(NULL, MAP_SIZE, PROT_READ, MAP_SHARED, fd, 0);
        regs = (int*)mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 4096);

        fds[0].fd = fd;
        fds[0].events = POLLIN; // Wait for "read" readiness (set in driver mask)

        // AXI GPIO Offsets: Channel 1 is 0x0, Channel 2 is 0x8
        write_ptr_reg = &regs[0];
        read_ptr_reg  = &regs[2];

        // The front panel starts and stops the ADC, so it may have been running for a while.
        // Skip the old data. The write pointer is always at the start of a block.
        pos = *write_ptr_reg;
        *read_ptr_reg = pos;

        ok = true;
    }
    else
        ok = false;

    while (ok)
    {
        // 1. If we are lagging, process immediately without polling
        if (pos == *write_ptr_reg) 
        {
            // Tell the driver we are ready for a new interrupt signal
            read(fd, &dummy, 1); 
        
            // Double check after arming to avoid a race condition
            if (pos == *write_ptr_reg) {
                poll(fds, 1, -1);
            }

            // Check the pointer again; there may be no data while the ADC is stopped
            continue;
        }
    
        header = (struct AdcHeader *)(data_buf + (pos << 5));
        ok = print_one(header);
        
        if (ok)
        {
            pos = (pos + header->blocks + 1) % MAP_ENTRIES;
            *read_ptr_reg = pos;
        }
        else
            printf("Invalid data at pos %d\n", pos);
    }

    if (fd > 0)
    {
        munmap(data_buf, MAP_SIZE);
        munmap(regs, 4096);
        close(fd);
    }
    
    return 0;
}
