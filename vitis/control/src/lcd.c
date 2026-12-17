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
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SPI_LCD_START       0x8000
#define SPI_LCD_LAST        0x0100
#define SPI_LCD_BUSY        0x8000
#define SPI_LCD_KEY         0x4000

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

    if ((SpiLcdStatus() & SPI_LCD_KEY) == 0)
        return 0;

    PicRead(PIC_KEY_CODE, &key, 1);
    return key;
}

/*
 * PIC EEPROM: 64 DWORDs (0..31 channel 0, 32..63 channel 1), little endian.
 * Writes are queued by the PIC and programmed in the background, so a read
 * issued right after a write can still return the old value for ~1 ms.
 */
void LcdEepromWrite(int index, uint32_t val)
{
    uint8_t data[4];

    if (index < 0 || index > 63)
        return;

    data[0] = (uint8_t)val;
    data[1] = (uint8_t)(val >> 8);
    data[2] = (uint8_t)(val >> 16);
    data[3] = (uint8_t)(val >> 24);
    PicWrite(PIC_EEPROM + index, data, 4);
}

uint32_t LcdEepromRead(int index)
{
    uint8_t data[4];

    if (index < 0 || index > 63)
        return 0;

    PicRead(PIC_EEPROM + index, data, 4);
    return data[0] | (data[1] << 8) | (data[2] << 16) | ((uint32_t)data[3] << 24);
}
