#include "xil_io.h"
#include "xgpio_l.h"

#include "xparameters.h"
#include "xtmrctr.h"
#include "sleep.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "math.h"
#include "memory.h"


#define PI              3.1415926535897932384626433832795028841971693993751
#define DEG2RAD         (PI / 180.0)
#define RAD2DEG         (180.0 / PI)
#define SPEED_OF_LIGHT  299792458.0 // m/s
#define LOW_DIST        2.0 // m
#define HIGH_DIST       0.5 // m
#define FS              4000.0

// Simulator delay line: 8 binary-weighted bits per channel
#define SIM_MAX_DELAY   9.35 // ns, measured with all bits set
#define SIM_DELAY_STEP  (SIM_MAX_DELAY / 255.0) // ns, about 0.035

#define CMD_LOAD		1
#define CMD_START_ADC	2
#define CMD_START_SIM	3
#define CMD_STOP		4

struct bram_control_t
{
	uint32_t cmd;
	uint32_t status;
	int16_t sample_arr[4092];
};


static int16_t sample_arr[4092];

void LoadSamples(volatile struct bram_control_t *control, char channel, uint16_t *arr, int size)
{
	int i;
	char counter = control->status & 0xFF;
	
	for (i = 0;  i < size; i++)
		control->sample_arr[i] = arr[i];
	
	control->cmd = CMD_LOAD | (channel << 8) | (size << 16);
	
	while ((control->status & 0xFF) == counter)
		;
	
	control->cmd = 0;
}

int GenerateMorlet(double f, double periods, int16_t amp, double mdiff)
{
    int p;
    int size;
    double dval;
    double rho;
    double mult;
    double gaus;
    double incr;
    double i, r;
    double diff;

    // Extra path length in samples, positive arrives later
    diff = 1000000.0 * FS / SPEED_OF_LIGHT * mdiff;

    incr = 2.0 * PI * f / FS;

    dval = periods * FS / f;
    size = (int)(dval + 0.5);
    if ((size % 2) == 0)
        size++;

    size = size / 2;

    rho = periods / incr;
    mult = -0.5 / rho / rho;

    for (p = 0; p <= size; p++)
    {
        dval = (double)p - diff;
        gaus = exp(mult * dval * dval);
        r = gaus * cos(dval * incr);
        sample_arr[size+p] = (int16_t)(r * amp);

        dval = -(double)p - diff;
        gaus = exp(mult * dval * dval);
        r = gaus * cos(dval * incr);
        sample_arr[size-p] = (int16_t)(r * amp);
    }
	return 2 * size + 1;
}

int GenerateCos(double f, double periods, int16_t amp, double mdiff)
{
    int p;
    int size;
    double dval;
    double incr;
    double r;
    double diff;

    // Extra path length in samples, positive arrives later
    diff = 1000000.0 * FS / SPEED_OF_LIGHT * mdiff;

    incr = 2.0 * PI * f / FS;

    dval = periods * FS / f;
    size = (int)(dval + 0.5);

    for (p = 0; p < size; p++)
    {
        dval = (double)p - diff;
        r = cos(dval * incr);
        sample_arr[p] = (int16_t)(r * amp);
    }
	return size;
}

int GenerateZero(double f, double periods)
{
    int p;
    int size;
    double dval;

    dval = periods * FS / f;
    size = (int)(dval + 0.5);

    for (p = 0; p < size; p++)
        sample_arr[p] = 0;

	return size;
}

/* Relative path length in m to the N, E and W antennas, for a signal coming
   from the given compass direction. The antennas form an equilateral triangle
   with side antenna_dist. The antenna closest to the source gets the lowest
   value, and the average is zero. */
void CalcDist(double compass_deg, double antenna_dist, double dist[3])
{
    double angle_rad = compass_deg * DEG2RAD;
    double xc = sin(angle_rad);
    double yc = cos(angle_rad);
    double xp[3];
    double yp[3];
    int i;
    double val;
    double avg;

    xp[0] = 0.0;
    yp[0] = antenna_dist / sqrt(3.0);
    
    xp[1] = 0.5 * antenna_dist;
    yp[1] = -0.5 * yp[0];
    
    xp[2] = -xp[1];
    yp[2] =  yp[1];

    avg = 0.0;
    for (i = 0; i < 3; i++)
    {
        val = -(xc * xp[i] + yc * yp[i]);
        avg += val;
        dist[i] = val;
    }
    
    avg = avg / 3.0;

    for (i = 0; i < 3; i++)
        dist[i] -= avg;    
}

void CalcLowDist(double compass_deg, double dist[3])
{
    CalcDist(compass_deg, LOW_DIST, dist);
}

void CalcHighDist(double compass_deg, double dist[3])
{
    CalcDist(compass_deg, HIGH_DIST, dist);
}

void LoadLowZero(double f, double periods)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
    int size;
    
	size = GenerateZero(f, periods);
	LoadSamples(control, 0, sample_arr, size);
	LoadSamples(control, 1, sample_arr, size);
	LoadSamples(control, 2, sample_arr, size);
}

void LoadHighZero(double f, double periods)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
    int size;
    
	size = GenerateZero(f, periods);
	LoadSamples(control, 4, sample_arr, size);
	LoadSamples(control, 5, sample_arr, size);
	LoadSamples(control, 6, sample_arr, size);
}

void LoadLowMorlet(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcLowDist(angle, dist);

    size = GenerateMorlet(f, periods, amp, dist[0]);
	LoadSamples(control, 0, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[1]);
	LoadSamples(control, 1, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[2]);
	LoadSamples(control, 2, sample_arr, size);
}

