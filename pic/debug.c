#include <xc.h>
#include <stdint.h>
#include <stdbool.h>
#include "font.h"

// Configuration Bits for PIC16F18877-I/PT (32 MHz HFINTOSC, 5V)
#pragma config FEXTOSC = OFF
#pragma config RSTOSC = HFINT32    // 32 MHz internal oscillator (8 MIPS = 125 ns/inst)
#pragma config CLKOUTEN = OFF
#pragma config CSWEN = ON
#pragma config FCMEN = OFF
#pragma config MCLRE = ON          // Master Clear enabled (10k pull-up on RE3)
#pragma config PWRTE = ON
#pragma config WDTE = OFF
#pragma config LVP = ON            // Low-voltage programming compatible with PICkit 5 / Snap

#define _XTAL_FREQ 32000000UL

// Set to 0 for production: the test step draws demo screens and consumes keypad
// presses locally, so the FPGA never sees them.
#define STANDALONE_TEST 0

// Set to 1 to debug the SPI link from the PIC side: the LCDs show once per second what
// arrives on the SPI pins (see spi_diag_task). LCD text from the FPGA is ignored.
#define SPI_DIAG 0

// Polarity of the SPI signals at the PIC pins: 1 = inverted, because the A and B wires of
// that RS-485 pair are swapped between the boards. SPI_DIAG shows which ones are.
#define SPI_CS_INVERTED   1
#define SPI_CLK_INVERTED  1
#define SPI_DIN_INVERTED  1     // FPGA -> PIC (MOSI, RC5)
#define SPI_DOUT_INVERTED 0     // PIC -> FPGA (MISO, RC4)

// Set to 1 to keep the reply line (RC4) at a constant level. The FPGA can write, but gets no
// replies: no keypad, EEPROM reads, device ID or PIC restart detection.
#define SPI_ONE_WAY 0

#if SPI_DIAG && STANDALONE_TEST
#error "SPI_DIAG and STANDALONE_TEST both use the LCDs"
#endif

// OFFLINE on the LCDs when the FPGA does not answer. Needs the reply line and the LCDs.
#define LINK_WATCH (!STANDALONE_TEST && !SPI_DIAG && !SPI_ONE_WAY)

// LCD R/W is tied to GND: writes are paced by a fixed worst-case busy delay (LCD_BUSY_US).

/*
 * Program structure
 * -----------------
 * The ISR only does the time-critical, per-byte SPI work:
 *   - read commands are answered immediately (key code, device ID, EEPROM DWORD),
 *   - write commands are copied verbatim into spi_rx_fifo and committed on CS rising.
 * Everything else runs in main(): decoding write frames, driving the LED latches and
 * LCDs, keypad scanning, PWM, and EEPROM writes. Because the ISR never touches the
 * shared RD/RA/RE bus, main() owns it and needs no interrupt masking to drive it.
 */

// =====================================================================================
// Pin Definitions
// =====================================================================================
#define CS_PIN          (PORTCbits.RC2 ^ SPI_CS_INVERTED)     // 0 = selected
#define SPI_DIN_XOR     (SPI_DIN_INVERTED ? 0xFF : 0x00)
#define SPI_DOUT_XOR    (SPI_DOUT_INVERTED ? 0xFF : 0x00)
#define MISO_LAT        LATCbits.LATC4

#define LATCH_DATA_LAT  LATD           // RD0-RD7: Shared 8-bit bus (LED latches + both LCDs)
#define LATCH_ADDR_LAT  LATA           // RA0-RA2: 74LS138 address A0-A2 (selects LED latch)
#define LATCH_WR_LAT    LATAbits.LATA4 // RA4: Active-HIGH WR strobe (74LS138 E3; E1/E2 are tied low)

#define LCD0_E_LAT      LATEbits.LATE1 // RE1: Enable strobe for LCD 0 (active HIGH)
#define LCD1_E_LAT      LATEbits.LATE2 // RE2: Enable strobe for LCD 1 (active HIGH)
#define LCD_DI_LAT      LATAbits.LATA5 // RA5: 0 = Command, 1 = Display Data
#define LCD_CS1_LAT     LATAbits.LATA6 // RA6: Left 64x64 controller select (active HIGH, see below)
#define LCD_CS2_LAT     LATAbits.LATA7 // RA7: Right 64x64 controller select (active HIGH)
// The NHD-12864MZ-FSW-GBW-L datasheet pin table calls these CS1B/CS2B, active low, but on
// the modules fitted they select when HIGH (confirmed by test). Idle = LOW = deselected.
#define LATCH_OE_N_LAT  LATBbits.LATB4 // RB4: Active-low OE for 74HCT574s (10k pull-up to +5V)
#define LCD_RST_N_LAT   LATBbits.LATB5 // RB5: Active-low RST for both LCDs (10k pull-down to GND)

// =====================================================================================
// SPI Protocol Address Map  (first byte of a frame: bit 7 = read, bits 6:0 = address)
// =====================================================================================
#define CMD_READ_BIT            0x80
#define ADDR_KEY_CODE           0x00   // Read 1 byte: pending key code (wire = 0x80)
#define ADDR_DEVICE_ID          0x01   // Read 1 byte: returns 0xA5 (wire = 0x81)
#define DEVICE_ID_MAGIC         0xA5

// Real-time LEDs of one channel, 2 bytes in one frame (other lengths are ignored):
//   byte 0: [7:3] = VU bar (0..16 LEDs), [2:0] = error level (0..7)
//   byte 1: direction, 256 steps per turn (1.4 deg): [7:5] = LED, [4:0] = blend to the next LED
//           Ignored when the VU bar is 0: without a signal there is no direction, so all
//           direction LEDs of the channel are off.
#define ADDR_REALTIME_CH0       0x02   // Write 2 bytes: Ch 0 (low band,  latches 0, 1, 2)
#define ADDR_REALTIME_CH1       0x03   // Write 2 bytes: Ch 1 (high band, latches 3, 4, 5)
#define REALTIME_FRAME_LEN      2
#define ADDR_GENERIC_LEDS       0x06   // Write 1 byte: Bits [3:0] = 4 FPGA status LEDs on Latch 6
                                       //   0 = ON_LOW, 1 = ON_HIGH (channel operating), 2 = AUX1, 3 = AUX2
#define ADDR_LCD_CLEAR          0x07   // Write 1 byte: Bit 0 = Clear LCD 0, Bit 1 = Clear LCD 1
#define ADDR_PIC_STATUS         0x08   // Read 1 byte (wire = 0x88): PIC_STATUS_* bits; clears RESET
#define PIC_STATUS_RESET        0x80   // [7] PIC has (re)started since the last status read
#define PIC_STATUS_KEY          0x01   // [0] Key code pending (read it with ADDR_KEY_CODE)

// LCD 0 Small Font (8x10, 6 rows x 16 cols)
#define ADDR_LCD0_SMALL_NORM_START  0x10   // Write 1..16 ASCII bytes: Row 0..5 (Normal)
#define ADDR_LCD0_SMALL_NORM_END    0x15
#define ADDR_LCD0_SMALL_INV_START   0x18   // Write 1..16 ASCII bytes: Row 0..5 (Inverted highlight)
#define ADDR_LCD0_SMALL_INV_END     0x1D

// LCD 1 Small Font (8x10, 6 rows x 16 cols)
#define ADDR_LCD1_SMALL_NORM_START  0x20   // Write 1..16 ASCII bytes: Row 0..5 (Normal)
#define ADDR_LCD1_SMALL_NORM_END    0x25
#define ADDR_LCD1_SMALL_INV_START   0x28   // Write 1..16 ASCII bytes: Row 0..5 (Inverted highlight)
#define ADDR_LCD1_SMALL_INV_END     0x2D

// LCD 0 & LCD 1 Large Font (16x20, 3 rows x 8 cols)
#define ADDR_LCD0_LARGE_START       0x30   // Write 1..8 ASCII bytes: LCD 0 Row 0..2
#define ADDR_LCD0_LARGE_END         0x32
#define ADDR_LCD1_LARGE_START       0x38   // Write 1..8 ASCII bytes: LCD 1 Row 0..2
#define ADDR_LCD1_LARGE_END         0x3A

// EEPROM DWORDs: write exactly 4 data bytes + CRC; reads return 4 data bytes + CRC.
// CRC-8 (poly 0x07, init 0xFF, MSB first, no final XOR) over the address byte
// (0x40..0x7F, read bit cleared) and the 4 data bytes. Bad writes are ignored.
#define ADDR_EEPROM_CH0_START   0x40   // Read/Write: Ch 0 EEPROM DWORDs (0..31)
#define ADDR_EEPROM_CH1_START   0x60   // Read/Write: Ch 1 EEPROM DWORDs (32..63)
#define EEPROM_FRAME_LEN        5      // 4 data bytes + CRC
#define ADDR_EEPROM_START       0x40
#define ADDR_EEPROM_END         0x7F
#define TOTAL_CONFIG_DWORDS     0x40   // 64 DWORDs = 256 bytes (100% of EEPROM)
#define TOTAL_CONFIG_BYTES      (TOTAL_CONFIG_DWORDS * 4U)

