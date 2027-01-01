/*
 * The records from the FPGA: see record.h.
 */
#include <stdio.h>
#include "record.h"

bool record_valid(const struct AdcHeader *header)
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

void record_print(const struct AdcHeader *header)
{
    const struct AdcEntry *entry;
    int i;
    double angle;
    double perc;
    int64_t s2;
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

    entry = (const struct AdcEntry *)(header+1);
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

    entry = (const struct AdcEntry *)(header+1);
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