void LoadHighMorlet(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcHighDist(angle, dist);

    size = GenerateMorlet(f, periods, amp, dist[0]);
	LoadSamples(control, 4, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[1]);
	LoadSamples(control, 5, sample_arr, size);

    size = GenerateMorlet(f, periods, amp, dist[2]);
	LoadSamples(control, 6, sample_arr, size);
}

void LoadLowCos(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcLowDist(angle, dist);

    size = GenerateCos(f, periods, amp, dist[0]);
    LoadSamples(control, 0, sample_arr, size);

    size = GenerateCos(f, periods, amp, dist[1]);
	LoadSamples(control, 1, sample_arr, size);

    size = GenerateCos(f, periods, amp, dist[2]);
	LoadSamples(control, 2, sample_arr, size);
}

void LoadHighCos(double f, double periods, int16_t amp, double angle)
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;
	int size;
    double dist[3];
    
    CalcHighDist(angle, dist);

    size = GenerateCos(f, periods, amp, dist[0]);
	LoadSamples(control, 4, sample_arr, size);

    size = GenerateCos(f, periods, amp, dist[1]);
	LoadSamples(control, 5, sample_arr, size);
    
    size = GenerateCos(f, periods, amp, dist[2]);
	LoadSamples(control, 6, sample_arr, size);
}

void StartSim()
{
	volatile struct bram_control_t *control = (volatile struct bram_control_t *)XPAR_AXI_BRAM_CTRL_0_BASEADDR;

	control->cmd = CMD_START_SIM;
	control->cmd = 0;
}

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

/* Convert a delay in ns to the nearest delay line setting */
static uint8_t SimDelayToCode(double ns)
{
    if (ns <= 0.0)
        return 0;

    if (ns >= SIM_MAX_DELAY)
        return 255;

    return (uint8_t)(ns / SIM_DELAY_STEP + 0.5);
}

void WriteSim(uint8_t n, uint8_t e, uint8_t w)
{
    int data = 0;

    data |= n;
    data |= e << 8;
    data |= w << 16;

    while ((XGpio_ReadReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA2_OFFSET) & 0x80000000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA_OFFSET, data | 0x80000000);
    XGpio_WriteReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA_OFFSET, data);

    while ((XGpio_ReadReg(XPAR_AXI_SIM_DIR_BASEADDR, XGPIO_DATA2_OFFSET) & 0x80000000) != 0)
        ;
}

/* Set the delay of each channel in ns, 0 to SIM_MAX_DELAY */
void SetSim(double n, double e, double w)
{
    WriteSim(SimDelayToCode(n), SimDelayToCode(e), SimDelayToCode(w));
}

/* Set the delays for a signal coming from the given compass direction, with
   antenna_dist m between the antennas. The antenna closest to the source gets
   zero delay. antenna_dist can be at most 2.8 m, or the delays will saturate. */
void SetSimAngle(double compass_deg, double antenna_dist)
{
    double dist[3];
    double ns[3];
    double min;
    int i;

    CalcDist(compass_deg, antenna_dist, dist);

    min = dist[0];
    for (i = 1; i < 3; i++)
        if (dist[i] < min)
            min = dist[i];

    for (i = 0; i < 3; i++)
        ns[i] = (dist[i] - min) * 1.0e9 / SPEED_OF_LIGHT;

    SetSim(ns[0], ns[1], ns[2]);
}

void WriteLcd(uint8_t address, uint8_t val)
{
    int data = 0;

    data |= val;
    data |= address << 8;

    while ((XGpio_ReadReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA2_OFFSET) & 0x8000) != 0)
        ;

    XGpio_WriteReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA_OFFSET, data | 0x8000);
    XGpio_WriteReg(XPAR_AXI_LCD_BASEADDR, XGPIO_DATA_OFFSET, data);
}

int main()
{
    int i;
    double a;
    int val;

    for (;;)
    {
        for (i = 0; i < 36; i++)
        {
            SetSimAngle((double)i * 10.0, LOW_DIST);
            sleep(1);
        }
    }

    SetGain(1, 0);
    
    val = GetGain(1, 0);
    val = GetGain(1, 1);
    val = GetGain(1, 2);

    SetGain(1, 0);
    val = GetGain(1, 0);
    val = GetGain(1, 1);
    val = GetGain(1, 2);

    SetGain(1, 6);
    val = GetGain(1, 0);
    val = GetGain(1, 1);
    val = GetGain(1, 2);


    for (i = 0; i < 36; i++)
    {
        a = (double)i * 10.0;

//    	LoadLowZero(46.0, 10.0);
//	    LoadLowMorlet(46.0, 20.0, 5000, a);
//	    LoadLowCos(46.0, 30.0, 25000, 45.0);
//    	LoadLowZero(46.0, 30.0);

	    LoadHighZero(189.0, 50.0);
	    LoadHighMorlet(189.0, 15.0, 1000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(189.5, 25.0, 5000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(190.0, 5.0, 8000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(190.5, 25.0, 2000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(188.5, 40.0, 500, a);
	    LoadHighZero(189.0, 40.0);
	    LoadHighMorlet(188.0, 10.0, 2000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(189.0, 15.0, 4000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(190.6, 19.0, 1000, a);
	    LoadHighZero(189.0, 25.0);
	    LoadHighMorlet(188.8, 10.0, 1000, a);
	    LoadHighZero(189.0, 50.0);

    	StartSim();
    }

    return 0;
}
