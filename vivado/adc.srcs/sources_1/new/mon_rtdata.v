`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: mon_rtdata
// Description: Collects real-time pulse data of one band and reports it to the
//              front panel through spi_lcd. Use one instance per band and connect
//              wr, meter, error_level, angle and channel_on to the low_* or high_*
//              port.
//
// Pulses (sample_clk, from the mon_* outputs of comp_ana), four samples per clock:
//   sample_active     Samples are arriving, also between pulses
//   pulse             1 during a pulse: the rising edge is its start and the falling
//                     edge its end; at least one clock low between pulses
//   env_0 .. env_3    Envelope (amplitude), valid while pulse = 1
//   direction         Direction of the pulse, 65536 steps per turn, valid while
//                     pulse = 1
//   The highest envelope of each pulse is found first. When the pulse ends it is
//   compared with the highest one of the interval so far, and if it is higher the
//   pulse supplies both the envelope and the direction.
//
// Direction calculations (doa_clk, one cycle per burst, from the ana module):
//   doa_wr            Succeeded (comp_wr)
//   doa_fail          Failed
//
// Configuration (clk):
//    0 : MIN_ENV     [15:0]  Minimum envelope (amplitude); 0 acts as 1
//   11 : MONITOR_US          Report interval in us, limited to 500 .. 4194303.
//                            Nothing is reported until this has been written.
//
// Report, one per interval (clk, valid while wr = 1). A pulse belongs to the interval
// in which it ends:
//   meter        Highest envelope on a log scale that ends at MAX_ENV:
//                16 = MAX_ENV or more (overload, all LEDs on), then one LED less per
//                DB_PER_LED. LED 1 is 15 steps below MAX_ENV, but any pulse that
//                reaches MIN_ENV gives at least 1, so 0 = no pulse reached MIN_ENV.
//   error_level  Share of the direction calculations that failed, rounded:
//                0 = none .. 7 = all; 0 if there were none
//   angle        Direction of the pulse with the highest envelope; keeps the last
//                value when meter is 0
// channel_on is 1 while the channel operates: samples (with or without pulses) arrived in
// the last interval. If sample_clk stops, it goes to 0 and meter 0 is reported.
//
// The clock domain crossings are XPM macros, which bring their own constraints.
//////////////////////////////////////////////////////////////////////////////////

module mon_rtdata #(
    parameter integer CLK_MHZ = 100,       // Frequency of clk
    parameter integer MAX_ENV = 24576,     // Envelope that lights all LEDs, up to 32767
    parameter integer DB_PER_LED = 3       // Meter step: 1, 2 or 3 dB
)(
    input wire sample_clk,
    input wire sample_active,
    input wire pulse,
    input wire [15:0] env_0,
    input wire [15:0] env_1,
    input wire [15:0] env_2,
    input wire [15:0] env_3,
    input wire [15:0] direction,

    input wire doa_clk,
    input wire doa_wr,
    input wire doa_fail,

    input wire clk,
    input wire config_wr,
    input wire [7:0] config_adr,
    input wire [31:0] config_data,

    output reg wr,
    output reg [4:0] meter,
    output reg [2:0] error_level,
    output reg [7:0] angle,
    output reg channel_on
    );

    localparam [7:0]  CONFIG_MIN_ENV    = 8'd0;
    localparam [7:0]  CONFIG_MONITOR_US = 8'd11;
    localparam [31:0] MAX_POWER         = MAX_ENV * MAX_ENV;
    localparam [21:0] MIN_MONITOR_US    = 22'd500;
    localparam [21:0] MAX_MONITOR_US    = 22'h3FFFFF;

    // ---------------------------------------------------------------------------
    // Configuration and interval timer (clk)
    // ---------------------------------------------------------------------------
    reg [15:0] min_env    = 1;
    reg [21:0] monitor_us = 0;     // 0 = not configured, no reports

    reg [9:0]  clk_cnt = 0;
    reg [21:0] us_cnt  = 0;
    reg        tick    = 0;        // End of interval

    always @(posedge clk)
    begin
        if (config_wr)
        begin
            case (config_adr)
                CONFIG_MIN_ENV :
                    min_env <= (config_data[15:0] == 0) ? 16'd1 : config_data[15:0];

                CONFIG_MONITOR_US :
                    if (config_data < MIN_MONITOR_US)
                        monitor_us <= MIN_MONITOR_US;
                    else if (config_data > MAX_MONITOR_US)
                        monitor_us <= MAX_MONITOR_US;
                    else
                        monitor_us <= config_data[21:0];
            endcase
        end
    end

    always @(posedge clk)
    begin
        tick <= 0;

        if (monitor_us == 0)
        begin
            clk_cnt <= 0;
            us_cnt  <= 0;
        end
        else if (clk_cnt == CLK_MHZ - 1)
        begin
            clk_cnt <= 0;
            if (us_cnt >= monitor_us - 1)
            begin
                us_cnt <= 0;
                tick   <= 1;
            end
            else
                us_cnt <= us_cnt + 1;
        end
        else
            clk_cnt <= clk_cnt + 1;
    end

    // ---------------------------------------------------------------------------
    // End of interval: clk -> sample_clk
    // ---------------------------------------------------------------------------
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
    // Direction calculations: free-running counters, doa_clk -> clk. The interval
    // counts are the differences between two ticks.
    // ---------------------------------------------------------------------------
    reg  [31:0] ok_cnt = 0;
    reg  [31:0] fail_cnt = 0;
    wire [31:0] ok_now;
    wire [31:0] fail_now;
    reg  [31:0] ok_last = 0;
    reg  [31:0] fail_last = 0;
    reg  [31:0] ok_diff = 0;
    reg  [31:0] fail_diff = 0;

    always @(posedge doa_clk)
    begin
        if (doa_wr)
            ok_cnt <= ok_cnt + 1;
        if (doa_fail)
            fail_cnt <= fail_cnt + 1;
    end

    xpm_cdc_gray #(
        .DEST_SYNC_FF(3),
        .INIT_SYNC_FF(1),
        .REG_OUTPUT(1),
        .WIDTH(32)
    ) cdc_ok_i (
        .src_clk(doa_clk),
        .src_in_bin(ok_cnt),
        .dest_clk(clk),
        .dest_out_bin(ok_now)
    );

    xpm_cdc_gray #(
        .DEST_SYNC_FF(3),
        .INIT_SYNC_FF(1),
        .REG_OUTPUT(1),
        .WIDTH(32)
    ) cdc_fail_i (
        .src_clk(doa_clk),
        .src_in_bin(fail_cnt),
        .dest_clk(clk),
        .dest_out_bin(fail_now)
    );

    always @(posedge clk)
    begin
        if (tick)
        begin
            ok_last   <= ok_now;
            fail_last <= fail_now;
            ok_diff   <= ok_now - ok_last;
            fail_diff <= fail_now - fail_last;
        end
    end

    // ---------------------------------------------------------------------------
    // Pulse collection (sample_clk)
    // ---------------------------------------------------------------------------
    reg        s1_active = 0;      // Input registers
    reg        s1_pulse = 0;
    reg [15:0] s1_env_0 = 0;
    reg [15:0] s1_env_1 = 0;
    reg [15:0] s1_env_2 = 0;
    reg [15:0] s1_env_3 = 0;
    reg [7:0]  s1_dir = 0;

    reg        s2_pulse = 0;       // Highest of each pair
    reg [15:0] s2_env_01 = 0;
    reg [15:0] s2_env_23 = 0;
    reg [7:0]  s2_dir = 0;

    reg        c_pulse = 0;        // Pairs compared, the selection takes one more clock
    reg        c_sel_23 = 0;
    reg [15:0] c_env_01 = 0;
    reg [15:0] c_env_23 = 0;
    reg [7:0]  c_dir = 0;

    reg        s3_pulse = 0;       // Highest of the four
    reg [15:0] s3_env = 0;
    reg [7:0]  s3_dir = 0;

    reg        in_pulse = 0;       // Highest of the pulse so far
    reg [15:0] pulse_env = 0;
    reg [7:0]  pulse_dir = 0;

    reg [15:0] peak = 0;           // Highest of the interval; 0 = no pulse
    reg [7:0]  peak_dir = 0;
    reg        seen = 0;           // Any sample

    reg         res_send = 0;
    reg  [24:0] res_in = 0;
    wire        res_rcv;
    wire        res_req;
    wire [24:0] res_out;

    wire pulse_end = in_pulse & ~s3_pulse;

    always @(posedge sample_clk)
    begin
        s1_active <= sample_active;
        s1_pulse  <= pulse;
        s1_env_0  <= env_0;
        s1_env_1  <= env_1;
        s1_env_2  <= env_2;
        s1_env_3  <= env_3;
        s1_dir    <= direction[15:8];

        s2_pulse  <= s1_pulse;
        s2_env_01 <= (s1_env_1 > s1_env_0) ? s1_env_1 : s1_env_0;
        s2_env_23 <= (s1_env_3 > s1_env_2) ? s1_env_3 : s1_env_2;
        s2_dir    <= s1_dir;

        c_pulse   <= s2_pulse;
        c_sel_23  <= (s2_env_23 > s2_env_01);
        c_env_01  <= s2_env_01;
        c_env_23  <= s2_env_23;
        c_dir     <= s2_dir;

        s3_pulse  <= c_pulse;
        s3_env    <= c_sel_23 ? c_env_23 : c_env_01;
        s3_dir    <= c_dir;
    end

    always @(posedge sample_clk)
    begin
        in_pulse <= s3_pulse;

        if (s3_pulse)
        begin
            if (!in_pulse || s3_env > pulse_env)
                pulse_env <= s3_env;
            pulse_dir <= s3_dir;
        end
    end

    always @(posedge sample_clk)
    begin
        if (snap_req)
        begin
            // A pulse that ends right now belongs to the next interval
            res_in   <= {seen, peak_dir, peak};
            peak     <= pulse_end ? pulse_env : 16'd0;
            peak_dir <= pulse_dir;
            seen     <= s1_active;
        end
        else
        begin
            if (pulse_end && pulse_env > peak)
            begin
                peak     <= pulse_env;
                peak_dir <= pulse_dir;
            end

            if (s1_active)
                seen <= 1;
        end
    end

    // The handshake takes well below 1 us, so it is always idle at the next snap_req
    always @(posedge sample_clk)
    begin
        if (snap_req)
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
        .WIDTH(25)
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
    // Report (clk): one comparison per LED and per error level
    // ---------------------------------------------------------------------------
    reg         waiting = 0;       // No answer from the sample side yet
    reg         square = 0;
    reg         load = 0;
    reg         r_valid = 0;       // Highest envelope reached MIN_ENV
    reg         calc = 0;
    reg  [15:0] r_env = 0;
    reg  [7:0]  r_dir = 0;
    reg  [3:0]  step = 0;
    reg  [31:0] r_peak = 0;        // Highest envelope, squared
    reg  [62:0] r_level = 0;       // r_peak * 10^(step * DB_PER_LED / 10), 16 fraction bits
    reg  [4:0]  r_meter = 0;
    reg  [35:0] r_bad = 0;         // 14 * failed
    reg  [35:0] r_limit = 0;       // total * (2 * step + 1)
    reg  [32:0] r_total2 = 0;      // 2 * total
    reg  [2:0]  r_error = 0;

    // Power ratio of db, 10^(db / 10), with 16 fraction bits
    function [30:0] db_ratio(input [5:0] db);
        case (db)
            6'd0  : db_ratio = 31'd65536;
            6'd1  : db_ratio = 31'd82505;
            6'd2  : db_ratio = 31'd103868;
            6'd3  : db_ratio = 31'd130762;
            6'd4  : db_ratio = 31'd164619;
            6'd5  : db_ratio = 31'd207243;
            6'd6  : db_ratio = 31'd260904;
            6'd7  : db_ratio = 31'd328458;
            6'd8  : db_ratio = 31'd413504;
            6'd9  : db_ratio = 31'd520571;
            6'd10 : db_ratio = 31'd655360;
            6'd11 : db_ratio = 31'd825049;
            6'd12 : db_ratio = 31'd1038676;
            6'd13 : db_ratio = 31'd1307615;
            6'd14 : db_ratio = 31'd1646190;
            6'd15 : db_ratio = 31'd2072430;
            6'd16 : db_ratio = 31'd2609035;
            6'd17 : db_ratio = 31'd3284581;
            6'd18 : db_ratio = 31'd4135042;
            6'd19 : db_ratio = 31'd5205710;
            6'd20 : db_ratio = 31'd6553600;
            6'd21 : db_ratio = 31'd8250494;
            6'd22 : db_ratio = 31'd10386756;
            6'd23 : db_ratio = 31'd13076151;
            6'd24 : db_ratio = 31'd16461899;
            6'd25 : db_ratio = 31'd20724303;
            6'd26 : db_ratio = 31'd26090352;
            6'd27 : db_ratio = 31'd32845807;
            6'd28 : db_ratio = 31'd41350421;
            6'd29 : db_ratio = 31'd52057095;
            6'd30 : db_ratio = 31'd65536000;
            6'd31 : db_ratio = 31'd82504936;
            6'd32 : db_ratio = 31'd103867560;
            6'd33 : db_ratio = 31'd130761511;
            6'd34 : db_ratio = 31'd164618989;
            6'd35 : db_ratio = 31'd207243029;
            6'd36 : db_ratio = 31'd260903515;
            6'd37 : db_ratio = 31'd328458065;
            6'd38 : db_ratio = 31'd413504205;
            6'd39 : db_ratio = 31'd520570952;
            6'd40 : db_ratio = 31'd655360000;
            6'd41 : db_ratio = 31'd825049358;
            6'd42 : db_ratio = 31'd1038675603;
            6'd43 : db_ratio = 31'd1307615111;
            6'd44 : db_ratio = 31'd1646189892;
            6'd45 : db_ratio = 31'd2072430287;
            default : db_ratio = 31'h7FFFFFFF;
        endcase
    endfunction

    wire [5:0] next_db = (step + 6'd1) * DB_PER_LED;

    wire [31:0] r_total = ok_diff + fail_diff;

    // Step 0 tests LED 16, step 15 LED 1
    wire meter_hit = (r_level >= {15'b0, MAX_POWER, 16'b0});
    wire [4:0] r_count = r_meter + meter_hit;
    wire error_hit = (step < 7) & (r_bad != 0) & (r_bad >= r_limit);

    initial
    begin
        wr          = 0;
        meter       = 0;
        error_level = 0;
        angle       = 0;
        channel_on  = 0;
    end

    always @(posedge clk)
    begin
        wr <= 0;

        if (tick)
            waiting <= 1;
        else if (res_req)
            waiting <= 0;

        // Start when the sample data arrives, or without it if none came in a whole
        // interval (sample_clk is not running)
        if (res_req || (tick && waiting))
        begin
            square     <= 1;
            load       <= 0;
            calc       <= 0;
            channel_on <= res_req & res_out[24];
            r_env      <= res_req ? res_out[15:0] : 16'd0;
            r_dir      <= res_out[23:16];
        end
        else if (square)
        begin
            square   <= 0;
            load     <= 1;
            r_peak   <= r_env * r_env;
            r_valid  <= (r_env >= min_env);
        end
        else if (load)
        begin
            load     <= 0;
            calc     <= 1;
            step     <= 0;
            r_level  <= {15'b0, r_peak, 16'b0};
            r_meter  <= 0;
            r_total2 <= {r_total, 1'b0};
            r_limit  <= {4'b0, r_total};
            r_bad    <= {fail_diff, 4'b0} - {3'b0, fail_diff, 1'b0};
            r_error  <= 0;
        end
        else if (calc)
        begin
            step    <= step + 1;
            r_level <= r_peak * db_ratio(next_db);
            r_limit <= r_limit + r_total2;

            if (meter_hit)
                r_meter <= r_meter + 1;
            if (error_hit)
                r_error <= r_error + 1;

            if (step == 15)
            begin
                calc        <= 0;
                wr          <= 1;
                meter       <= !r_valid ? 5'd0 : (r_count == 0) ? 5'd1 : r_count;
                error_level <= r_error;
                if (r_valid)
                    angle <= r_dir;
            end
        end
    end

endmodule
