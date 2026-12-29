/*
 * Front panel PIC (pic/debug.c) access through the spi_lcd module:
 * LCD text, EEPROM configuration DWORDs and keypad.
 *
 * spi_lcd transfers one byte per start strobe; this file builds the PIC
 * protocol frames: [cmd] [data...], cmd bit 7 = read.
 * All calls busy-wait: about 0.1 ms per byte, ~1.8 ms for a 16-character row,
 * plus however long the FIFO traffic from the 500 MHz side (which has priority
 * between frames) keeps the bus.
 */
#include "xil_io.h"
#include "xgpio_l.h"
#include "xparameters.h"
#include "sleep.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SPI_LCD_START       0x8000
#define SPI_LCD_LAST        0x0100
#define SPI_LCD_BUSY        0x8000
#define SPI_LCD_ACK         0x4000  // axi_in: clear the PIC-reset event
#define SPI_LCD_ATTN        0x4000  // axi_out: key may be queued
#define SPI_LCD_PIC_RESET   0x2000  // axi_out: resend LCD text (PIC or FPGA restart)

#define PIC_CMD_READ        0x80
#define PIC_KEY_CODE        0x00
#define PIC_DEVICE_ID       0x01
#define PIC_LCD_CLEAR       0x07
#define PIC_LCD_SMALL       0x10    // + 0x10 * lcd + 0x08 if inverted + row (0..5)
#define PIC_LCD_LARGE       0x30    // + 0x08 * lcd + row (0..2)
#define PIC_EEPROM          0x40    // + index (0..63)

#define PIC_DEVICE_ID_MAGIC 0xA5

static uint32_t SpiLcdStatus(void)
{
    return XGpio_ReadReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA2_OFFSET);
}

static uint8_t SpiLcdXfer(uint8_t tx, bool last)
{
    uint32_t data = tx | (last ? SPI_LCD_LAST : 0);

    while (SpiLcdStatus() & SPI_LCD_BUSY)
        ;

    XGpio_WriteReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA_OFFSET, data | SPI_LCD_START);
    XGpio_WriteReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA_OFFSET, data);

    while (SpiLcdStatus() & SPI_LCD_BUSY)
        ;

    return (uint8_t)SpiLcdStatus();
}

static void PicWrite(uint8_t cmd, const uint8_t *data, int len)
{
    int i;

    SpiLcdXfer(cmd, false);
    for (i = 0; i < len; i++)
        SpiLcdXfer(data[i], i == len - 1);
}

static void PicRead(uint8_t cmd, uint8_t *data, int len)
{
    int i;

    SpiLcdXfer(cmd | PIC_CMD_READ, false);
    for (i = 0; i < len; i++)
        data[i] = SpiLcdXfer(0, i == len - 1);
}

/* True if the PIC answers with its device ID */
bool LcdPresent(void)
{
    uint8_t id;

    PicRead(PIC_DEVICE_ID, &id, 1);
    return id == PIC_DEVICE_ID_MAGIC;
}

/* Small font row: lcd 0..1, row 0..5, up to 16 characters (rest of row is blanked) */
void LcdWriteSmall(int lcd, int row, bool inverted, const char *text)
{
    int len = strlen(text);

    if (lcd < 0 || lcd > 1 || row < 0 || row > 5)
        return;
    if (len > 16)
        len = 16;
    if (len == 0)
    {
        text = " ";
        len = 1;
    }

    PicWrite(PIC_LCD_SMALL + 0x10 * lcd + (inverted ? 0x08 : 0) + row, (const uint8_t *)text, len);
}

/* Large font row: lcd 0..1, row 0..2 (uses small rows 2*row and 2*row+1), up to 8 characters */
void LcdWriteLarge(int lcd, int row, const char *text)
{
    int len = strlen(text);

    if (lcd < 0 || lcd > 1 || row < 0 || row > 2)
        return;
    if (len > 8)
        len = 8;
    if (len == 0)
    {
        text = " ";
        len = 1;
    }

    PicWrite(PIC_LCD_LARGE + 0x08 * lcd + row, (const uint8_t *)text, len);
}