// =====================================================================================
// LED latch addresses (74LS138 outputs Y0..Y6)
// =====================================================================================
#define LED_VU_LOW              0      // Latches 0 (LSB) & 1 (MSB)
#define LED_DIR_LOW             2
#define LED_VU_HIGH             3      // Latches 3 (LSB) & 4 (MSB)
#define LED_DIR_HIGH            5
#define LED_STATE               6
#define LED_LATCH_COUNT         7

// Status latch bits
#define STATE_FPGA_MASK         0x0F   // [3:0] FPGA status LEDs (ADDR_GENERIC_LEDS)
#define STATE_MCU_ALIVE         0x10   // [4]   MCU heartbeat
#define STATE_SPI_COMM          0x20   // [5]   SPI activity
#define STATE_ERR_CH0           0x40   // [6]   Ch 0 error (DIR_LOW_ERR), PWM
#define STATE_ERR_CH1           0x80   // [7]   Ch 1 error (DIR_HIGH_ERR), PWM

// =====================================================================================
// Lookup Tables (Program Flash)
// =====================================================================================
// 16-LED cumulative thermometer bargraph lookup (0..16 lit LEDs)
static const uint16_t vu_bar_lut[] = {
    0x0000, 0x0001, 0x0003, 0x0007,
    0x000F, 0x001F, 0x003F, 0x007F,
    0x00FF, 0x01FF, 0x03FF, 0x07FF,
    0x0FFF, 0x1FFF, 0x3FFF, 0x7FFF,
    0xFFFF
};

// 4x5 Matrix to ASCII / Key-Code lookup. Non-ASCII keys use bit 7 = 1:
//   0x81 = UP, 0x82 = DOWN, 0x83 = RIGHT, 0x84 = LEFT, 0x91 = F1, 0x92 = F2
static const uint8_t keymap_lut[4][5] = {
    // Col 0 (RC0), Col 1 (RC1), Col 2 (RC6), Col 3 (RC7), Col 4 (RE0)
    { '7',  '8',  '9',  0x08, 0x81 }, // Row 0 (RB0): 7, 8, 9, DEL, UP
    { '4',  '5',  '6',  0x84, '0' },  // Row 1 (RB1): 4, 5, 6, LEFT, 0
    { '1',  '2',  '3',  '.',  0x82 }, // Row 2 (RB2): 1, 2, 3, '.', DOWN
    { 0x91, 0x1B, 0x83, 0x0D,  0x92 } // Row 3 (RB3): F1, ESC, RIGHT, END, F2
};

// =====================================================================================
// State shared between ISR and main()  (everything here is volatile)
// =====================================================================================

// --- Key ring buffer: main() pushes, ISR pops (ADDR_KEY_CODE read) ---
#define KEY_BUF_SIZE 16
static volatile uint8_t key_buf[KEY_BUF_SIZE];
static volatile uint8_t key_head = 0;   // written by main()
static volatile uint8_t key_tail = 0;   // written by ISR

// Macro avoids XC8 advisory (1510) for shared call graphs between main() and isr()
#define key_available() (key_head != key_tail)

// Set at boot, cleared when the FPGA reads ADDR_PIC_STATUS (tells it to resend state)
static volatile bool pic_reset_pending = true;

// Link watch: set by the ISR on each status read, and by main() for each valid write
static volatile bool link_seen = false;
// Asks for a status read to see if the FPGA is there; cleared by the status read
static volatile bool link_ping = false;

// Idle MISO level: "read my status" (key pending, restarted or link check)
#define attention() (key_available() || pic_reset_pending || link_ping)
#define MISO_IDLE_LEVEL (SPI_ONE_WAY ? 1 : ((attention() ? 1 : 0) ^ SPI_DOUT_INVERTED))

// --- RAM-cached EEPROM configuration: main() writes (with GIE off), ISR reads ---
static volatile uint8_t config_ram[TOTAL_CONFIG_BYTES];
static volatile uint8_t config_crc[TOTAL_CONFIG_DWORDS];  // CRC per DWORD, for read replies

// --- SPI write-frame FIFO: ISR produces, main() consumes ---
// Each committed frame is stored as: [data_len] [cmd] [data_0 .. data_len-1]
#define SPI_MAX_DATA      16
#define SPI_FIFO_SIZE     64                   // Power of two
#define SPI_FIFO_MASK     (SPI_FIFO_SIZE - 1)
static volatile uint8_t spi_fifo[SPI_FIFO_SIZE];
static volatile uint8_t spi_fifo_commit = 0;  // End of last complete frame (written by ISR)
static volatile uint8_t spi_fifo_tail   = 0;  // Read position (written by main)

static volatile bool    spi_activity = false; // Set by ISR on each CS assertion

// --- SPI ISR-private state ---
static uint8_t spi_cmd;
static uint8_t spi_byte_idx;                   // Bytes received in this frame (cmd = 0)
static uint8_t spi_tx_buf[EEPROM_FRAME_LEN];   // EEPROM DWORD + CRC snapshot for reads
static uint8_t spi_fifo_wr;                    // Write position of the frame in progress
static uint8_t spi_frame_start;                // Header position of the frame in progress
static bool    spi_frame_overflow;

// =====================================================================================
// State owned by main()  (never touched by the ISR, so not volatile)
// =====================================================================================

// --- Compass & error PWM state ---
static bool    comp_on[]   = {false, false}; // false = all direction LEDs off (VU bar is 0)
static uint8_t comp_sec[]  = {0, 0}; // Primary LED index (0..7)
static uint8_t comp_duty[] = {0, 0}; // Next-LED duty (0..31 out of 32)
static uint8_t err_duty[]  = {0, 0}; // Error LED level (0 = off .. 7 = on, see err_duty_lut)

static uint8_t fpga_op_leds   = 0x00; // STATE_FPGA_MASK bits from ADDR_GENERIC_LEDS
static uint8_t mcu_alive_led  = 0x00; // STATE_MCU_ALIVE when on
static uint8_t spi_comm_led   = 0x00; // STATE_SPI_COMM when on
static uint8_t spi_comm_ticks = 0;    // Retriggerable ~100 ms hold counter (in 5 ms units)

// --- EEPROM write-back: one bit per config byte that still needs writing ---
static uint8_t config_dirty[TOTAL_CONFIG_BYTES / 8];
static bool    config_pending = false; // Some config_dirty bit may be set (skips the scan)

// --- Screen character buffer: 2 LCDs x 6 slots x 16 chars ---
#define LCD_MODE_BLANK        0
#define LCD_MODE_SMALL        1   // 8x10 row
#define LCD_MODE_LARGE        2   // 16x20 row, top half
#define LCD_MODE_LARGE_LOWER  3   // 16x20 row, bottom half (reserved, not drawn)

static uint8_t lcd_slot_mode[2][6];
static char    lcd_text_buf[2][6][16];
static uint8_t lcd_dirty_pages[2] = {0, 0}; // Bitmask of KS0108 pages (0..7) needing flush
static uint8_t lcd_inv_mask[2]    = {0, 0};

// =====================================================================================
// SPI client (interrupt context)
// =====================================================================================

#if SPI_DIAG
static volatile uint16_t diag_cs_cnt;       // CS falling edges
static volatile uint16_t diag_byte_cnt;     // Bytes received
// Frames as decoded by main(), by type
static uint16_t diag_led_cnt;               // Status LEDs (0x06), since the start
static uint16_t diag_lcd_cnt;               // LCD clear and text, since the start
static uint16_t diag_bad_cnt;               // Anything else, since the start
static char diag_spi_row[] = "SPI             ";    // Last frame that was not LCD text
static char diag_lcd_row[] = "TXT             ";    // Last LCD text: command and characters
static const char hex_digits[] = "0123456789ABCDEF";
#endif

static inline void spi_fifo_push_isr(uint8_t b)
{
    uint8_t next = (uint8_t)((spi_fifo_wr + 1) & SPI_FIFO_MASK);
    if (next == spi_fifo_tail)
    {
        spi_frame_overflow = true; // Frame will be dropped at CS rising
        return;
    }
    spi_fifo[spi_fifo_wr] = b;
    spi_fifo_wr = next;
}

static inline uint8_t key_pop_isr(void)
{
    if (key_head == key_tail)
    {
        return 0x00;
    }
    uint8_t k = key_buf[key_tail];
    key_tail = (uint8_t)((key_tail + 1) & (KEY_BUF_SIZE - 1));
    return k;
}

