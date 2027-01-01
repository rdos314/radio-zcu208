#ifndef RECORD_H
#define RECORD_H

#include <stdint.h>

/*
 * The records from the FPGA (comp_axi.v), and how they are sent with TCP. Used by the Linux
 * app and by the server on the PC (server/). Everything is little endian.
 *
 * The server sends struct announce as a UDP broadcast to RECORD_PORT once per second. The
 * Linux app connects to the address it came from, and sends struct stream_start and then
 * the records: a header, followed by "blocks" blocks with 8 samples each. There is nothing
 * between the records, and pad records are not sent. The server sends nothing.
 */
#define RECORD_PORT         5208

#define ANNOUNCE_MAGIC      0x53434441      // "ADCS"
#define STREAM_MAGIC        0x44434441      // "ADCD"
#define STREAM_VERSION      1

#define BLOCK_SIZE          32
#define RECORD_MAX_BLOCKS   256             // With the header

#define FLAG_PAD            0x40
#define FLAG_CONTINUOUS     0x02

struct announce
{
    uint32_t magic;
    uint32_t version;
    uint32_t port;          // TCP
};

struct stream_start
{
    uint32_t magic;
    uint32_t version;
};

struct AdcEntry
{
    int16_t env;
    int16_t phase;
};

struct AdcHeader
{
    int64_t sample;         // 0.5 ns
    uint8_t blocks;
    uint8_t flags;
    int16_t size;
    int16_t angle;          // 180 / 32768 degrees
    int16_t doa_error;      // 0.1 %
    int32_t freq;           // kHz
    int16_t max_env;
    int16_t max_pos;
    int16_t env_mean;
    int16_t env_std;
    int16_t phase_std;
    int16_t freq_std;
};

static_assert(sizeof(struct AdcHeader) == BLOCK_SIZE, "AdcHeader");

/* False if this is not the start of a record */
bool record_valid(const struct AdcHeader *header);

/* Writes a record as text to standard output */
void record_print(const struct AdcHeader *header);

#endif
