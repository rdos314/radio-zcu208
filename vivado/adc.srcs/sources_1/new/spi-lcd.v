`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: spi_lcd
// Description: SPI master for the PIC16F18875 front panel controller.
//              Two frame sources share the bus:
//              - R5 (AXI GPIO): any frame, one byte at a time (LCD text, EEPROM,
//                keypad reads). The R5 builds the PIC protocol frames.
//              - FIFO (100 MHz read side of the 500 MHz data): single-byte writes
//                {cmd, data}, sent as a 2-byte frame. Only cmd 0x02..0x06 (meters,
//                status, generic LEDs) is sent; other entries are discarded.
//              Between frames the FIFO has priority over the R5. FIFO frames
//              start only while CS is high, so they never split an R5 frame.
//
// SPI: mode 0 (SCK idle low, MOSI changes on falling edge, both sides sample on
//      rising edge), MSB first, CS active low.
//
// axi_in  (R5 -> FPGA, AXI GPIO channel 1):
//   [15]    Start: a rising edge queues one byte (write data|0x8000, then data)
//   [8]     Last: raise CS after this byte (end of frame)
//   [7:0]   Byte to send
//
// axi_out (FPGA -> R5, AXI GPIO channel 2):
//   [15]    Busy: wait for 0 before the next start and before reading [7:0]
//           (set by R5 transfers only; a queued R5 byte waits while FIFO
//           frames are sent)
//   [14]    Key pending: MISO level after the last frame (the PIC holds MISO high
//           while CS is high when a key code is queued); current when not busy
//   [7:0]   Byte received during the last R5 transfer
//
// FIFO: first-word-fall-through (dout valid while !empty), fifo_dout = {cmd, data}.
//
// Timing (clk = 100 MHz):
//   SCK 100 kHz; >= 20 us from CS low, or from the previous byte, to the first
//   SCK edge, so the PIC interrupt can arm MSSP1 and load read replies;
//   CS stays high >= 50 us between frames so the PIC sees every frame end and
//   has driven the key-pending level onto MISO before it is sampled.
//   A FIFO frame takes ~0.25 ms, so at most ~4000 FIFO entries/s are drained;
//   the R5 only gets the bus when the FIFO is empty.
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
    input wire [15:0] fifo_dout,
    input wire fifo_empty,
    output reg fifo_rd_en,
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
                     ST_GAP   = 3'd5,  // CS high, minimum idle time
                     ST_SKIP  = 3'd6;  // Discarded FIFO entry: waiting for the pop

    (* ASYNC_REG = "TRUE" *) reg spi_in_1;
    (* ASYNC_REG = "TRUE" *) reg spi_in_2;

    reg        prev;
    reg        r5_pend;   // R5 byte queued, not yet started
    reg [7:0]  r5_data;
    reg        r5_last;
    reg        r5_owner;  // Byte in flight belongs to the R5 (updates rx_byte)
    reg        fifo_next; // Second byte (data) of a FIFO frame still to send
    reg [7:0]  fifo_data;

    reg [2:0]  state;
    reg [15:0] cnt;
    reg [2:0]  bit_cnt;
    reg [7:0]  tx_sh;
    reg [7:0]  rx_sh;
    reg [7:0]  rx_byte;
    reg        last;
    reg        idle_ok;   // CS has been high for at least IDLE_CLKS
    reg        key_flag;  // MISO level sampled after the last CS high time

    // R5 busy covers only its own bytes: a byte queued during FIFO traffic is
    // held in r5_pend until the FIFO is empty (or, inside an R5 frame, at once)
    // 500 MHz side may only send meters (0x02, 0x03), status (0x04, 0x05) and generic LEDs (0x06)
    wire fifo_cmd_ok = (fifo_dout[15:8] >= 8'h02) && (fifo_dout[15:8] <= 8'h06);

    wire busy = r5_pend | (r5_owner & (state != ST_IDLE));

    assign axi_out = {busy, key_flag, 6'b0, rx_byte};

`ifndef SPI_LCD_NO_ILA
    ila_3 ila_i (
        .clk(clk),
        .probe0(r5_pend),                 // [0:0]
        .probe1(fifo_rd_en),              // [0:0]
        .probe2(busy),                    // [0:0]
        .probe3(r5_owner),                // [0:0]
        .probe4(fifo_next),               // [0:0]
        .probe5(spi_in_2),                // [0:0]
        .probe6(last),                    // [0:0]
        .probe7({1'b0, state}),           // [3:0]
        .probe8({rx_sh[6:0], tx_sh}),     // [14:0]
        .probe9(rx_byte),                 // [7:0]
        .probe10(key_flag),               // [0:0]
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

    // Shift one byte: load the shifter and wait SETUP_CLKS before the first edge
    task begin_byte(input [7:0] b, input is_last, input from_r5);
    begin
        tx_sh    <= b;
        last     <= is_last;
        r5_owner <= from_r5;
        spi_out  <= b[7];
        spi_cs   <= 0;
        idle_ok  <= 0;
        bit_cnt  <= 7;
        cnt      <= SETUP_CLKS - 1;
        state    <= ST_SETUP;
    end
    endtask

    always @(posedge clk)
    begin
        if (resetn)
        begin
            prev       <= axi_in[15];
            fifo_rd_en <= 0;

            if (idle_ok)
                key_flag <= spi_in_2;

            if (cnt != 0)
                cnt <= cnt - 1;

            // R5 start strobe (the R5 waits for !busy, so r5_pend is free;
            // a FIFO frame may be in progress)
            if (axi_in[15] && !prev && !r5_pend)
            begin
                r5_pend <= 1;
                r5_data <= axi_in[7:0];
                r5_last <= axi_in[8];
            end

            case (state)
            ST_IDLE:
                if (fifo_next)
                begin
                    fifo_next <= 0;
                    begin_byte(fifo_data, 1'b1, 1'b0);
                end
                else if (spi_cs && !fifo_empty)
                begin
                    // Only between frames: never inside an open R5 frame
                    fifo_rd_en <= 1;
                    if (fifo_cmd_ok)
                    begin
                        fifo_next <= 1;
                        fifo_data <= fifo_dout[7:0];
                        begin_byte(fifo_dout[15:8], 1'b0, 1'b0);
                    end
                    else
                    begin
                        cnt   <= 1; // rd_en is registered: next entry shows 2 cycles later
                        state <= ST_SKIP;
                    end
                end
                else if (r5_pend)
                begin
                    r5_pend <= 0;
                    begin_byte(r5_data, r5_last, 1'b1);
                end

            ST_SKIP:
                if (cnt == 0)
                    state <= ST_IDLE;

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
                        if (r5_owner)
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
                    key_flag <= spi_in_2;
                    state   <= ST_IDLE;
                end

            default:
                state <= ST_IDLE;
            endcase
        end
        else
        begin
            prev       <= 1;      // A strobe held high through reset does not start a transfer
            r5_pend    <= 0;
            r5_data    <= 0;
            r5_last    <= 0;
            r5_owner   <= 1;      // R5 sees busy until the key flag is first sampled
            fifo_next  <= 0;
            fifo_data  <= 0;
            fifo_rd_en <= 0;
            state      <= ST_GAP; // Enforce the CS high time after reset too
            cnt        <= IDLE_CLKS - 1;
            bit_cnt    <= 0;
            tx_sh      <= 0;
            rx_sh      <= 0;
            rx_byte    <= 0;
            last       <= 0;
            idle_ok    <= 0;
            key_flag   <= 0;
            spi_clk    <= 0;
            spi_out    <= 0;
            spi_cs     <= 1;
        end
    end

endmodule