// CS falling: arm MSSP1 for a new frame
static inline void spi_frame_begin_isr(void)
{
    spi_byte_idx = 0;
    spi_cmd      = 0;
    SSP1CON1bits.SSPOV = 0;
    SSP1CON1bits.WCOL  = 0;
    SSP1BUF = SPI_DOUT_XOR;
    SSP1CON1bits.SSPEN = 1; // Hands RC4 (MISO) to MSSP1 SDO1
    PIR3bits.SSP1IF = 0;
    PIE3bits.SSP1IE = 1;
    spi_activity = true;
#if SPI_DIAG
    diag_cs_cnt++;
#endif
}

// One byte received: answer reads now, queue writes for main()
static void spi_byte_isr(void)
{
    PIR3bits.SSP1IF = 0;
    uint8_t rx = SSP1BUF ^ SPI_DIN_XOR;
    uint8_t n  = spi_byte_idx;
    uint8_t tx = 0x00;

#if SPI_DIAG
    diag_byte_cnt++;
#endif

    if (n == 0)
    {
        // Command byte
        spi_cmd = rx;
        if (rx & CMD_READ_BIT)
        {
            uint8_t addr = rx & 0x7F;
            if (addr == ADDR_KEY_CODE)
            {
                tx = key_pop_isr();
            }
            else if (addr == ADDR_DEVICE_ID)
            {
                tx = DEVICE_ID_MAGIC;
            }
            else if (addr == ADDR_PIC_STATUS)
            {
                tx = (uint8_t)((pic_reset_pending ? PIC_STATUS_RESET : 0) |
                               (key_available() ? PIC_STATUS_KEY : 0));
                pic_reset_pending = false;
                link_ping = false;
                link_seen = true;
            }
            else if (addr >= ADDR_EEPROM_START)
            {
                // Snapshot the DWORD so a concurrent update can't tear the reply
                uint8_t base = (uint8_t)((addr - ADDR_EEPROM_START) * 4U);
                spi_tx_buf[0] = config_ram[base + 0];
                spi_tx_buf[1] = config_ram[base + 1];
                spi_tx_buf[2] = config_ram[base + 2];
                spi_tx_buf[3] = config_ram[base + 3];
                spi_tx_buf[4] = config_crc[addr - ADDR_EEPROM_START];
                tx = spi_tx_buf[0];
            }
            else
            {
                tx = 0xFF;
            }
        }
        else
        {
            spi_fifo_wr        = spi_fifo_commit;
            spi_frame_start    = spi_fifo_wr;
            spi_frame_overflow = false;
            spi_fifo_push_isr(0);  // Length placeholder, filled in on CS rising
            spi_fifo_push_isr(rx);
        }
    }
    else if (spi_cmd & CMD_READ_BIT)
    {
        // Read data phase: only EEPROM reads return more than one byte
        if ((spi_cmd & 0x7F) >= ADDR_EEPROM_START && n < EEPROM_FRAME_LEN)
        {
            tx = spi_tx_buf[n];
        }
    }
    else if (n <= SPI_MAX_DATA)
    {
        spi_fifo_push_isr(rx);
    }

    if (n != 0xFF)
    {
        spi_byte_idx = (uint8_t)(n + 1);
    }
    SSP1BUF = tx ^ SPI_DOUT_XOR;
}

// CS rising: release MISO and hand a completed write frame to main()
static inline void spi_frame_end_isr(void)
{
    // The last byte may complete just before CS rises; don't lose it
    if (PIE3bits.SSP1IE && PIR3bits.SSP1IF)
    {
        spi_byte_isr();
    }
    PIE3bits.SSP1IE = 0;
    SSP1CON1bits.SSPEN = 0; // Returns RC4 (MISO) to GPIO LATC4
    MISO_LAT = MISO_IDLE_LEVEL;

    if (spi_byte_idx != 0 && !(spi_cmd & CMD_READ_BIT) && !spi_frame_overflow)
    {
        spi_fifo[spi_frame_start] = (uint8_t)((spi_fifo_wr - spi_frame_start - 2) & SPI_FIFO_MASK);
        spi_fifo_commit = spi_fifo_wr;
    }
}

void __interrupt() isr(void)
{
    if (PIE3bits.SSP1IE && PIR3bits.SSP1IF)
    {
        spi_byte_isr();
    }

    if (PIE0bits.IOCIE && IOCCFbits.IOCCF2)
    {
        IOCCFbits.IOCCF2 = 0;
        if (CS_PIN == 0)
        {
            spi_frame_begin_isr();
        }
        else
        {
            spi_frame_end_isr();
        }
    }
}

// =====================================================================================
// Low-level bus drivers (main context only)
// =====================================================================================

// Write an 8-bit value to LED output latch 0..6
static void latch_write(uint8_t latch_addr, uint8_t data)
{
    LATCH_DATA_LAT = data;
    // Set A0-A2 on RA0-RA2 while preserving LCD control bits (RA5-RA7), with WR (RA4) LOW.
    // WR low disables the 74LS138, so all latch clocks stay high and changing the address
    // cannot produce a clock edge on any latch.
    LATCH_ADDR_LAT = (uint8_t)((LATCH_ADDR_LAT & 0xE0) | (latch_addr & 0x07));
    NOP();              // Address/Data setup (~125 ns)
    LATCH_WR_LAT = 1;   // Enable the 138: the selected latch clock goes low
    NOP();
    LATCH_WR_LAT = 0;   // Disable: that clock rises and the latch captures the data
}

// Write a 16-LED cumulative dB bargraph (0..16 LEDs)
static void meter_write(uint8_t base_latch, uint8_t led_count)
{
    if (led_count > 16)
    {
        led_count = 16;
    }
    uint16_t mask = vu_bar_lut[led_count];
    latch_write(base_latch,     (uint8_t)(mask & 0xFF));
    latch_write(base_latch + 1, (uint8_t)(mask >> 8));
}

// Write an 8-bit command/data byte to a KS0108 graphic LCD
// ctrl: bit 0 = CS1, bit 1 = CS2, bit 2 = D/I (0 = Command, 1 = Data)
static void lcd_write(uint8_t lcd_id, uint8_t ctrl, uint8_t data)
{
    // 1. Assert active-HIGH CS1 / CS2 (1 = selected) and D/I
    LCD_CS1_LAT = (ctrl & 0x01) ? 1 : 0;
    LCD_CS2_LAT = (ctrl & 0x02) ? 1 : 0;
    LCD_DI_LAT  = (ctrl & 0x04) ? 1 : 0;
    LATCH_DATA_LAT = data;

    // Setup time tAS (>= 140 ns required -> 2 NOPs = 250 ns)
    NOP();
    NOP();

    // 2. Pulse Enable (E) HIGH for 1.5 us (12 NOPs at 32 MHz)
    if (lcd_id == 0)
    {
        LCD0_E_LAT = 1;
        NOP(); NOP(); NOP(); NOP();
        NOP(); NOP(); NOP(); NOP();
        NOP(); NOP(); NOP(); NOP();
        LCD0_E_LAT = 0;
    }
    else
    {
        LCD1_E_LAT = 1;
        NOP(); NOP(); NOP(); NOP();
        NOP(); NOP(); NOP(); NOP();
        NOP(); NOP(); NOP(); NOP();
        LCD1_E_LAT = 0;
    }

    // Hold time tAH / tDHW (>= 20 ns -> 2 NOPs = 250 ns)
    NOP();
    NOP();

    // 3. Deselect both CS1 and CS2 (idle LOW)
    LCD_CS1_LAT = 0;
    LCD_CS2_LAT = 0;
}

// =====================================================================================
// EEPROM-backed configuration (PIC16F18877 256-byte data EEPROM at 0x7000)
// =====================================================================================

static uint8_t eeprom_read_byte(uint8_t addr)
{
    NVMADRH = 0x70;
    NVMADRL = addr;
    NVMCON1bits.NVMREGS = 1;
    NVMCON1bits.RD = 1;
    return NVMDATL;
}

// Starts a write and returns at once; the CPU keeps running while NVMCON1bits.WR is set
static void eeprom_write_start(uint8_t addr, uint8_t data)
{
    NVMADRH = 0x70;
    NVMADRL = addr;
    NVMDATL = data;
    NVMCON1bits.NVMREGS = 1;
    NVMCON1bits.WREN = 1;

    INTCONbits.GIE = 0;
    NVMCON2 = 0x55;
    NVMCON2 = 0xAA;
    NVMCON1bits.WR = 1;
    INTCONbits.GIE = 1;
}

// CRC-8, poly 0x07, init 0xFF over [address, d0..d3] (see ADDR_EEPROM_CH0_START)
static uint8_t config_crc_calc(uint8_t idx, const uint8_t *d)
{
    uint8_t crc = 0xFF;
    uint8_t b   = (uint8_t)(ADDR_EEPROM_START + idx);
    uint8_t n   = 0;

    for (;;)
    {
        crc ^= b;
        for (uint8_t i = 0; i < 8; i++)
        {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
        }
        if (n == 4)
        {
            return crc;
        }
        b = d[n++];
    }
}

