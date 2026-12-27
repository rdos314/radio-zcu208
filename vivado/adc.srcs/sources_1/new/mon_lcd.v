`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: mon_lcd
// Description: Finds the strongest signal of each band during an interval and lets
//              the R5 read its frequency, length, direction and amplitude, to show
//              them on the LCDs. The real-time LEDs have their own module and
//              interval (mon_rtdata).
//
// Pulses (low_clk / high_clk, from the mon_* outputs of comp_ana), four samples per
// clock:
//   *_active          Samples are arriving, also between pulses
//   *_pulse           1 during a pulse; at least one clock low between pulses
//   *_env_0 .. 3      Envelope (amplitude), valid while *_pulse = 1
//   *_direction       Direction, 65536 steps per turn, valid while *_pulse = 1
//   *_freq            Frequency, valid while *_pulse = 1
//
// Signals: the detector cuts long signals into pulses of the maximum size. A pulse
// that starts within 32 clocks of the end of a pulse of (almost) maximum size
// belongs to the same signal, like in comp_ana. The length of a signal is the time
// from the start of its first pulse to the end of its last one.
//
// Configuration (clk), common for both bands (the low band strobe is used):
//   12 : LCD_MS       Interval in ms, limited to 10 .. 65535. Nothing is reported
//                     until this has been written.
//
// Results: a pulse belongs to the interval in which it ends. The signal with the
// highest envelope of the interval is reported. The frequency and the direction are
// those of its second pulse in the interval if that has the maximum size, because the
// edges of a signal disturb the first and the last one, or else of the first one. A
// signal that still goes on when the interval ends is reported with the pulses and the
// length it has so far.
//
// axi_in  (R5 -> FPGA, AXI GPIO channel 1):
//   [15]    Latch: a rising edge copies the last result of both bands to the read
//           registers (write 0x8000, then 0). They do not change until the next one.
//   [2]     Band to read: 0 = low, 1 = high
//   [1:0]   Word to read
//
// axi_out (FPGA -> R5, AXI GPIO channel 2), selected by axi_in[2:0]:
//   word 0  [7:0]   Interval number, changes with each result
//           [8]     Samples arrived during the interval
//           [9]     There was a signal; words 1 to 3 are only valid if this is 1
//           [10]    Continuous: the signal went on during the whole interval
//   word 1  [19:0]  Frequency, in steps of 500 MHz / 2^20
//   word 2  [15:0]  Direction, 65536 steps per turn
//           [31:16] Highest envelope
//   word 3  [31:0]  Length in clocks (2 ns); stops at 0xF0000000 (8 s)
//
// The clock domain crossings are XPM macros, which bring their own constraints.
//////////////////////////////////////////////////////////////////////////////////

module mon_lcd #(
    parameter integer CLK_MHZ = 100        // Frequency of clk
)(
    input wire low_clk,
    input wire low_active,
    input wire low_pulse,
    input wire [15:0] low_env_0,
    input wire [15:0] low_env_1,
    input wire [15:0] low_env_2,
    input wire [15:0] low_env_3,
    input wire [15:0] low_direction,
    input wire [19:0] low_freq,

    input wire high_clk,
    input wire high_active,
    input wire high_pulse,
    input wire [15:0] high_env_0,
    input wire [15:0] high_env_1,
    input wire [15:0] high_env_2,
    input wire [15:0] high_env_3,
    input wire [15:0] high_direction,
    input wire [19:0] high_freq,

    input wire clk,
    input wire config_wr,
    input wire [7:0] config_adr,
    input wire [31:0] config_data,

    input wire [15:0] axi_in,
    output reg [31:0] axi_out
    );

    localparam [7:0]  CONFIG_LCD_MS = 8'd12;
    localparam [15:0] MIN_LCD_MS    = 16'd10;
    localparam [15:0] MAX_LCD_MS    = 16'hFFFF;

    // ---------------------------------------------------------------------------
    // Configuration and interval timer
    // ---------------------------------------------------------------------------
    reg [15:0] lcd_ms  = 0;        // 0 = not configured, no results

    reg [16:0] clk_cnt = 0;
    reg [15:0] ms_cnt  = 0;
    reg        tick    = 0;        // End of interval

    always @(posedge clk)
    begin
        if (config_wr && config_adr == CONFIG_LCD_MS)
        begin
            if (config_data < MIN_LCD_MS)
                lcd_ms <= MIN_LCD_MS;
            else if (config_data > MAX_LCD_MS)
                lcd_ms <= MAX_LCD_MS;
            else
                lcd_ms <= config_data[15:0];
        end
    end

    always @(posedge clk)
    begin
        tick <= 0;

        if (lcd_ms == 0)
        begin
            clk_cnt <= 0;
            ms_cnt  <= 0;
        end
        else if (clk_cnt == CLK_MHZ * 1000 - 1)
        begin
            clk_cnt <= 0;
            if (ms_cnt >= lcd_ms - 1)
            begin
                ms_cnt <= 0;
                tick   <= 1;
            end
            else
                ms_cnt <= ms_cnt + 1;
        end
        else
            clk_cnt <= clk_cnt + 1;
    end

    // ---------------------------------------------------------------------------
    // One collector per band
    // ---------------------------------------------------------------------------
    wire [94:0] low_result;
    wire [94:0] high_result;

    mon_lcd_band low_i (
        .sample_clk(low_clk),
        .sample_active(low_active),
        .pulse(low_pulse),
        .env_0(low_env_0),
        .env_1(low_env_1),
        .env_2(low_env_2),
        .env_3(low_env_3),
        .direction(low_direction),
        .freq(low_freq),
        .clk(clk),
        .tick(tick),
        .result(low_result)
    );

    mon_lcd_band high_i (
        .sample_clk(high_clk),
        .sample_active(high_active),
        .pulse(high_pulse),
        .env_0(high_env_0),
        .env_1(high_env_1),
        .env_2(high_env_2),
        .env_3(high_env_3),
        .direction(high_direction),
        .freq(high_freq),
        .clk(clk),
        .tick(tick),
        .result(high_result)
    );

    // ---------------------------------------------------------------------------
    // R5 access
    // ---------------------------------------------------------------------------
    reg        prev_latch = 1;
    reg [94:0] low_read   = 0;
    reg [94:0] high_read  = 0;

    wire [94:0] sel = axi_in[2] ? high_read : low_read;

    initial axi_out = 0;

    always @(posedge clk)
    begin
        prev_latch <= axi_in[15];

        if (axi_in[15] && !prev_latch)
        begin
            low_read  <= low_result;
            high_read <= high_result;
        end

        case (axi_in[1:0])
            2'd0 : axi_out <= {21'b0, sel[94:84]};
            2'd1 : axi_out <= {12'b0, sel[51:32]};
            2'd2 : axi_out <= sel[83:52];
            2'd3 : axi_out <= sel[31:0];
        endcase
    end

endmodule

//////////////////////////////////////////////////////////////////////////////////
// Module Name: mon_lcd_band
// Description: Collects the strongest signal of one band, see mon_lcd.
//
// result: {continuous, signal, samples, number[7:0], env[15:0], direction[15:0],
//          freq[19:0], length[31:0]}, changes in one clock
//////////////////////////////////////////////////////////////////////////////////

module mon_lcd_band(
    input wire sample_clk,
    input wire sample_active,
    input wire pulse,
    input wire [15:0] env_0,
    input wire [15:0] env_1,
    input wire [15:0] env_2,
    input wire [15:0] env_3,
    input wire [15:0] direction,
    input wire [19:0] freq,

    input wire clk,
    input wire tick,
    output reg [94:0] result
    );

    // Same limits as in comp_ana
    localparam [8:0] FULL_SIZE = 9'd496;
    localparam [5:0] MAX_GAP   = 6'd32;

    wire snap_req;

    xpm_cdc_pulse #(
        .DEST_SYNC_FF(3),
        .INIT_SYNC_FF(1),
        .REG_OUTPUT(1),
        .RST_USED(0),
        .SIM_ASSERT_CHK(0)
    ) cdc_req_i (
        .src_clk(clk),
        .src_rst(1'b0),
        .src_pulse(tick),
        .dest_clk(sample_clk),
        .dest_rst(1'b0),
        .dest_pulse(snap_req)
    );

    // ---------------------------------------------------------------------------
    // Highest of the four samples
    // ---------------------------------------------------------------------------
    reg        s1_active = 0;
    reg        s1_pulse = 0;
    reg [15:0] s1_env_0 = 0;
    reg [15:0] s1_env_1 = 0;
    reg [15:0] s1_env_2 = 0;
    reg [15:0] s1_env_3 = 0;
    reg [35:0] s1_par = 0;         // {direction, freq}

    reg        s2_pulse = 0;
    reg [15:0] s2_env_01 = 0;
    reg [15:0] s2_env_23 = 0;
    reg [35:0] s2_par = 0;

    reg        s3_pulse = 0;
    reg [15:0] s3_env = 0;
    reg [35:0] s3_par = 0;

    always @(posedge sample_clk)
    begin
        s1_active <= sample_active;
        s1_pulse  <= pulse;
        s1_env_0  <= env_0;
        s1_env_1  <= env_1;
        s1_env_2  <= env_2;
        s1_env_3  <= env_3;
        s1_par    <= {direction, freq};

        s2_pulse  <= s1_pulse;
        s2_env_01 <= (s1_env_1 > s1_env_0) ? s1_env_1 : s1_env_0;
        s2_env_23 <= (s1_env_3 > s1_env_2) ? s1_env_3 : s1_env_2;
        s2_par    <= s1_par;

        s3_pulse  <= s2_pulse;
        s3_env    <= (s2_env_23 > s2_env_01) ? s2_env_23 : s2_env_01;
        s3_par    <= s2_par;
    end

    // ---------------------------------------------------------------------------
    // Pulse: highest envelope and size
    // ---------------------------------------------------------------------------
    reg        in_pulse = 0;
    reg [15:0] pulse_env = 0;
    reg [35:0] pulse_par = 0;
    reg [8:0]  pulse_size = 0;

    wire pulse_start = s3_pulse & ~in_pulse;
    wire pulse_end   = in_pulse & ~s3_pulse;

    always @(posedge sample_clk)
    begin
        in_pulse <= s3_pulse;

        if (s3_pulse)
        begin
            if (!in_pulse || s3_env > pulse_env)
                pulse_env <= s3_env;
            if (!in_pulse)
                pulse_size <= 1;
            else if (pulse_size != 9'h1FF)
                pulse_size <= pulse_size + 1;
            pulse_par <= s3_par;
        end
    end

    // ---------------------------------------------------------------------------
    // Signal: one pulse, or several that belong together
    // ---------------------------------------------------------------------------
    reg        open = 0;           // Signal in progress, or may still continue
    reg        done = 0;           // Signal completed, sig_* are valid
    reg        whole = 0;          // In progress since the last interval or longer
    reg [5:0]  gap = 0;
    reg [31:0] run_len = 0;        // Clocks since the start of the signal
    reg [31:0] sig_len = 0;        // Up to the end of its last pulse
    reg [15:0] sig_env = 0;        // Highest one in this interval; 0 = no pulse ended
    reg [35:0] sig_par = 0;
    reg        sig_first = 0;      // Only one pulse has ended in this interval

    always @(posedge sample_clk)
    begin
        done <= 0;

        if (pulse_start && !open)
        begin
            open    <= 1;
            run_len <= 1;
        end
        else if (run_len[31:28] != 4'hF)
            run_len <= run_len + 1;

        if (pulse_end)
        begin
            sig_len <= run_len;
            gap     <= 1;
            if (pulse_size < FULL_SIZE)
            begin
                open <= 0;
                done <= 1;
            end
        end
        else if (open && !in_pulse && !s3_pulse)
        begin
            gap <= gap + 1;
            if (gap == MAX_GAP - 1)
            begin
                open <= 0;
                done <= 1;
            end
        end

        // A pulse that ends right at the end of the interval belongs to the next one
        if (pulse_end)
        begin
            if (snap_req || pulse_env > sig_env)
                sig_env <= pulse_env;

            sig_first <= (snap_req || sig_env == 0);
            if (snap_req || sig_env == 0 || (sig_first && pulse_size >= FULL_SIZE))
                sig_par <= pulse_par;
        end
        else if (snap_req || (pulse_start && !open))
            sig_env <= 0;

        if (pulse_start && !open)
            whole <= 0;
        else if (snap_req)
            whole <= open;
    end

    // ---------------------------------------------------------------------------
    // Interval: the strongest completed signal, and the one still in progress
    // ---------------------------------------------------------------------------
    reg        seen = 0;           // Any sample
    reg [15:0] best_env = 0;       // 0 = no signal
    reg [67:0] best_dat = 0;       // {direction, freq, length}

    reg        cmp = 0;
    reg        res_seen = 0;
    reg        res_cont = 0;
    reg [15:0] a_env = 0;
    reg [67:0] a_dat = 0;
    reg [15:0] b_env = 0;
    reg [67:0] b_dat = 0;

    reg         res_send = 0;
    reg  [85:0] res_in = 0;        // {continuous, samples, env, direction, freq, length}
    wire        res_rcv;
    wire        res_req;
    wire [85:0] res_out;

    always @(posedge sample_clk)
    begin
        cmp <= snap_req;

        if (snap_req)
        begin
            a_env    <= best_env;
            a_dat    <= best_dat;
            b_env    <= open ? sig_env : 16'd0;
            b_dat    <= {sig_par, sig_len};
            res_cont <= whole;
            res_seen <= seen;
            seen     <= s1_active;
        end
        else if (s1_active)
            seen <= 1;

        // A signal that is completed right now belongs to the next interval
        if (done ? (snap_req || sig_env > best_env) : snap_req)
        begin
            best_env <= done ? sig_env : 16'd0;
            best_dat <= {sig_par, sig_len};
        end

        if (cmp)
        begin
            if (b_env > a_env)
                res_in <= {res_cont, res_seen, b_env, b_dat};
            else
                res_in <= {1'b0, res_seen, a_env, a_dat};
        end
    end

    // The handshake takes well below 1 us, so it is always idle at the next interval
    always @(posedge sample_clk)
    begin
        if (cmp)
            res_send <= 1;
        else if (res_rcv)
            res_send <= 0;
    end

    xpm_cdc_handshake #(
        .DEST_EXT_HSK(0),
        .DEST_SYNC_FF(3),
        .INIT_SYNC_FF(1),
        .SIM_ASSERT_CHK(0),
        .SRC_SYNC_FF(3),
        .WIDTH(86)
    ) cdc_res_i (
        .src_clk(sample_clk),
        .src_in(res_in),
        .src_send(res_send),
        .src_rcv(res_rcv),
        .dest_clk(clk),
        .dest_out(res_out),
        .dest_req(res_req),
        .dest_ack(1'b0)
    );

    // ---------------------------------------------------------------------------
    // Result (clk). Without an answer in a whole interval sample_clk is not running.
    // ---------------------------------------------------------------------------
    reg waiting = 0;

    initial result = 0;

    always @(posedge clk)
    begin
        if (tick)
            waiting <= 1;
        else if (res_req)
            waiting <= 0;

        if (res_req)
            result <= {res_out[85], res_out[83:68] != 0, res_out[84],
                       result[91:84] + 8'd1, res_out[83:0]};
        else if (tick && waiting)
            result <= {3'b000, result[91:84] + 8'd1, 84'b0};
    end

endmodule
