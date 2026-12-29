#include "xil_io.h"
#include "xgpio_l.h"
#include "xparameters.h"
#include "sleep.h"
#include <stdbool.h>
#include <stdio.h>
#include "src/panel.h"
#include "src/settings.h"

bool ConfigAdc();
bool StartAdc();

void TestGain(uint16_t val);

void WriteGain(int band, int address, uint8_t val)
{
    int data = 0;

    data |= val;
    data |= address << 8;
    data |= band << 13;

    while ((XGpio_ReadReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA2_OFFSET) & 0x8000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data | 0x8000);
    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data);
}

uint8_t ReadGain(int band, int device, int address)
{
    uint32_t reg;
    int data = 0x4000;

    data |= address << 8;
    data |= device << 11;
    data |= band << 13;

    while ((XGpio_ReadReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA2_OFFSET) & 0x8000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data | 0x8000);
    XGpio_WriteReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA_OFFSET, data);

    do
    {
        reg = XGpio_ReadReg(XPAR_AXI_RF_GAIN_BASEADDR, XGPIO_DATA2_OFFSET);
    } while ((reg & 0x8000) != 0);

    return (char)(reg & 0xFF);
}

void SetGain(int band, int val)
{
    uint8_t dval;

    if (val < -6)
        val = -6;

    if (val > 26)
        val = 26;

    dval = 26 - (uint8_t)val;

    WriteGain(band, 2, dval);
}

int GetGain(int band, int device)
{
    uint8_t dval;
    int val;

    if (device < 0 || device > 2)
        return -999; // Invalid device (3 is NOP)

    dval = ReadGain(band, device, 2);

    val = 26 - (int)dval;

    return val;
}

/* The LEDs on the ZCU208 show the state. Call this every ms.
     One LED moves          All is well
     Two halves in turn     The front panel does not answer
     All blink              The ADC does not work, with or without the front panel */
static void UpdateLeds(bool adc_ok, bool panel_ok)
{
    static int ticks = 0;
    static int step = 0;
    volatile uint32_t *port = (volatile uint32_t *)XPAR_GPIO_LED_BASEADDR;

    if (++ticks < 100)
        return;
    ticks = 0;
    step = (step + 1) % 40;     // Whole periods of all patterns

    if (!adc_ok)
        *port = (step / 5) & 1 ? 0xFF : 0x00;
    else if (!panel_ok)
        *port = (step / 5) & 1 ? 0xF0 : 0x0F;
    else
        *port = 1u << (step % 8);
}

/*****************************************************************************/
/**
* Sets up the ADC and then runs the front panel: monitor, menus with the settings, and
* start and stop of the ADC, which is off until it is started from a menu.
*
******************************************************************************/
int main(void)
{
    const char *error = NULL;

    if (!ConfigAdc())
        error = "Clock setup";
    else
    {
        sleep(2);

        if (!StartAdc())
            error = "Converter start";
    }

    if (error)
        PanelAdcFailed(error);
    else
        PanelInit();        // Loads the settings, also the gain

    // Don't use the R5 timer directly: usleep and lcdqueue.c need it running
    while (1)
    {
        PanelUpdate();
        UpdateLeds(error == NULL, PanelWorking());
        usleep(1000);
    }
}