// Runs before interrupts are enabled
static void config_load_from_eeprom(void)
{
    uint8_t i = 0;
    do
    {
        config_ram[i] = eeprom_read_byte(i);
    } while (++i != 0);

    for (i = 0; i < TOTAL_CONFIG_DWORDS; i++)
    {
        config_crc[i] = config_crc_calc(i, (const uint8_t *)&config_ram[i * 4U]);
    }
}

// Updates one config DWORD in RAM and queues it for EEPROM write-back
static void config_write_dword(uint8_t idx, const uint8_t *src)
{
    uint8_t base = (uint8_t)(idx * 4U);
    uint8_t crc  = config_crc_calc(idx, src);

    INTCONbits.GIE = 0; // ISR may be snapshotting this DWORD for a read
    config_ram[base + 0] = src[0];
    config_ram[base + 1] = src[1];
    config_ram[base + 2] = src[2];
    config_ram[base + 3] = src[3];
    config_crc[idx]      = crc;
    INTCONbits.GIE = 1;

    config_dirty[idx >> 1] |= (idx & 1) ? 0xF0 : 0x0F;
    config_pending = true;
}

// Writes at most one dirty byte per call, without waiting for the ~4 ms write cycle
static void config_flush_task(void)
{
    if (!config_pending || NVMCON1bits.WR)
    {
        return; // Previous write still in progress
    }
    NVMCON1bits.WREN = 0;

    for (uint8_t i = 0; i < sizeof(config_dirty); i++)
    {
        uint8_t m = config_dirty[i];
        if (m == 0)
        {
            continue;
        }

        uint8_t bit = 0;
        while (!(m & 1))
        {
            m >>= 1;
            bit++;
        }
        config_dirty[i] &= (uint8_t)~(1U << bit);

        uint8_t addr = (uint8_t)((i << 3) | bit);
        uint8_t val  = config_ram[addr];
        if (eeprom_read_byte(addr) != val)
        {
            eeprom_write_start(addr, val);
        }
        return;
    }
    config_pending = false; // Scanned everything: nothing left to write
}

// =====================================================================================
// LCD text model and renderer
// =====================================================================================

// Sets the mode, highlight and text of one slot and marks its pages dirty.
// text is copied up to len bytes or a NUL, and the rest of the row is padded with spaces.
static void lcd_set_row(uint8_t lcd_id, uint8_t slot, uint8_t mode, bool inv,
                        const char *text, uint8_t len)
{
    uint8_t bit    = (uint8_t)(1U << slot);
    uint8_t max_c  = (mode == LCD_MODE_LARGE) ? 8 : 16;
    // Redraw 20 px if the slot holds or held a large row, so no stale bottom half remains
    uint8_t height = (mode == LCD_MODE_LARGE || lcd_slot_mode[lcd_id][slot] == LCD_MODE_LARGE) ? 20 : 10;

    lcd_slot_mode[lcd_id][slot] = mode;
    if (inv)
    {
        lcd_inv_mask[lcd_id] |= bit;
    }
    else
    {
        lcd_inv_mask[lcd_id] &= (uint8_t)~bit;
    }

    if (mode == LCD_MODE_LARGE && slot < 5)
    {
        lcd_slot_mode[lcd_id][slot + 1] = LCD_MODE_LARGE_LOWER; // Reserve lower 10 px
        lcd_inv_mask[lcd_id] &= (uint8_t)~(bit << 1);
    }

    for (uint8_t c = 0; c < max_c; c++)
    {
        char ch = ' ';
        if (c < len && *text)
        {
            ch = *text++;
        }
        lcd_text_buf[lcd_id][slot][c] = ch;
    }

    // Mark the KS0108 pages covered by pixel rows y0..y1 (2 px top margin, 10 px per slot)
    uint8_t y0 = (uint8_t)(2 + slot * 10);
    uint8_t y1 = (uint8_t)(y0 + height - 1);
    if (y1 > 63)
    {
        y1 = 63;
    }
    lcd_dirty_pages[lcd_id] |= (uint8_t)(0xFF << (y0 >> 3)) & (uint8_t)(0xFF >> (7 - (y1 >> 3)));
}

static void lcd_clear(uint8_t lcd_id)
{
    for (uint8_t s = 0; s < 6; s++)
    {
        lcd_slot_mode[lcd_id][s] = LCD_MODE_BLANK;
    }
    lcd_inv_mask[lcd_id]    = 0;
    lcd_dirty_pages[lcd_id] = 0xFF; // Mark all 8 KS0108 pages dirty
}

// ---- LCD write pacing -------------------------------------------------------------
// The NT7108 is busy for up to 3/fCLK after every write and ignores anything written
// meanwhile; with fCLK >= 50 kHz (tCY <= 20 us) that is at most 60 us. Bytes are sent from
// the 16 us Timer2 tick, one step per LCD_TICKS_PER_WRITE ticks.
// Ticks are polled, so two can be seen back to back: the "+ 1" keeps the real gap
// >= (LCD_TICKS_PER_WRITE - 1) * 16 us.
// Each controller is only busy after its own write, so both halves of a page are sent
// together: one step writes column x to CS1 and then to CS2, and both busy times overlap
// in the same wait. Set Page / Set Y are identical for both halves and go to CS1 and CS2
// in a single write.
#define LCD_BUSY_US           60
#define LCD_TICKS_PER_WRITE   ((LCD_BUSY_US + 15) / 16 + 1)

#define LCD_TX_IDLE           0xFF
#define LCD_TX_DATA_FIRST     2      // pos 0 = set page, pos 1 = set Y, pos 2..65 = data
#define LCD_TX_DATA_END       (LCD_TX_DATA_FIRST + 64)

static uint8_t lcd_strip[2][64];     // Pixel columns of one page: [0] = CS1 (X 0..63), [1] = CS2 (X 64..127)
static uint8_t lcd_tx_id;
static uint8_t lcd_tx_page;
static uint8_t lcd_tx_pos = LCD_TX_IDLE;

// Blocking wait (init only) for the worst-case controller busy time
static void lcd_wait_busy(void)
{
    __delay_us(LCD_BUSY_US);
}

// Composes one controller half (64 columns) of one 8-pixel-tall page into lcd_strip[half]
static void lcd_compose_half(uint8_t lcd_id, uint8_t page, uint8_t half)
{
    uint8_t *strip  = lcd_strip[half];
    uint8_t page_y0 = (uint8_t)(page * 8);
    uint8_t page_y1 = (uint8_t)(page_y0 + 7);

    for (uint8_t x = 0; x < 64; x++)
    {
        strip[x] = 0x00;
    }

    for (uint8_t slot = 0; slot < 6; slot++)
    {
        uint8_t mode = lcd_slot_mode[lcd_id][slot];
        if (mode == LCD_MODE_BLANK || mode == LCD_MODE_LARGE_LOWER)
        {
            continue;
        }

        uint8_t row_y0 = (uint8_t)(2 + slot * 10); // 2 px top margin, 10 px per slot
        uint8_t row_h  = (mode == LCD_MODE_LARGE) ? 20 : 10;
        uint8_t row_y1 = (uint8_t)(row_y0 + row_h - 1);

        if (row_y1 < page_y0 || row_y0 > page_y1)
        {
            continue;
        }

        if (mode == LCD_MODE_SMALL)
        {
            // 8 characters per half (half=0 -> chars 0..7, half=1 -> chars 8..15)
            uint8_t c_start  = (uint8_t)(half * 8);
            uint8_t row_mask = (row_y0 >= page_y0)
                ? (uint8_t)(0x3FFU << (row_y0 - page_y0))
                : (uint8_t)(0x3FFU >> (page_y0 - row_y0));
            bool is_inv = (lcd_inv_mask[lcd_id] & (1U << slot)) != 0;

            for (uint8_t i = 0; i < 8; i++)
            {
                uint8_t ch     = (uint8_t)lcd_text_buf[lcd_id][slot][c_start + i];
                uint8_t idx    = (ch >= 0x20 && ch <= 0x7F) ? (uint8_t)(ch - 0x20) : 0;
                uint8_t x_cell = (uint8_t)(i * 8);

                // Draw 5 active glyph columns (with 1 px left pad)
                for (uint8_t col = 0; col < 5; col++)
                {
                    uint16_t glyph = font8x10[idx][col];
                    uint8_t bits = (row_y0 >= page_y0)
                        ? (uint8_t)(glyph << (row_y0 - page_y0))
                        : (uint8_t)(glyph >> (page_y0 - row_y0));
                    strip[x_cell + 1 + col] |= bits;
                }

                // Invert all 8 columns of the cell across the 10-px row height if selected
                if (is_inv)
                {
                    for (uint8_t col = 0; col < 8; col++)
                    {
                        strip[x_cell + col] ^= row_mask;
                    }
                }
            }
        }
        else
        {
            // 4 characters per half (half=0 -> chars 0..3, half=1 -> chars 4..7)
            uint8_t c_start = (uint8_t)(half * 4);
            for (uint8_t i = 0; i < 4; i++)
            {
                uint8_t ch     = (uint8_t)lcd_text_buf[lcd_id][slot][c_start + i];
                uint8_t idx    = (ch >= 0x20 && ch <= 0x7F) ? (uint8_t)(ch - 0x20) : 0;
                uint8_t x_base = (uint8_t)(i * 16 + 3);

                for (uint8_t col = 0; col < 10; col++)
                {
                    uint32_t glyph20 = ((uint32_t)font16x20[idx][col][0]) |
                                       ((uint32_t)font16x20[idx][col][1] << 8) |
                                       ((uint32_t)font16x20[idx][col][2] << 16);
                    uint8_t bits = (row_y0 >= page_y0)
                        ? (uint8_t)(glyph20 << (row_y0 - page_y0))
                        : (uint8_t)(glyph20 >> (page_y0 - row_y0));
                    strip[x_base + col] |= bits;
                }
            }
        }
    }
}