/* Clear LCD 0 and/or LCD 1 */
void LcdClear(bool lcd0, bool lcd1)
{
    uint8_t mask = (lcd0 ? 0x01 : 0) | (lcd1 ? 0x02 : 0);

    PicWrite(PIC_LCD_CLEAR, &mask, 1);
}

/* Returns the next key code, or 0 if no key is queued */
uint8_t LcdGetKey(void)
{
    uint8_t key;

    while (SpiLcdStatus() & SPI_LCD_BUSY)
        ;

    if ((SpiLcdStatus() & SPI_LCD_ATTN) == 0)
        return 0;

    PicRead(PIC_KEY_CODE, &key, 1);
    return key;
}

/*
 * True once after each PIC (re)start, including power-up, and after each reset
 * of the spi_lcd module: resend all LCD text. The FPGA resends the status LEDs.
 */
bool LcdPicRestarted(void)
{
    if ((SpiLcdStatus() & SPI_LCD_PIC_RESET) == 0)
        return false;

    XGpio_WriteReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA_OFFSET, SPI_LCD_ACK);
    XGpio_WriteReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA_OFFSET, 0);
    return true;
}

/*
 * PIC EEPROM: 64 DWORDs (0..31 channel 0, 32..63 channel 1), little endian.
 * The link is not fail-safe, so EEPROM frames carry a CRC-8 (poly 0x07,
 * init 0xFF, MSB first, no final XOR) over the address byte (0x40 + index,
 * read bit cleared) and the 4 data bytes; e.g. index 0, data 01 02 03 04 -> 0x12.
 * The PIC ignores writes with a bad CRC or length, and reads return the CRC.
 */
#define EEPROM_RETRIES      3
#define EEPROM_SETTLE_US    5000    // PIC applies writes from its main loop

static uint8_t EepromCrc(int index, const uint8_t *data)
{
    uint8_t crc = 0xFF;
    uint8_t b = PIC_EEPROM + index;
    int n = 0;
    int i;

    for (;;)
    {
        crc ^= b;
        for (i = 0; i < 8; i++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
        if (n == 4)
            return crc;
        b = data[n++];
    }
}

/* For tests: one EEPROM read without retries; false if the CRC is wrong */
bool LcdLinkOk(int index)
{
    uint8_t data[5];

    PicRead(PIC_EEPROM + index, data, 5);
    return EepromCrc(index, data) == data[4];
}

/* Reads one DWORD; false if no reply with a valid CRC after the retries */
bool LcdEepromRead(int index, uint32_t *val)
{
    uint8_t data[5];
    int tries;

    if (index < 0 || index > 63)
        return false;

    for (tries = 0; tries < EEPROM_RETRIES; tries++)
    {
        PicRead(PIC_EEPROM + index, data, 5);
        if (EepromCrc(index, data) == data[4])
        {
            *val = data[0] | (data[1] << 8) | (data[2] << 16) | ((uint32_t)data[3] << 24);
            return true;
        }
    }
    return false;
}

/*
 * Writes one DWORD and reads it back; false if it could not be verified.
 * Blocks for ~5 ms per attempt. The PIC programs the EEPROM in the background
 * (~4 ms per changed byte), but reads return the new value at once.
 */
bool LcdEepromWrite(int index, uint32_t val)
{
    uint8_t data[5];
    uint32_t check;
    int tries;

    if (index < 0 || index > 63)
        return false;

    data[0] = (uint8_t)val;
    data[1] = (uint8_t)(val >> 8);
    data[2] = (uint8_t)(val >> 16);
    data[3] = (uint8_t)(val >> 24);
    data[4] = EepromCrc(index, data);

    for (tries = 0; tries < EEPROM_RETRIES; tries++)
    {
        PicWrite(PIC_EEPROM + index, data, 5);
        usleep(EEPROM_SETTLE_US);
        if (LcdEepromRead(index, &check) && check == val)
            return true;
    }
    return false;
}
