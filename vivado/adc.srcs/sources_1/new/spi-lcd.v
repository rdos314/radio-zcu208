`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: spi_lcd
// Description: Byte-level SPI master for the PIC16F18875 front panel controller
//              (LCD text, EEPROM configuration and keypad). The R5 composes the
//              protocol frames one byte at a time through AXI GPIO; this module
//              only shifts bytes and enforces the timing the PIC needs.
//
// SPI: mode 0 (SCK idle low, MOSI changes on falling edge, both sides sample on
//      rising edge), MSB first, CS active low.
//
// axi_in  (R5 -> FPGA, AXI GPIO channel 1):
//   [15]    Start: a rising edge transfers one byte (write data|0x8000, then data)
//   [8]     Last: raise CS after this byte (end of frame)
//   [7:0]   Byte to send
//
// axi_out (FPGA -> R5, AXI GPIO channel 2):
//   [15]    Busy: wait for 0 before the next start and before reading [7:0]
//   [14]    Key pending: the PIC holds MISO high while idle when a key code is
//           queued (valid only when not busy)
//   [7:0]   Byte received during the last transfer
//
// Timing (clk = 100 MHz):
//   SCK 100 kHz; >= 20 us from CS low, or from the previous byte, to the first
//   SCK edge, so the PIC interrupt can arm MSSP1 and load read replies;
//   CS stays high >= 50 us between frames so the PIC sees every frame end and
//   has driven the key-pending level onto MISO before it is sampled.
//////////////////////////////////////////////////////////////////////////////////

module spi_lcd #(
    parameter integer HALF_CLKS  = 500,   // SCK half period: 5 us -> 100 kHz
    parameter integer SETUP_CLKS = 2000,  // CS low / inter-byte gap: 20 us
    parameter integer HOLD_CLKS  = 500,   // Last SCK edge to CS high: 5 us
    parameter integer IDLE_CLKS  = 5000   // Minimum CS high time: 50 us
)(
    input wire clk,
    input wire resetn,
    input wire [15:0] axi_in,
    output wire [15:0] axi_out,
    output reg spi_clk,
    input wire spi_in,
    output reg spi_out,
    output reg spi_cs
    );

    localparam [2:0] ST_IDLE  = 3'd0,
                     ST_SETUP = 3'd1,  // Waiting before the first SCK edge
                     ST_HIGH  = 3'd2,  // SCK high
                     ST_LOW   = 3'd3,  // SCK low between bits
                     ST_HOLD  = 3'd4,  // After the last byte, before CS high
                     ST_GAP   = 3'd5;  // CS high, minimum idle time

    (* ASYNC_REG = "TRUE" *) reg spi_in_1;
    (* ASYNC_REG = "TRUE" *) reg spi_in_2;

    reg        prev;
    reg        start;
    reg [2:0]  state;
    reg [15:0] cnt;
    reg [2:0]  bit_cnt;
    reg [7:0]  tx_sh;
    reg [7:0]  rx_sh;
    reg [7:0]  rx_byte;
    reg        last;
    reg        idle_ok;   // CS has been high for at least IDLE_CLKS

    wire busy = start | (state != ST_IDLE);

    assign axi_out = {busy, idle_ok & ~busy & spi_in_2, 6'b0, rx_byte};

`ifndef SPI_LCD_NO_ILA
    ila_3 ila_i (
        .clk(clk),
        .probe0(prev),                    // [0:0]
        .probe1(start),                   // [0:0]
        .probe2(busy),                    // [0:0]
        .probe3(spi_clk),                 // [0:0]
        .probe4(spi_out),                 // [0:0]
        .probe5(spi_in_2),                // [0:0]
        .probe6(last),                    // [0:0]
        .probe7({1'b0, state}),           // [3:0]
        .probe8({rx_sh[6:0], tx_sh}),     // [14:0]
        .probe9(rx_byte),                 // [7:0]
        .probe10(idle_ok),                // [0:0]
        .probe11(spi_clk),                // [0:0]
        .probe12(spi_out),                // [0:0]
        .probe13(spi_cs)                  // [0:0]
    );
`endif

    always @(posedge clk)
    begin
        if (resetn)
        begin
            spi_in_1 <= spi_in;
            spi_in_2 <= spi_in_1;
        end
        else
        begin
            spi_in_1 <= 0;
            spi_in_2 <= 0;
        end
    end

    // Start strobe: rising edge of axi_in[15], accepted only when idle
    always @(posedge clk)
    begin
        if (resetn)
        begin
            prev  <= axi_in[15];
            start <= axi_in[15] & ~prev & (state == ST_IDLE) & ~start;
        end
        else
        begin
            prev  <= 1;   // A strobe held high through reset does not start a transfer
            start <= 0;
        end
    end

    always @(posedge clk)
    begin
        if (resetn)
        begin
            if (cnt != 0)
                cnt <= cnt - 1;

            case (state)
            ST_IDLE:
                if (start)
                begin
                    tx_sh   <= axi_in[7:0];
                    last    <= axi_in[8];
                    spi_out <= axi_in[7];
                    spi_cs  <= 0;
                    idle_ok <= 0;
                    bit_cnt <= 7;
                    cnt     <= SETUP_CLKS - 1;
                    state   <= ST_SETUP;
                end

            ST_SETUP, ST_LOW:
                if (cnt == 0)
                begin
                    spi_clk <= 1;
                    rx_sh   <= {rx_sh[6:0], spi_in_2};
                    cnt     <= HALF_CLKS - 1;
                    state   <= ST_HIGH;
                end

            ST_HIGH:
                if (cnt == 0)
                begin
                    spi_clk <= 0;
                    if (bit_cnt != 0)
                    begin
                        bit_cnt <= bit_cnt - 1;
                        spi_out <= tx_sh[6];
                        tx_sh   <= {tx_sh[6:0], 1'b0};
                        cnt     <= HALF_CLKS - 1;
                        state   <= ST_LOW;
                    end
                    else
                    begin
                        spi_out <= 0;
                        rx_byte <= rx_sh;
                        if (last)
                        begin
                            cnt   <= HOLD_CLKS - 1;
                            state <= ST_HOLD;
                        end
                        else
                            state <= ST_IDLE; // CS stays low; next byte waits SETUP_CLKS
                    end
                end

            ST_HOLD:
                if (cnt == 0)
                begin
                    spi_cs <= 1;
                    cnt    <= IDLE_CLKS - 1;
                    state  <= ST_GAP;
                end

            ST_GAP:
                if (cnt == 0)
                begin
                    idle_ok <= 1;
                    state   <= ST_IDLE;
                end

            default:
                state <= ST_IDLE;
            endcase
        end
        else
        begin
            state   <= ST_GAP;    // Enforce the CS high time after reset too
            cnt     <= IDLE_CLKS - 1;
            bit_cnt <= 0;
            tx_sh   <= 0;
            rx_sh   <= 0;
            rx_byte <= 0;
            last    <= 0;
            idle_ok <= 0;
            spi_clk <= 0;
            spi_out <= 0;
            spi_cs  <= 1;
        end
    end

endmodule