// Called on every Timer2 tick: sends at most one step (a command to both controllers, or
// one data byte to each), paced for the controller busy time
static void lcd_tx_tick(void)
{
    static uint8_t wait = 0;   // Ticks left before the next write is allowed

    if (wait != 0)
    {
        wait--;
        return;
    }
    if (lcd_tx_pos == LCD_TX_IDLE)
    {
        return;
    }

    // ctrl bit 0 = CS1, bit 1 = CS2, bit 2 = data
    if (lcd_tx_pos == 0)
    {
        lcd_write(lcd_tx_id, 0x03, (uint8_t)(0xB8 | lcd_tx_page)); // Set Page (X address)
    }
    else if (lcd_tx_pos == 1)
    {
        lcd_write(lcd_tx_id, 0x03, 0x40);                          // Set Y address = 0
    }
    else
    {
        uint8_t x = (uint8_t)(lcd_tx_pos - LCD_TX_DATA_FIRST);
        lcd_write(lcd_tx_id, 0x05, lcd_strip[0][x]);
        lcd_write(lcd_tx_id, 0x06, lcd_strip[1][x]);
    }
    wait = LCD_TICKS_PER_WRITE - 1;

    if (++lcd_tx_pos == LCD_TX_DATA_END)
    {
        lcd_tx_pos = LCD_TX_IDLE;
    }
}

// Starts sending the next dirty KS0108 page once the previous one is finished
static void lcd_render_dirty_task(void)
{
    if (lcd_tx_pos != LCD_TX_IDLE)
    {
        return;
    }

    for (uint8_t id = 0; id < 2; id++)
    {
        uint8_t mask = lcd_dirty_pages[id];
        if (mask == 0)
        {
            continue;
        }
        for (uint8_t p = 0; p < 8; p++)
        {
            uint8_t bit = (uint8_t)(1U << p);
            if (mask & bit)
            {
                // Clear first: a change made while sending marks the page dirty again
                lcd_dirty_pages[id] &= (uint8_t)~bit;
                lcd_tx_id   = id;
                lcd_tx_page = p;
                lcd_compose_half(id, p, 0);
                lcd_compose_half(id, p, 1);
                lcd_tx_pos  = 0;
                return;
            }
        }
    }
}

// =====================================================================================
// SPI write-frame processing (main context)
// =====================================================================================

typedef struct
{
    uint8_t cmd;
    uint8_t len;
    uint8_t data[SPI_MAX_DATA];
} spi_frame_t;

// Takes the oldest committed write frame from the FIFO. Returns false if none.
static bool spi_frame_pop(spi_frame_t *f)
{
    uint8_t t = spi_fifo_tail;
    if (t == spi_fifo_commit)
    {
        return false;
    }

    f->len = spi_fifo[t];
    t = (uint8_t)((t + 1) & SPI_FIFO_MASK);
    f->cmd = spi_fifo[t];
    t = (uint8_t)((t + 1) & SPI_FIFO_MASK);
    for (uint8_t i = 0; i < f->len; i++)
    {
        f->data[i] = spi_fifo[t];
        t = (uint8_t)((t + 1) & SPI_FIFO_MASK);
    }

    spi_fifo_tail = t; // Single-byte store frees the space for the ISR
    return true;
}

static void realtime_write(uint8_t ch, uint8_t vu_err, uint8_t dir)
{
    uint8_t vu = (uint8_t)(vu_err >> 3);

    comp_on[ch]   = (vu != 0); // No amplitude: the direction is meaningless
    comp_sec[ch]  = (uint8_t)(dir >> 5);
    comp_duty[ch] = dir & 0x1F;
    err_duty[ch]  = vu_err & 0x07;
    meter_write(ch ? LED_VU_HIGH : LED_VU_LOW, vu);
}

// =====================================================================================
// Link watch: OFFLINE on the LCDs and all FPGA LEDs off when the FPGA is gone
// =====================================================================================
#if LINK_WATCH
#define LINK_PING_TICKS     200     // 1 s without a valid frame: ask the FPGA for a status read
#define LINK_OFFLINE_TICKS  300     // 1.5 s: no answer, the FPGA is off, not loaded or unplugged

static bool link_online = true;

// Called for every valid frame, before its data is used
static void link_up(void)
{
    link_seen = true;
    if (!link_online)
    {
        link_online = true;
        lcd_clear(0);
        lcd_clear(1);
    }
}

static void link_down(void)
{
    link_online  = false;
    fpga_op_leds = 0;
    realtime_write(0, 0, 0);
    realtime_write(1, 0, 0);
    for (uint8_t id = 0; id < 2; id++)
    {
        lcd_clear(id);
        lcd_set_row(id, 2, LCD_MODE_LARGE, false, "OFFLINE", 7);
    }
    pic_reset_pending = true; // The FPGA must send everything again when it is back
}

// Every 5 ms. spi_lcd reads the PIC status by itself when the attention level (MISO while
// CS is high) rises, so a quiet FPGA also answers. The level goes low for one tick first,
// because it may already be high (a key that nobody has read). Repeated while offline.
static void link_watch_task(void)
{
    static uint16_t ticks = 0;
    bool idle;

    if (link_seen)
    {
        link_up();
        link_seen = false;
        ticks = 0;
        return;
    }

    ticks++;
    idle = (CS_PIN == 1 && SSP1CON1bits.SSPEN == 0);
    if (ticks == LINK_PING_TICKS)
    {
        if (idle)
        {
            MISO_LAT = (0 ^ SPI_DOUT_INVERTED);
        }
    }
    else if (ticks == LINK_PING_TICKS + 1)
    {
        link_ping = true;
        if (idle)
        {
            MISO_LAT = MISO_IDLE_LEVEL;
        }
    }
    else if (ticks >= LINK_OFFLINE_TICKS)
    {
        ticks = 0;
        if (link_online)
        {
            link_down();
        }
    }
}
#endif

