/*
 * Delay PCB: see simdir.h.
 */
#include "xil_io.h"
#include "xgpio_l.h"
#include "xparameters.h"
#include <math.h>
#include <stdint.h>
#include "simdir.h"

#define PI              3.1415926535897932384626433832795028841971693993751
#define SPEED_OF_LIGHT  299792458.0 // m/s

#define MAX_DELAY       9.35        // ns, measured with all bits set

#define SIM_START       0x80000000
#define SIM_BUSY        0x80000000

static void Write(const uint8_t code[3])
{
    uint32_t data = code[0] | (code[1] << 8) | ((uint32_t)code[2] << 16);

    while (XGpio_ReadReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA2_OFFSET) & SIM_BUSY)
        ;

    XGpio_WriteReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA_OFFSET, data | SIM_START);
    XGpio_WriteReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA_OFFSET, data);
}

bool SimDirSet(double compass_deg, double antenna_dist)
{
    // Direction of the antennas from the centre: north, south-east and south-west
    static const double antenna_deg[3] = { 0.0, 120.0, 240.0 };
    double radius = antenna_dist / sqrt(3.0);
    double dist[3];
    double min;
    uint8_t code[3];
    int i;

    // The longest delay is for a signal along the line between two antennas
    if (antenna_dist * 1.0e9 / SPEED_OF_LIGHT > MAX_DELAY)
        return false;

    for (i = 0; i < 3; i++)
        dist[i] = -radius * cos((compass_deg - antenna_deg[i]) * PI / 180.0);

    // No delay for the antenna that is closest to the source
    min = fmin(dist[0], fmin(dist[1], dist[2]));

    for (i = 0; i < 3; i++)
        code[i] = (uint8_t)((dist[i] - min) * 1.0e9 / SPEED_OF_LIGHT / MAX_DELAY * 255.0 + 0.5);

    Write(code);
    return true;
}

void SimDirOff(void)
{
    static const uint8_t code[3] = { 0, 0, 0 };

    Write(code);
}
