`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: spi_lcd
// Description: SPI master for the PIC16F18877 front panel controller (pic/debug.c).
//              Frame sources sharing the bus:
//              - Two internal FIFOs, written with low_wr / high_wr: real-time LEDs
//                of one band, sent as one 3-byte frame: cmd 0x02 (low) or 0x03
//                (high), {meter, error}, angle.
//              - PIC status read (0x88), issued by this module when the PIC's
//                attention flag rises. If the PIC reports a restart, the status
//                LEDs are resent and the R5 gets a resend event.
//              - low_on, high_on (any clock domain): "channel operating" LEDs under
//                the compasses, sent as cmd 0x06 (bit 0 = low, bit 1 = high; bits 2
//                and 3, AUX1 and AUX2, are unused and off) after reset, after a PIC
//                restart and whenever a synchronized value changes.
//              - R5 (AXI GPIO): any frame, one byte at a time (LCD text, EEPROM,
//                keypad reads). The R5 builds the PIC protocol frames.
//              Between frames the order is: status read, FIFOs, status LEDs, R5.
//              When both FIFOs hold data the bands take turns.
//              Nothing starts inside an open R5 frame.
//
// SPI: mode 0 (SCK idle low, MOSI changes on falling edge, both sides sample on
//      rising edge), MSB first, CS active low. While CS is high the PIC drives
//      MISO high for "attention" (key code queued or PIC restarted).
//
// axi_in  (R5 -> FPGA, AXI GPIO channel 1):
//   [15]    Start: a rising edge queues one byte (write data|0x8000, then data)
//   [14]    Ack: a rising edge clears the PIC-reset event (write 0x4000, then 0)
//   [8]     Last: raise CS after this byte (end of frame)
//   [7:0]   Byte to send
//
// axi_out (FPGA -> R5, AXI GPIO channel 2):
//   [15]    Busy: wait for 0 before the next start and before reading [7:0]
//           (set by R5 transfers only; a queued R5 byte waits for other frames)
//   [14]    Attention: idle MISO level after the last frame; when set, a key
//           code may be queued (read 0x80; 0 means none)
//   [13]    Resend event: the PIC restarted and has lost the LCD text, or this
//           module was reset; ack with axi_in[14], then resend the LCD text
//   [7:0]   Byte received during the last R5 transfer
//
// Real-time LEDs, one port per band (low_*, high_*), all synchronous to clk. Each
// cycle with *_wr = 1 queues one update; both bands may write in the same cycle.
//   *_meter        VU bar, 0..16 LEDs; at 0 the PIC turns the direction LEDs off
//   *_error_level  Error LED, 0 (off) .. 7 (fully on)
//   *_angle        Direction, 256 steps per turn (angle[15:8] from doa_calc)
//   Each FIFO holds 16 updates; writes to a full FIFO are ignored.
//
// Timing (clk = 100 MHz):
//   SCK 100 kHz; >= 20 us from CS low, or from the previous byte, to the first
//   SCK edge, so the PIC interrupt can arm MSSP1 and load read replies;
//   CS stays high >= 50 us between frames so the PIC sees every frame end and
//   has driven the attention level onto MISO before it is sampled.
//   A FIFO frame takes ~0.36 ms, so at most ~2800 updates/s are drained, both
//   bands together; the R5 only gets the bus when both FIFOs are empty.
//   low_on / high_on should change slowly (each change costs one ~0.25 ms frame).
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
    input wire low_wr,
    input wire [4:0] low_meter,
    input wire [2:0] low_error_level,
    input wire [7:0] low_angle,
    input wire high_wr,
    input wire [4:0] high_meter,
    input wire [2:0] high_error_level,
    input wire [7:0] high_angle,
    input wire low_on,
    input wire high_on,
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

    localparam [1:0] OWN_NONE = 2'd0,  // FIFO / LED frames (writes, reply ignored)
                     OWN_R5   = 2'd1,  // R5 byte: reply goes to rx_byte
                     OWN_STAT = 2'd2;  // Status read: reply checked for PIC restart

    localparam [7:0] CMD_REALTIME    = 8'h02;  // + 1 for the high band
    localparam [7:0] CMD_LEDS        = 8'h06;
    localparam [7:0] CMD_STATUS_READ = 8'h88;  // ADDR_PIC_STATUS | read
    localparam integer STATUS_RESET_BIT = 7;   // PIC_STATUS_RESET

    (* ASYNC_REG = "TRUE" *) reg spi_in_1;
    (* ASYNC_REG = "TRUE" *) reg spi_in_2;
    (* ASYNC_REG = "TRUE" *) reg [3:0] led_1;
    (* ASYNC_REG = "TRUE" *) reg [3:0] led_2;

    // Real-time LED FIFOs, one per band: {meter, error_level, angle}. The pointers
    // have one extra bit to tell full from empty.
    (* ram_style = "distributed" *) reg [15:0] low_mem [0:15];
    (* ram_style = "distributed" *) reg [15:0] high_mem [0:15];
    reg [4:0]  low_wp;
    reg [4:0]  low_rp;
    reg        low_rd_en;
    reg [4:0]  high_wp;
    reg [4:0]  high_rp;
    reg        high_rd_en;
    reg        last_high; // The last FIFO frame was for the high band

    wire        low_empty  = (low_wp == low_rp);
    wire        low_full   = (low_wp == {~low_rp[4], low_rp[3:0]});
    wire        high_empty = (high_wp == high_rp);
    wire        high_full  = (high_wp == {~high_rp[4], high_rp[3:0]});

    // Next FIFO to send: take turns when both hold data
    wire        sel_high   = ~high_empty & (low_empty | ~last_high);
    wire [15:0] fifo_dout  = sel_high ? high_mem[high_rp[3:0]] : low_mem[low_rp[3:0]];

    reg        prev_start;
    reg        prev_ack;
    reg        r5_pend;   // R5 byte queued, not yet started
    reg [7:0]  r5_data;
    reg        r5_last;
    reg [1:0]  owner;     // Owner of the byte in flight
    reg [1:0]  wr_left;   // Data bytes of a FIFO or LED frame still to send
    reg [15:0] wr_data;   // Next byte in [15:8]
    reg        stat_next; // Reply byte of a status read still to clock
    reg        stat_req;  // Attention rose: read the PIC status
    reg        reset_evt; // PIC restarted; cleared by the R5 ack

    reg [3:0]  led_sent;  // Value last sent to the PIC
    reg        led_force; // Send even if unchanged (after reset / PIC restart)

    reg [2:0]  state;
    reg [15:0] cnt;
    reg [2:0]  bit_cnt;
    reg [7:0]  tx_sh;
    reg [7:0]  rx_sh;
    reg [7:0]  rx_byte;
    reg        last;
    reg        idle_ok;   // CS has been high for at least IDLE_CLKS
    reg        attn;      // MISO level sampled while idle
    reg        attn_q;

    wire attn_rise = attn & ~attn_q;

    wire led_pend = led_force | (led_2 != led_sent);

    // R5 busy covers only its own bytes: a byte queued while other frames run
    // is held in r5_pend (inside an open R5 frame it goes at once)
    wire busy = r5_pend | ((owner == OWN_R5) & (state != ST_IDLE));

    assign axi_out = {busy, attn, reset_evt, 5'b0, rx_byte};

`ifndef SPI_LCD_NO_ILA
    ila_3 ila_i (
        .clk(clk),
        .probe0(r5_pend),                 // [0:0]
        .probe1(low_rd_en | high_rd_en),  // [0:0]
        .probe2(busy),                    // [0:0]
        .probe3(stat_req),                // [0:0]
        .probe4(wr_left != 0),            // [0:0]
        .probe5(spi_in_2),                // [0:0]
        .probe6(reset_evt),               // [0:0]
        .probe7({owner[1], state}),       // [3:0]
        .probe8({rx_sh[6:0], tx_sh}),     // [14:0]
        .probe9(rx_byte),                 // [7:0]
        .probe10(attn),                   // [0:0]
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
            led_1    <= {2'b00, high_on, low_on};
            led_2    <= led_1;
        end
        else
        begin
            spi_in_1 <= 0;
            spi_in_2 <= 0;
            led_1    <= 0;
            led_2    <= 0;
        end
    end

    always @(posedge clk)
    begin
        if (resetn)
        begin
            if (low_wr && !low_full)
            begin
                low_mem[low_wp[3:0]] <= {low_meter, low_error_level, low_angle};
                low_wp <= low_wp + 1;
            end
            if (low_rd_en)
                low_rp <= low_rp + 1;

            if (high_wr && !high_full)
            begin
                high_mem[high_wp[3:0]] <= {high_meter, high_error_level, high_angle};
                high_wp <= high_wp + 1;
            end
            if (high_rd_en)
                high_rp <= high_rp + 1;
        end
        else
        begin
            low_wp  <= 0;
            low_rp  <= 0;
            high_wp <= 0;
            high_rp <= 0;
        end
    end

    // Shift one byte: load the shifter and wait SETUP_CLKS before the first edge
    task begin_byte(input [7:0] b, input is_last, input [1:0] own);
    begin
        tx_sh    <= b;
        last     <= is_last;
        owner    <= own;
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
            prev_start <= axi_in[15];
            prev_ack   <= axi_in[14];
            low_rd_en  <= 0;
            high_rd_en <= 0;

            if (cnt != 0)
                cnt <= cnt - 1;

            // Attention: track MISO while idle, request a status read when it rises
            if (idle_ok)
                attn <= spi_in_2;
            attn_q <= attn;
            if (attn_rise)
                stat_req <= 1;

            // R5 strobes (the R5 waits for !busy, so r5_pend is free)
            if (axi_in[15] && !prev_start && !r5_pend)
            begin
                r5_pend <= 1;
                r5_data <= axi_in[7:0];
                r5_last <= axi_in[8];
            end
            if (axi_in[14] && !prev_ack)
                reset_evt <= 0;

            case (state)
            ST_IDLE:
                if (wr_left != 0)
                begin
                    wr_left <= wr_left - 1;
                    wr_data <= {wr_data[7:0], 8'h00};
                    begin_byte(wr_data[15:8], wr_left == 1, OWN_NONE);
                end
                else if (stat_next)
                begin
                    stat_next <= 0;
                    begin_byte(8'h00, 1'b1, OWN_STAT);
                end
                else if (spi_cs && (stat_req || attn_rise))
                begin
                    stat_req  <= 0;
                    stat_next <= 1;
                    begin_byte(CMD_STATUS_READ, 1'b0, OWN_STAT);
                end
                else if (spi_cs && (!low_empty || !high_empty))
                begin
                    low_rd_en  <= ~sel_high;
                    high_rd_en <= sel_high;
                    last_high  <= sel_high;
                    wr_left    <= 2;
                    wr_data    <= fifo_dout;
                    begin_byte(CMD_REALTIME | {7'b0, sel_high}, 1'b0, OWN_NONE);
                end
                else if (spi_cs && led_pend)
                begin
                    led_force <= 0;
                    led_sent  <= led_2;
                    wr_left   <= 1;
                    wr_data   <= {4'b0, led_2, 8'h00};
                    begin_byte(CMD_LEDS, 1'b0, OWN_NONE);
                end
                else if (r5_pend)
                begin
                    r5_pend <= 0;
                    begin_byte(r5_data, r5_last, OWN_R5);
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
                        if (owner == OWN_R5)
                            rx_byte <= rx_sh;
                        if (owner == OWN_STAT && last && rx_sh[STATUS_RESET_BIT])
                        begin
                            reset_evt <= 1;  // Wins over an ack in the same cycle
                            led_force <= 1;
                        end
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
                    attn    <= spi_in_2;
                    state   <= ST_IDLE;
                end

            default:
                state <= ST_IDLE;
            endcase
        end
        else
        begin
            prev_start <= 1;      // Strobes held high through reset are ignored
            prev_ack   <= 1;
            r5_pend    <= 0;
            r5_data    <= 0;
            r5_last    <= 0;
            owner      <= OWN_R5; // R5 sees busy until attention is first sampled
            wr_left    <= 0;
            wr_data    <= 0;
            stat_next  <= 0;
            stat_req   <= 0;
            reset_evt  <= 1;      // R5 resends the LCD text after an FPGA reset too
            led_sent   <= 0;
            led_force  <= 1;
            low_rd_en  <= 0;
            high_rd_en <= 0;
            last_high  <= 1;      // Low band first
            state      <= ST_GAP; // Enforce the CS high time after reset too
            cnt        <= IDLE_CLKS - 1;
            bit_cnt    <= 0;
            tx_sh      <= 0;
            rx_sh      <= 0;
            rx_byte    <= 0;
            last       <= 0;
            idle_ok    <= 0;
            attn       <= 0;
            attn_q     <= 0;
            spi_clk    <= 0;
            spi_out    <= 0;
            spi_cs     <= 1;
        end
    end

endmodule