static void spi_frame_process(const spi_frame_t *f)
{
    uint8_t addr = f->cmd & 0x7F;
    uint8_t d0   = f->data[0];

    if (f->len == 0)
    {
        return;
    }

#if SPI_DIAG
    if (addr == ADDR_LCD_CLEAR || (addr >= ADDR_LCD0_SMALL_NORM_START && addr < ADDR_EEPROM_START))
    {
        diag_lcd_cnt++;
        if (addr != ADDR_LCD_CLEAR)
        {
            diag_lcd_row[4] = hex_digits[addr >> 4];
            diag_lcd_row[5] = hex_digits[addr & 0x0F];
            for (uint8_t i = 0; i < 9; i++)
            {
                diag_lcd_row[7 + i] = (i < f->len) ? (char)f->data[i] : ' ';
            }
        }
        return; // The LCDs show the diagnostics
    }

    if (addr == ADDR_GENERIC_LEDS)
    {
        diag_led_cnt++;
    }
    else if (addr != ADDR_REALTIME_CH0 && addr != ADDR_REALTIME_CH1)
    {
        diag_bad_cnt++;
    }
    diag_spi_row[4] = hex_digits[addr >> 4];
    diag_spi_row[5] = hex_digits[addr & 0x0F];
    diag_spi_row[7] = hex_digits[d0 >> 4];
    diag_spi_row[8] = hex_digits[d0 & 0x0F];
    if (f->len > 1)
    {
        diag_spi_row[10] = hex_digits[f->data[1] >> 4];
        diag_spi_row[11] = hex_digits[f->data[1] & 0x0F];
    }
    else
    {
        diag_spi_row[10] = ' ';
        diag_spi_row[11] = ' ';
    }
#endif

    if (addr >= ADDR_EEPROM_START)
    {
        // Exact length and a matching CRC: noise on the link must not change the config
        uint8_t idx = (uint8_t)(addr - ADDR_EEPROM_START);
        if (f->len == EEPROM_FRAME_LEN && config_crc_calc(idx, f->data) == f->data[4])
        {
            config_write_dword(idx, f->data);
        }
    }
    else if (addr >= ADDR_LCD0_SMALL_NORM_START)
    {
#if LINK_WATCH
        if (addr <= ADDR_LCD1_LARGE_END)
        {
            link_up();
        }
#endif
        // LCD text rows. Small: 0x10-0x2D (bit 5 = LCD, bit 3 = inverted, bits 2:0 = row)
        //                Large: 0x30-0x3A (bit 3 = LCD, bits 2:0 = row)
        uint8_t row = addr & 0x07;
        if (addr <= ADDR_LCD1_SMALL_INV_END)
        {
            if (row <= 5)
            {
                lcd_set_row((addr >> 5) & 0x01, row, LCD_MODE_SMALL, (addr & 0x08) != 0,
                            (const char *)f->data, f->len);
            }
        }
        else if (addr <= ADDR_LCD1_LARGE_END)
        {
            if (row <= 2)
            {
                lcd_set_row((addr >> 3) & 0x01, (uint8_t)(row * 2), LCD_MODE_LARGE, false,
                            (const char *)f->data, f->len);
            }
        }
    }
    else if (addr == ADDR_REALTIME_CH0 || addr == ADDR_REALTIME_CH1)
    {
        if (f->len == REALTIME_FRAME_LEN)
        {
#if LINK_WATCH
            link_up();
#endif
            realtime_write(addr & 0x01, d0, f->data[1]);
        }
    }
    else if (addr == ADDR_GENERIC_LEDS)
    {
#if LINK_WATCH
        link_up();
#endif
        fpga_op_leds = d0 & STATE_FPGA_MASK;
    }
    else if (addr == ADDR_LCD_CLEAR)
    {
#if LINK_WATCH
        link_up();
#endif
        if (d0 & 0x01) lcd_clear(0);
        if (d0 & 0x02) lcd_clear(1);
    }
}

// =====================================================================================
// LEDs and keypad (main context)
// =====================================================================================

// Error LED level (0..7) -> on-time out of 64 PWM phases. Perceived brightness is roughly
// logarithmic, so each level doubles the duty: 0, 1.6, 3, 6, 12, 25, 50, 100 %.
static const uint8_t err_duty_lut[8] = {0, 1, 2, 4, 8, 16, 32, 64};

// Polled PWM: compasses use 32 steps (62.5 kHz / 32 = 1.95 kHz), error LEDs 64 steps
// (62.5 kHz / 64 = 977 Hz)
static void pwm_led_update_task(void)
{
    static uint8_t err_phase = 0;
    uint8_t pwm_phase;
    uint8_t s;
    uint8_t n;
    uint8_t led;

    err_phase = (uint8_t)((err_phase + 1) & 0x3F); // Counts 0..63
    pwm_phase = err_phase & 0x1F;                  // Counts 0..31: duty 0 -> primary LED only

    // Channel 0 compass
    s   = comp_sec[0];
    n   = (uint8_t)((s + 1) & 0x07);
    led = (pwm_phase >= comp_duty[0]) ? (uint8_t)(1U << s) : (uint8_t)(1U << n);
    latch_write(LED_DIR_LOW, comp_on[0] ? led : 0);

    // Channel 1 compass
    s   = comp_sec[1];
    n   = (uint8_t)((s + 1) & 0x07);
    led = (pwm_phase >= comp_duty[1]) ? (uint8_t)(1U << s) : (uint8_t)(1U << n);
    latch_write(LED_DIR_HIGH, comp_on[1] ? led : 0);

    // Status latch
    led = (uint8_t)((fpga_op_leds & STATE_FPGA_MASK) | spi_comm_led | mcu_alive_led);
    if (err_phase < err_duty_lut[err_duty[0]]) led |= STATE_ERR_CH0;
    if (err_phase < err_duty_lut[err_duty[1]]) led |= STATE_ERR_CH1;
    latch_write(LED_STATE, led);
}

static void key_push(uint8_t keycode)
{
    uint8_t next = (uint8_t)((key_head + 1) & (KEY_BUF_SIZE - 1));
    if (next != key_tail)
    {
        key_buf[key_head] = keycode;
        key_head = next;
    }
    // While idle, MISO doubles as an attention flag for the FPGA
    if (CS_PIN == 1 && SSP1CON1bits.SSPEN == 0)
    {
        MISO_LAT = MISO_IDLE_LEVEL;
    }
}

// A press or release is accepted once the scan has read the same result for this many
// 5 ms ticks after the change: 2 -> 10..15 ms from contact to key code.
#define KEY_DEBOUNCE_TICKS 2

// 4x5 debounced keypad matrix scanner
static void keypad_scan_task(void)
{
    static uint8_t last_raw = 0xFF;
    static uint8_t stable_count = 0;
    static bool key_held = false;
    uint8_t detected = 0xFF;

    for (uint8_t row = 0; row < 4; row++)
    {
        LATB = (uint8_t)((LATB | 0x0F) & ~(1U << row));
        __delay_us(5);
        uint8_t cols = 0;
        if (!PORTCbits.RC0) cols |= (1U << 0);
        if (!PORTCbits.RC1) cols |= (1U << 1);
        if (!PORTCbits.RC6) cols |= (1U << 2);
        if (!PORTCbits.RC7) cols |= (1U << 3);
        if (!PORTEbits.RE0) cols |= (1U << 4);

        if (cols != 0)
        {
            for (uint8_t col = 0; col < 5; col++)
            {
                if (cols & (1U << col))
                {
                    detected = keymap_lut[row][col];
                    break;
                }
            }
        }
    }
    LATB |= 0x0F;

    if (detected == last_raw)
    {
        if (stable_count < KEY_DEBOUNCE_TICKS && ++stable_count == KEY_DEBOUNCE_TICKS)
        {
            if (detected == 0xFF)
            {
                key_held = false;
            }
            else if (!key_held)
            {
                key_held = true;
                key_push(detected);
            }
        }
    }
    else
    {
        last_raw = detected;
        stable_count = 0;
    }
}

// Runs every ~5 ms: keypad, heartbeat and SPI activity LED
static void slow_tick_task(void)
{
    static uint8_t heartbeat_cnt = 0;

    keypad_scan_task();
#if LINK_WATCH
    link_watch_task();
#endif

#if STANDALONE_TEST
    // VU scan, both bands in step: one LED at a time, bit 0 (LSB latch) .. bit 15 (MSB latch), moving on
    // every 400 * 5 ms = 2 s (0.5 Hz), then starting over. The direction LEDs scan with it: one
    // LED at a time, bit 0 .. bit 7 of latches 2 and 5, solid (no blend), twice per VU pass.
    static uint16_t vu_scan_cnt = 399; // Light the first LED on the first tick
    static uint8_t  vu_scan_led = 15;
    if (++vu_scan_cnt >= 400)
    {
        vu_scan_cnt = 0;
        vu_scan_led = (uint8_t)((vu_scan_led + 1) & 0x0F);
        uint16_t mask = (uint16_t)(1U << vu_scan_led);
        latch_write(LED_VU_LOW,      (uint8_t)(mask & 0xFF));
        latch_write(LED_VU_LOW + 1,  (uint8_t)(mask >> 8));
        latch_write(LED_VU_HIGH,     (uint8_t)(mask & 0xFF));
        latch_write(LED_VU_HIGH + 1, (uint8_t)(mask >> 8));
        comp_on[0]   = true;
        comp_on[1]   = true;
        comp_sec[0]  = (uint8_t)(vu_scan_led & 0x07);
        comp_sec[1]  = (uint8_t)(vu_scan_led & 0x07);
        comp_duty[0] = 0; // 0 = only the primary LED, fully on
        comp_duty[1] = 0;
    }
#endif

    // MCU heartbeat (toggles every 50 * 5 ms = 250 ms -> 2 Hz blink)
    if (++heartbeat_cnt >= 50)
    {
        heartbeat_cnt = 0;
        mcu_alive_led ^= STATE_MCU_ALIVE;
#if STANDALONE_TEST
        // Error LED ramp: both step together on every D9 change, 0 (off) .. 7 (fully on),
        // then back to off: 8 steps x 250 ms = 2 s per ramp
        uint8_t d = (uint8_t)((err_duty[0] + 1) & 0x07);
        err_duty[0] = d;
        err_duty[1] = d;
#endif
    }

    // Retriggerable 100 ms pulse stretcher for FPGA SPI activity
    if (spi_activity)
    {
        spi_activity = false;
        spi_comm_ticks = 20;
    }
    if (spi_comm_ticks > 0)
    {
        spi_comm_ticks--;
        spi_comm_led = STATE_SPI_COMM;
    }
    else
    {
        spi_comm_led = 0x00;
    }
}

// =====================================================================================
// Standalone hardware test
// =====================================================================================
#if STANDALONE_TEST
static void run_standalone_test_step(void)
{
    static bool init_done = false;

    if (!init_done)
    {
        init_done = true;
        // LCD 0: Large header + normal & highlighted menu items
        lcd_set_row(0, 0, LCD_MODE_LARGE, false, "CH0 TEST", 16);
        lcd_set_row(0, 2, LCD_MODE_SMALL, false, "1. FREQUENCY    ", 16);
        lcd_set_row(0, 3, LCD_MODE_SMALL, true,  "2. GAIN [ACTIVE]", 16); // Reversed highlight bar
        lcd_set_row(0, 4, LCD_MODE_SMALL, false, "3. SQUELCH      ", 16);
        lcd_set_row(0, 5, LCD_MODE_SMALL, false, "KEY: 0123       ", 16);

        // LCD 1: Status readout
        lcd_set_row(1, 0, LCD_MODE_LARGE, false, "145.800 ", 16);
        lcd_set_row(1, 2, LCD_MODE_SMALL, false, "LCD1 OK - READY ", 16);
        lcd_set_row(1, 3, LCD_MODE_SMALL, true,  "INVERTED LINE 3 ", 16);
        fpga_op_leds = STATE_FPGA_MASK; // Turn on all 4 SPI status LEDs
    }

    if (!key_available())
    {
        return;
    }

    // Pop the key here (the ISR is the other consumer, so mask it briefly)
    INTCONbits.GIE = 0;
    uint8_t k = key_buf[key_tail];
    key_tail = (uint8_t)((key_tail + 1) & (KEY_BUF_SIZE - 1));
    INTCONbits.GIE = 1;

    // Display its hex/ASCII code
    char buf[17] = "KEY: 0x00 ( )   ";
    const char hex[] = "0123456789ABCDEF";
    buf[7]  = hex[(k >> 4) & 0x0F];
    buf[8]  = hex[k & 0x0F];
    buf[11] = (k >= 0x20 && k <= 0x7E) ? (char)k : '?';
    lcd_set_row(0, 5, LCD_MODE_SMALL, false, buf, 16);

    // The VU meters, direction LEDs and error LEDs are all stepped by slow_tick_task()
}
#endif

// =====================================================================================
// SPI link diagnostics
// =====================================================================================
#if SPI_DIAG
static uint16_t timer1_read(void);

static void diag_number(char *dst, uint16_t val)
{
    for (uint8_t i = 5; i != 0; i--)
    {
        dst[i - 1] = (char)('0' + (uint8_t)(val % 10U));
        val /= 10U;
    }
}

static void diag_pin(uint8_t slot, const char *name, uint8_t mask, uint8_t high, uint8_t low)
{
    char buf[16];
    const char *state = !(high & mask) ? "STUCK LOW" : !(low & mask) ? "STUCK HI " : "TOGGLING ";

    for (uint8_t i = 0; i < 7; i++)
    {
        buf[i] = name[i];
    }
    for (uint8_t i = 0; i < 9; i++)
    {
        buf[7 + i] = state[i];
    }
    lcd_set_row(0, slot, LCD_MODE_SMALL, false, buf, 16);
}

// Shows on LCD 1:
//   PIN           First three bytes of a frame, decoded from samples of the pins (every
//                 ~2 us) with the polarity settings, without MSSP1
//   SPI           The last frame received with MSSP1, except LCD text. Both should be
//                 02 or 03 and two bytes, or sometimes 06 and one.
//   PULSE         Longest data pulse on the DIN pin in ~2 ms, in us, and after how many
//                 clocks of its frame it started (-- = between frames). A command 02 gives
//                 10 us after 6 clocks, 03 gives 20 us after 6. Delayed data has the same
//                 width but starts later; much shorter pulses are disturbances.
//   LED/BAD       Status LED frames, and frames with an unknown command, since the start
//   LCD           LCD frames since the start
//   TXT           The last LCD text: command and the first characters
// Sampling the pins keeps interrupts off for ~2 ms, which can cut a frame and count it as BAD.
// It stops after DIAG_SAMPLES seconds: PIN and PULSE then keep their last values, and BAD
// only counts real errors.
#define DIAG_SAMPLES 10
static uint8_t diag_buf[4][256];

static void diag_sample(void)
{
    INTCONbits.GIE = 0;
    for (uint8_t bank = 0; bank < 4; bank++)
    {
        uint8_t *p = diag_buf[bank];
        uint8_t  i = 0;
        do
        {
            *p++ = PORTC;
        } while (++i != 0);
    }
    INTCONbits.GIE = 1;
}

static void diag_capture(void)
{
    static uint8_t samples = 0;
    char pulse_row[] = "PULSE   0us @-- ";
    uint8_t  width = 0;         // Current data pulse, in samples
    uint8_t  width_max = 0;
    uint8_t  frame_clks = 0;    // Clocks since the last CS falling edge
    uint8_t  start_clks = 0;    // At the start of the current pulse; 0xFF = CS high
    uint8_t  max_clks = 0xFF;
    uint16_t us;
    char led_row[]  = "LED/BAD         ";
    char lcd_row[]  = "LCD       00000 ";
    char data_row[] = "PIN             ";
    uint16_t clks = 0;
    uint8_t  shift = 0;
    uint8_t  prev;
    uint8_t  state = 0;     // 0 = before the frame, 1 = in it, 2 = after it
    uint8_t  invert = (uint8_t)((SPI_CS_INVERTED ? 0x04 : 0) | (SPI_CLK_INVERTED ? 0x08 : 0) |
                                (SPI_DIN_INVERTED ? 0x20 : 0));

    if (samples < DIAG_SAMPLES)
    {
        samples++;
        diag_sample();
    }
    prev = diag_buf[0][0] ^ invert;
    for (uint8_t bank = 0; bank < 4; bank++)
    {
        uint8_t i = 0;
        do
        {
            uint8_t s = diag_buf[bank][i];

            s ^= invert;

            if (!(s & 0x04) && (prev & 0x04))
            {
                frame_clks = 0;
            }
            else if ((s & 0x08) && !(prev & 0x08))
            {
                frame_clks++;
            }
            if (s & 0x20)
            {
                if (width == 0)
                {
                    start_clks = (s & 0x04) ? 0xFF : frame_clks;
                }
                if (width != 0xFF)
                {
                    width++;
                }
                if (width > width_max)
                {
                    width_max = width;
                    max_clks  = start_clks;
                }
            }
            else
            {
                width = 0;
            }

            if (state == 0 && !(s & 0x04) && (prev & 0x04))
            {
                state = 1;
            }
            else if (state == 1 && (s & 0x04))
            {
                state = 2;
            }
            if (state == 1 && (s & 0x08) && !(prev & 0x08))
            {
                shift = (uint8_t)((shift << 1) | ((s & 0x20) ? 1 : 0));
                clks++;
                if ((clks & 0x07) == 0 && clks <= 24)
                {
                    uint8_t pos = (uint8_t)(4 + 3 * ((uint8_t)(clks >> 3) - 1));
                    data_row[pos]     = hex_digits[shift >> 4];
                    data_row[pos + 1] = hex_digits[shift & 0x0F];
                }
            }
            prev = s;
        } while (++i != 0);
    }

    us = (uint16_t)(((uint16_t)width_max * 15U) >> 3);  // 15 instructions of 125 ns per sample
    pulse_row[6] = (char)('0' + (uint8_t)(us / 100U));
    pulse_row[7] = (char)('0' + (uint8_t)((us / 10U) % 10U));
    pulse_row[8] = (char)('0' + (uint8_t)(us % 10U));
    pulse_row[9]  = 'u';
    pulse_row[10] = 's';
    if (max_clks != 0xFF)
    {
        pulse_row[13] = (char)('0' + max_clks / 10U);
        pulse_row[14] = (char)('0' + max_clks % 10U);
    }
    diag_number(&led_row[8], diag_led_cnt);
    led_row[13] = (diag_bad_cnt != 0) ? '!' : ' ';
    led_row[14] = hex_digits[(diag_bad_cnt >> 4) & 0x0F];
    led_row[15] = hex_digits[diag_bad_cnt & 0x0F];
    diag_number(&lcd_row[10], diag_lcd_cnt);

    lcd_set_row(1, 0, LCD_MODE_SMALL, false, data_row, 16);
    lcd_set_row(1, 1, LCD_MODE_SMALL, false, diag_spi_row, 16);
    lcd_set_row(1, 2, LCD_MODE_SMALL, false, pulse_row, 16);
    lcd_set_row(1, 3, LCD_MODE_SMALL, false, led_row, 16);
    lcd_set_row(1, 4, LCD_MODE_SMALL, false, lcd_row, 16);
    lcd_set_row(1, 5, LCD_MODE_SMALL, false, diag_lcd_row, 16);
}

// Called on every main loop pass. Once per second it shows, for the last second:
//   LCD 0: CS falling edges, bytes received, and the levels seen on the CS, CLK and DIN
//          pins (with their pin numbers on U3)
//   LCD 1: the frames, see diag_capture
static void spi_diag_task(bool tick)
{
    static uint8_t high = 0;
    static uint8_t low = 0;
    static uint8_t ticks = 0;
    char cs_row[]   = "CS/s      00000 ";
    char byte_row[] = "BYTES/s   00000 ";
    uint16_t cs_cnt;
    uint16_t byte_cnt;
    uint8_t port;

    for (uint8_t i = 0; i < 4; i++)
    {
        port = PORTC;
        high |= port;
        low  |= (uint8_t)~port;
    }

    if (!tick || ++ticks < 200) // 200 * 5 ms
    {
        return;
    }
    ticks = 0;

    INTCONbits.GIE = 0;
    cs_cnt        = diag_cs_cnt;
    byte_cnt      = diag_byte_cnt;
    diag_cs_cnt   = 0;
    diag_byte_cnt = 0;
    INTCONbits.GIE = 1;

    lcd_set_row(0, 0, LCD_MODE_SMALL, true, "SPI PINS        ", 16);
    diag_number(&cs_row[10], cs_cnt);
    lcd_set_row(0, 1, LCD_MODE_SMALL, false, cs_row, 16);
    diag_number(&byte_row[10], byte_cnt);
    lcd_set_row(0, 2, LCD_MODE_SMALL, false, byte_row, 16);
    diag_pin(3, "CS  36 ", 0x04, high, low);
    diag_pin(4, "CLK 37 ", 0x08, high, low);
    diag_pin(5, "DIN 43 ", 0x20, high, low);
    high = 0;
    low  = 0;

    diag_capture();
}
#endif

// =====================================================================================
// Initialization
// =====================================================================================

static void ks0108_init_both(void)
{
    for (uint8_t id = 0; id < 2; id++)
    {
        lcd_wait_busy();
        lcd_write(id, 0x03, 0x3F); // Display ON on both CS1 & CS2
        lcd_wait_busy();
        lcd_write(id, 0x03, 0xC0); // Display Start Line = 0
        lcd_clear(id);             // Clear all 8 pages on first main() pass
    }
}

static void hardware_init(void)
{
    ANSELA = 0x00;
    ANSELB = 0x00;
    ANSELC = 0x00;
    ANSELD = 0x00;
    ANSELE = 0x00;

    // PORTA: RA0-RA2 (A0-A2), RA3 (unused, output low),
    //        RA4 (WR = 0: 138 disabled), RA5-RA7 (LCD_DI, CS1 = 0, CS2 = 0: LCD controllers deselected)
    LATA  = 0x00;
    TRISA = 0x00;

    // PORTD: RD0-RD7 shared data bus
    LATD  = 0x00;
    TRISD = 0x00;

    // PORTE: RE0 keypad col 4 (input w/ pull-up), RE1 (LCD0_E=0), RE2 (LCD1_E=0)
    LATE  = 0x00;
    TRISE = 0x01;
    WPUE  = 0x01;

    // PORTB:
    //   RB0-RB3 = keypad rows (outputs, idle HIGH)
    //   RB4     = LATCH_OE_N (output, starts HIGH = outputs disabled)
    //   RB5     = LCD_RST_N  (output, starts LOW  = LCDs held in reset)
    //   RB6-RB7 = ICSP inputs (weak pull-ups enabled)
    LATB  = 0x1F;
    TRISB = 0xC0;
    WPUB  = 0xC0;

    // PORTC: RC2=CS (in), RC3=SCK (in), RC4=MISO (out), RC5=MOSI (in)
    //        RC0, RC1, RC6, RC7 = keypad cols 0..3 (inputs w/ pull-ups)
    // MISO starts at "no attention", so the FPGA sees it rise at the end of the initialization
    LATC  = (SPI_ONE_WAY || SPI_DOUT_INVERTED) ? 0x10 : 0x00;
    TRISC = 0xEF;
    WPUC  = 0xC3;

    // Clear all LED latches at boot
    for (uint8_t i = 0; i < LED_LATCH_COUNT; i++)
    {
        latch_write(i, 0x00);
    }

    // Hold LCDs in reset for 5 ms, then release LCD_RST_N and enable 74HCT574 outputs
    __delay_ms(5);
    LCD_RST_N_LAT  = 1;
    LATCH_OE_N_LAT = 0;

    // The NT7108 ignores instructions until its internal reset finishes. Without R/W the
    // RESET status bit cannot be polled and the datasheet gives no duration: wait 10 ms.
    __delay_ms(10);

    // PPS setup for MSSP1 SPI client (interrupts are still off here)
    PPSLOCK = 0x55;
    PPSLOCK = 0xAA;
    PPSLOCKbits.PPSLOCKED = 0;
    SSP1CLKPPS = 0x13; // RC3 -> SCK1
    SSP1DATPPS = 0x15; // RC5 -> SDI1 (MOSI)
    SSP1SSPPS  = 0x12; // RC2 -> SS1 (CS)
    RC4PPS     = SPI_ONE_WAY ? 0x00 : 0x15; // LATC4 or SDO1 (MISO) -> RC4
    PPSLOCK = 0x55;
    PPSLOCK = 0xAA;
    PPSLOCKbits.PPSLOCKED = 1;

    // MSSP1: SPI Mode 0 client with SS enabled (SSPEN starts 0)
    SSP1STAT = 0x40;
    // The SS input of MSSP1 is active low. With an inverted CS it is not used (mode 5); the
    // ISR enables MSSP1 only during a frame, which also resets its bit counter.
    SSP1CON1 = (SPI_CS_INVERTED ? 0x05 : 0x04) | (SPI_CLK_INVERTED ? 0x10 : 0x00); // CKP

    // Timer2: 16.0 us period (62.5 kHz tick for the LED PWM, polled in main)
    T2CLKCON = 0x01; // Fosc/4 = 8 MHz
    T2CON    = 0x80; // TMR2 ON, Prescaler 1:1, Postscaler 1:1
    T2PR     = 127;  // 128 * 125 ns = 16.0 us
    PIR4bits.TMR2IF = 0;
    PIE4bits.TMR2IE = 0;

    // Timer1: free-running 1 us timebase for the 5 ms tick. Timer2 overflows are polled and
    // get lost whenever a main-loop pass takes longer than 16 us, so they can't keep time.
    T1CLK = 0x01;    // Fosc/4 = 8 MHz
    T1GCON = 0x00;   // No gate
    T1CON = 0x33;    // Prescaler 1:8 (1 MHz), RD16 (TMR1H buffered on TMR1L read), ON

    ks0108_init_both();
    config_load_from_eeprom();
    MISO_LAT = MISO_IDLE_LEVEL;

    // IOC on RC2 (CS) both edges; enable interrupts last
    IOCCPbits.IOCCP2 = 1;
    IOCCNbits.IOCCN2 = 1;
    IOCCFbits.IOCCF2 = 0;
    PIE0bits.IOCIE = 1;
    INTCONbits.PEIE = 1;
    INTCONbits.GIE = 1;
}

// =====================================================================================
// Main loop
// =====================================================================================
#define SLOW_TICK_US 5000U

// Timer1 count in us (RD16: reading TMR1L latches TMR1H, so the two bytes match)
static uint16_t timer1_read(void)
{
    uint8_t lo = TMR1L;
    uint8_t hi = TMR1H;
    return (uint16_t)(((uint16_t)hi << 8) | lo);
}

void main(void)
{
    spi_frame_t frame;

    hardware_init();

    uint16_t slow_tick_last = timer1_read();

    while (1)
    {
        // Poll Timer2 every 16.0 us (62.5 kHz, LED PWM)
        if (PIR4bits.TMR2IF)
        {
            PIR4bits.TMR2IF = 0;
            pwm_led_update_task();
            lcd_tx_tick();
        }

        // 5 ms tick from Timer1. After a long pass (e.g. composing an LCD page) it catches
        // up by one tick per pass; if far behind (>= 4 ticks) it resynchronizes instead.
        uint16_t elapsed = (uint16_t)(timer1_read() - slow_tick_last);
#if SPI_DIAG
        spi_diag_task(elapsed >= SLOW_TICK_US);
#endif
        if (elapsed >= SLOW_TICK_US)
        {
            if (elapsed >= 4 * SLOW_TICK_US)
            {
                slow_tick_last = (uint16_t)(slow_tick_last + elapsed);
            }
            else
            {
                slow_tick_last = (uint16_t)(slow_tick_last + SLOW_TICK_US);
            }
            slow_tick_task();
        }

        // Apply everything the FPGA has written
        while (spi_frame_pop(&frame))
        {
            spi_frame_process(&frame);
        }

#if STANDALONE_TEST
        run_standalone_test_step();
#endif
        lcd_render_dirty_task();
        config_flush_task();
    }
}
