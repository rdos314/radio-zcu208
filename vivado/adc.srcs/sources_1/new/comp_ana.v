`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Company: 
// Engineer: 
// 
// Create Date: 13.01.2026 14:06:36
// Design Name: 
// Module Name: comp_env_phase
// Project Name: 
// Target Devices: 
// Tool Versions: 
// Description: 
// 
// Dependencies: 
// 
// Revision:
// Revision 0.01 - File Created
// Additional Comments:
// 
//////////////////////////////////////////////////////////////////////////////////

module comp_ana(
    input wire config_clk,
    input wire config_wr,
    input wire [7:0] config_adr,
    input wire [31:0] config_data,

    input wire fifo_clk,
    
    input wire fifo_active,
    input wire [63:0] fifo_re,
    input wire [63:0] fifo_im,

	input wire fifo_burst,
	input wire [15:0] fifo_sample,
	input wire [8:0] fifo_size,
	input wire [19:0] fifo_freq,
	input wire [15:0] fifo_angle,
	input wire [9:0] fifo_doa_error,
	
    input wire pl_clk,
    input wire clk,
    input wire reset,
    
	input wire axi_clk,
	input wire axi_rd,
	output reg axi_wr,
	input wire axi_empty,	
	input wire axi_full,
	output reg axi_pending,
	output reg [21:0] axi_timestamp,
	output reg [255:0] axi_data,

	// Real-time monitor (clk): the pulses, four samples per clock
	output reg mon_active,          // Samples are arriving, also between pulses
	output reg mon_pulse,           // High from the first to the last word of a pulse,
	                                // low for at least one clock between pulses
	output reg [15:0] mon_env_0,
	output reg [15:0] mon_env_1,
	output reg [15:0] mon_env_2,
	output reg [15:0] mon_env_3,
	output reg [15:0] mon_angle,    // Direction of the pulse, valid while mon_pulse = 1
	output reg [19:0] mon_freq      // Frequency of the pulse, valid while mon_pulse = 1
);

    reg [8:0] mon_count;

    reg local_config_wr;
    reg [7:0] local_config_adr;
    reg [31:0] local_config_data;

	(* ASYNC_REG="TRUE" *)	reg  stat_0_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_0_reset_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_1_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_1_reset_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_2_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_2_reset_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_3_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_3_reset_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_4_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_4_reset_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_5_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_5_reset_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_6_reset_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_6_reset_2;

    wire stat_idle_in_0;
    reg stat_idle_sync_0;
	(* ASYNC_REG="TRUE" *)	reg  stat_0_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_0_idle_2;

    wire stat_idle_in_1;
    reg stat_idle_sync_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_1_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_1_idle_2;

    wire stat_idle_in_2;
    reg stat_idle_sync_2;
	(* ASYNC_REG="TRUE" *)	reg  stat_2_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_2_idle_2;

    wire stat_idle_in_3;
    reg stat_idle_sync_3;
	(* ASYNC_REG="TRUE" *)	reg  stat_3_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_3_idle_2;

    wire stat_idle_in_4;
    reg stat_idle_sync_4;
	(* ASYNC_REG="TRUE" *)	reg  stat_4_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_4_idle_2;

    wire stat_idle_in_5;
    reg stat_idle_sync_5;
	(* ASYNC_REG="TRUE" *)	reg  stat_5_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_5_idle_2;

    wire stat_idle_in_6;
    reg stat_idle_sync_6;
	(* ASYNC_REG="TRUE" *)	reg  stat_6_idle_1;
	(* ASYNC_REG="TRUE" *)	reg  stat_6_idle_2;
	
    reg reset_int;
  
    reg [127:0] raw_in_data;
    reg raw_wr;

    wire [127:0] raw_out_1;
    reg raw_rd;
    wire raw_empty;
    reg [4:0] raw_delay;
    reg raw_run;

    reg [127:0] raw_out_2;
    reg [127:0] raw_out_data;
  
    reg [15:0] raw_sample;
    
    reg [15:0] sample_counter_0;
    reg [15:0] sample_counter_1;
    reg [15:0] sample_counter_2;
    reg [13:0] sample_counter_3;
    reg sample_ov_0;
    reg sample_ov_1;
    reg sample_ov_2;

    wire [63:0] raw_re = raw_out_data[63:0];
    wire [63:0] raw_im = raw_out_data[127:64];

    reg [15:0] re_0;
    reg [15:0] re_1;
    reg [15:0] re_2;
    reg [15:0] re_3;

    reg [15:0] im_0;
    reg [15:0] im_1;
    reg [15:0] im_2;
    reg [15:0] im_3;

    reg [70:0] ana_in_data;
    reg ana_wr;
  
    wire [70:0] ana_out_data;
    reg ana_rd;
    wire ana_empty;
    reg ana_trig;
    wire [15:0] curr_sample = ana_out_data[15:0];

    // A burst that is too late would block all the bursts after it
    wire [15:0] ana_diff = curr_sample - raw_sample;
    reg ana_late;
    reg [2:0] late_count;
    reg ana_drop;

    reg run;
    reg [15:0] sample;
    reg [8:0] count;
    reg [8:0] size;

    wire [3:0] valid;

    wire [15:0] env_0;  
    wire [15:0] env_1;  
    wire [15:0] env_2;  
    wire [15:0] env_3;  
  
    wire [19:0] phase_0;
    wire [19:0] phase_1;
    wire [19:0] phase_2;
    wire [19:0] phase_3;

	reg [61:0] pend_sample;
    reg [19:0] pend_freq;
    reg [15:0] pend_angle;
    reg [9:0] pend_doa_error;

    // Continuous signals are cut into bursts of the maximum size in det_signal.
    // A burst is part of a continuous signal if it has the maximum size, or if it
    // starts within 32 clocks of the end of such a burst.
    // Only the header is sent then, and the statistics use at most the first 256
    // clocks, so the statistics units can keep up and are available for pulses.
    reg head_cont;
    reg pend_cont;
    reg [5:0] cont_gap;
    wire curr_cont = head_cont | (pend_cont & !cont_gap[5]);
    
    wire stat_clk_0_raw;
    wire stat_clk_1_raw;
    wire stat_clk_2_raw;
    wire stat_clk_3_raw;
    wire stat_clk_4_raw;
    wire stat_clk_5_raw;
    wire stat_clk_6_raw;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_0, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_0;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_1, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_1;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_2, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_2;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_3, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_3;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_4, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_4;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_5, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_5;

    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME STAT_CLK_6, FREQ_HZ 400000000, FREQ_TOLERANCE_HZ 0, PHASE 0.0" *)
	wire stat_clk_6;
	
	reg stat_reset_0;
	reg stat_reset_1;
	reg stat_reset_2;
	reg stat_reset_3;
	reg stat_reset_4;
	reg stat_reset_5;
	reg stat_reset_6;

	reg [61:0] stat_sample;
    reg [19:0] stat_freq;
    reg [15:0] stat_angle;
    reg [9:0] stat_doa_error;

    reg [15:0] stat_env_0; 
    reg [15:0] stat_env_1;
    reg [15:0] stat_env_2;  
    reg [15:0] stat_env_3;
  
    reg [19:0] stat_phase_0;
    reg [19:0] stat_phase_1;
    reg [19:0] stat_phase_2;
    reg [19:0] stat_phase_3;

    reg curr_error;
    reg [2:0] curr_stat;
	reg [7:0] stat_start;
	reg [7:0] stat_wr;    
	reg [7:0] stat_idle;
	

// axi domain

	localparam STAT_NONE = 2'b00;
	localparam STAT_A = 2'b01;
	localparam STAT_B = 2'b10;
	localparam STAT_COMP = 2'b11;
	
    wire [6:0] axi_pend;
    wire [6:0] axi_avail;
    wire [19:0] axi_pos [0:6];
    reg [6:0] axi_get;
    wire [6:0] axi_stat_active;
    wire [127:0] axi_stat_data [0:6];
	
	reg [1:0] axi_state_01;
	reg [1:0] axi_state_23;
	reg [1:0] axi_state_45;
	reg [1:0] axi_state_6;
	
	reg [19:0] axi_diff_01;
	reg [19:0] axi_diff_23;
	reg [19:0] axi_diff_45;

	reg axi_ok_01;
	reg axi_ok_23;
	reg axi_ok_45;
	reg axi_ok_6;
	
	reg axi_ind_01;
	reg axi_ind_23;
	reg axi_ind_45;

	reg [1:0] axi_state_03;
	reg [1:0] axi_state_46;

	reg [19:0] axi_diff_03;
	reg [19:0] axi_diff_46;

	reg axi_ok_03;
	reg axi_ok_46;

	reg [1:0] axi_ind_03;
	reg [1:0] axi_ind_46;

	reg [1:0] axi_state;
	reg [19:0] axi_diff;
	reg axi_ok;
	reg [2:0] axi_ind;

	reg [2:0] axi_curr_ind;
	reg axi_stat_prepare;
	reg axi_stat_run;
	reg axi_stat_wr;
	reg axi_wr_1;
	reg axi_wr_2;

    reg axi_part;
    reg axi_is_header;
    reg axi_has_space;
    reg [8:0] axi_margin;
    reg [13:0] axi_space;
    reg [255:0] axi_curr_data;

    
	reg [63:0] hdr_sample;
	reg [7:0] hdr_blocks;
	reg [7:0] hdr_flags;
	reg [15:0] hdr_size;
	reg [31:0] hdr_freq;
	reg [15:0] hdr_angle;
	reg [15:0] hdr_doa_error;
	reg [15:0] hdr_max_env;
	reg [15:0] hdr_max_pos;
	reg [15:0] hdr_env_mean;
	reg [15:0] hdr_env_std;
	reg [15:0] hdr_phase_std;
	reg [15:0] hdr_freq_std;
	
	reg [15:0] c_env_0;
	reg [15:0] c_env_1;
	reg [15:0] c_env_2;
	reg [15:0] c_env_3;
	reg [15:0] c_env_4;
	reg [15:0] c_env_5;
	reg [15:0] c_env_6;
	reg [15:0] c_env_7;


	
    clk_wiz_stat clk_wiz_stat_i (
       .clk_in1(pl_clk) ,              // input clk_in1
       .clk_out1(stat_clk_0_raw),     // output clk_out1
       .clk_out2(stat_clk_1_raw),     // output clk_out2
       .clk_out3(stat_clk_2_raw),     // output clk_out3
       .clk_out4(stat_clk_3_raw),     // output clk_out4
       .clk_out5(stat_clk_4_raw),     // output clk_out5
       .clk_out6(stat_clk_5_raw),     // output clk_out6
       .clk_out7(stat_clk_6_raw)      // output clk_out7
    );

	BUFG stat_clk_0_i (
		.I			(stat_clk_0_raw),
		.O			(stat_clk_0));

	BUFG stat_clk_1_i (
		.I			(stat_clk_1_raw),
		.O			(stat_clk_1));

	BUFG stat_clk_2_i (
		.I			(stat_clk_2_raw),
		.O			(stat_clk_2));

	BUFG stat_clk_3_i (
		.I			(stat_clk_3_raw),
		.O			(stat_clk_3));

	BUFG stat_clk_4_i (
		.I			(stat_clk_4_raw),
		.O			(stat_clk_4));

	BUFG stat_clk_5_i (
		.I			(stat_clk_5_raw),
		.O			(stat_clk_5));

	BUFG stat_clk_6_i (
		.I			(stat_clk_6_raw),
		.O			(stat_clk_6));

    fifo_comp_ana fifo_ana_i (
        .rst(reset_int),              // input wire rst
        .wr_clk(fifo_clk),            // input wire wr_clk
        .rd_clk(clk),                 // input wire rd_clk
        .din(ana_in_data),            // input wire [70 : 0] din
        .wr_en(ana_wr),               // input wire wr_en
        .rd_en(ana_rd | ana_drop),    // input wire rd_en
        .dout(ana_out_data),          // output wire [70 : 0] dout
        .empty(ana_empty)             // output wire empty
    );

    fifo_comp_raw fifo_raw_i (
        .rst(reset_int),               // input wire rst
        .wr_clk(fifo_clk),             // input wire wr_clk
        .rd_clk(clk),                  // input wire rd_clk
        .din(raw_in_data),             // input wire [127 : 0] din
        .wr_en(raw_wr),                // input wire wr_en
        .rd_en(raw_rd),                // input wire rd_en
        .dout(raw_out_1),              // output wire [127 : 0] dout
        .empty(raw_empty)              // output wire empty
    );

    morlet_to_phase_env phase_env_i_0 (
        .clk(clk),                               // input wire aclk
        .active(raw_run),
        .re({re_0, 8'h00}),
        .im({im_0, 8'h00}),
        .valid(valid[0]),
        .env(env_0),
        .phase(phase_0)
    );

    morlet_to_phase_env phase_env_i_1 (
        .clk(clk),                               // input wire aclk
        .active(raw_run),
        .re({re_1, 8'h00}),
        .im({im_1, 8'h00}),
        .valid(valid[1]),
        .env(env_1),
        .phase(phase_1)
    );

    morlet_to_phase_env phase_env_i_2 (
        .clk(clk),                               // input wire aclk
        .active(raw_run),
        .re({re_2, 8'h00}),
        .im({im_2, 8'h00}),
        .valid(valid[2]),
        .env(env_2),
        .phase(phase_2)
    );

    morlet_to_phase_env phase_env_i_3 (
        .clk(clk),                               // input wire aclk
        .active(raw_run),
        .re({re_3, 8'h00}),
        .im({im_3, 8'h00}),
        .valid(valid[3]),
        .env(env_3),
        .phase(phase_3)
    );

    comp_burst burst_0(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[0]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[0]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[0]),
        .axi_avail(axi_avail[0]),
        .axi_sample(axi_pos[0]),
        .axi_get(axi_get[0]),
        .axi_wr(axi_stat_active[0]),
        .axi_data(axi_stat_data[0]),
        .clk(stat_clk_0),
        .reset(stat_reset_0),
        .idle(stat_idle_in_0)
    );

    comp_burst burst_1(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[1]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[1]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[1]),
        .axi_avail(axi_avail[1]),
        .axi_sample(axi_pos[1]),
        .axi_get(axi_get[1]),
        .axi_wr(axi_stat_active[1]),
        .axi_data(axi_stat_data[1]),
        .clk(stat_clk_1),
        .reset(stat_reset_1),
        .idle(stat_idle_in_1)
    );

    comp_burst burst_2(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[2]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[2]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[2]),
        .axi_avail(axi_avail[2]),
        .axi_sample(axi_pos[2]),
        .axi_get(axi_get[2]),
        .axi_wr(axi_stat_active[2]),
        .axi_data(axi_stat_data[2]),
        .clk(stat_clk_2),
        .reset(stat_reset_2),
        .idle(stat_idle_in_2)
    );

    comp_burst burst_3(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[3]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[3]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[3]),
        .axi_avail(axi_avail[3]),
        .axi_sample(axi_pos[3]),
        .axi_get(axi_get[3]),
        .axi_wr(axi_stat_active[3]),
        .axi_data(axi_stat_data[3]),
        .clk(stat_clk_3),
        .reset(stat_reset_3),
        .idle(stat_idle_in_3)
    );

    comp_burst burst_4(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[4]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[4]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[4]),
        .axi_avail(axi_avail[4]),
        .axi_sample(axi_pos[4]),
        .axi_get(axi_get[4]),
        .axi_wr(axi_stat_active[4]),
        .axi_data(axi_stat_data[4]),
        .clk(stat_clk_4),
        .reset(stat_reset_4),
        .idle(stat_idle_in_4)
    );

    comp_burst burst_5(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[5]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[5]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[5]),
        .axi_avail(axi_avail[5]),
        .axi_sample(axi_pos[5]),
        .axi_get(axi_get[5]),
        .axi_wr(axi_stat_active[5]),
        .axi_data(axi_stat_data[5]),
        .clk(stat_clk_5),
        .reset(stat_reset_5),
        .idle(stat_idle_in_5)
    );

    comp_burst burst_6(
        .config_clk(config_clk),
        .config_wr(local_config_wr),
        .config_adr(local_config_adr),
        .config_data(local_config_data),
        .rt_clk(clk),
        .rt_reset(reset_int),
        .rt_start(stat_start[6]),
        .rt_sample(stat_sample),
        .rt_freq(stat_freq),
        .rt_angle(stat_angle),
        .rt_doa_error(stat_doa_error),
        .rt_wr(stat_wr[6]),    
        .rt_env_0(stat_env_0), 
        .rt_env_1(stat_env_1), 
        .rt_env_2(stat_env_2), 
        .rt_env_3(stat_env_3), 
        .rt_phase_0(stat_phase_0),
        .rt_phase_1(stat_phase_1),
        .rt_phase_2(stat_phase_2),
        .rt_phase_3(stat_phase_3),
        .axi_clk(axi_clk),
        .axi_pend(axi_pend[6]),
        .axi_avail(axi_avail[6]),
        .axi_sample(axi_pos[6]),
        .axi_get(axi_get[6]),
        .axi_wr(axi_stat_active[6]),
        .axi_data(axi_stat_data[6]),
        .clk(stat_clk_6),
        .reset(stat_reset_6),
        .idle(stat_idle_in_6)
    );


/*
	ila_1 ila_i (
		.clk(clk),                    // input wire clk
		.probe0(ana_trig),            // input wire [0:0]  probe3
		.probe1(ana_empty),           // input wire [0:0]  probe3
		.probe2(ana_rd),              // input wire [0:0]  probe3
		.probe3(run),                 // input wire [0:0]  probe3
		.probe4(size),                // input wire [8:0]  probe3
		.probe5(count),               // input wire [8:0]  probe3
		.probe6(valid),               // input wire [3:0]  probe3
		.probe7(curr_error),          // input wire [0:0]  probe3
		.probe8(curr_stat),           // input wire [2:0]  probe3
		.probe9(stat_start),          // input wire [6:0]  probe3
		.probe10(stat_wr),             // input wire [6:0]  probe3
		.probe11(stat_idle)            // input wire [6:0]  probe3
	);

	ila_5 ila_axi (
		.clk(axi_clk),                // input wire clk
		.probe0(axi_pend),            // input wire [6:0]  probe3
		.probe1(axi_avail),           // input wire [6:0]  probe3
		.probe2(axi_get),             // input wire [6:0]  probe3
		.probe3(axi_stat_active),     // input wire [6:0]  probe3
		.probe4(axi_ok),              // input wire [0:0]  probe3
		.probe5(axi_ind),             // input wire [2:0]  probe3
		.probe6(axi_curr_ind),        // input wire [2:0]  probe3
		.probe7(axi_pending),         // input wire [0:0]  probe3
		.probe8(axi_timestamp),       // input wire [21:0]  probe3
		.probe9(axi_stat_prepare),    // input wire [0:0]  probe3
		.probe10(axi_stat_run),       // input wire [0:0]  probe3
		.probe11(axi_stat_wr),        // input wire [0:0]  probe3
		.probe12(axi_part),           // input wire [0:0]  probe3
		.probe13(axi_is_header),      // input wire [0:0]  probe3
		.probe14(axi_has_space),      // input wire [0:0]  probe3
		.probe15(axi_space),          // input wire [13:0]  probe3
		.probe16(axi_margin),         // input wire [8:0]  probe3
		.probe17(axi_empty),          // input wire [0:0]  probe3
		.probe18(axi_full),           // input wire [0:0]  probe3
		.probe19(axi_rd),             // input wire [0:0]  probe3
		.probe20(axi_wr),              // input wire [0:0]  probe3
		.probe21(hdr_sample),         // input wire [63:0]  probe3
		.probe22(hdr_blocks),         // input wire [7:0]  probe3
		.probe23(hdr_flags),          // input wire [7:0]  probe3
		.probe24(hdr_size),           // input wire [15:0]  probe3
		.probe25(hdr_freq),           // input wire [31:0]  probe3
		.probe26(hdr_angle),          // input wire [15:0]  probe3
		.probe27(hdr_doa_error),      // input wire [15:0]  probe3
		.probe28(hdr_max_env),        // input wire [15:0]  probe3
		.probe29(hdr_max_pos),        // input wire [15:0]  probe3
		.probe30(hdr_env_mean),       // input wire [15:0]  probe3
		.probe31(hdr_env_std),        // input wire [15:0]  probe3
		.probe32(hdr_phase_std),      // input wire [15:0]  probe3
		.probe33(hdr_freq_std),       // input wire [15:0]  probe3
		.probe34(axi_stat_data[0]),   // input wire [127:0]  probe3
		.probe35(axi_stat_data[1]),   // input wire [127:0]  probe3
		.probe36(c_env_0),              // input wire [15:0]  probe3
		.probe37(c_env_1),              // input wire [15:0]  probe3
		.probe38(c_env_2),              // input wire [15:0]  probe3
		.probe39(c_env_3),              // input wire [15:0]  probe3
		.probe40(c_env_4),              // input wire [15:0]  probe3
		.probe41(c_env_5),              // input wire [15:0]  probe3
		.probe42(c_env_6),              // input wire [15:0]  probe3
		.probe43(c_env_7)               // input wire [15:0]  probe3
	);
*/	


generate
  begin : comp_ana

	always @(posedge config_clk) 
	begin
        local_config_wr <= config_wr;
        local_config_adr <= config_adr;
        local_config_data <= config_data;
    end

	always @(posedge stat_clk_0) 
	begin
		stat_0_reset_1 <= reset_int;
		stat_0_reset_2 <= stat_0_reset_1;
		stat_reset_0 <= stat_0_reset_2;
	end

	always @(posedge stat_clk_1) 
	begin
		stat_1_reset_1 <= reset_int;
		stat_1_reset_2 <= stat_1_reset_1;
		stat_reset_1 <= stat_1_reset_2;
	end

	always @(posedge stat_clk_2) 
	begin
		stat_2_reset_1 <= reset_int;
		stat_2_reset_2 <= stat_2_reset_1;
		stat_reset_2 <= stat_2_reset_2;
	end

	always @(posedge stat_clk_3) 
	begin
		stat_3_reset_1 <= reset_int;
		stat_3_reset_2 <= stat_3_reset_1;
		stat_reset_3 <= stat_3_reset_2;
	end

	always @(posedge stat_clk_4) 
	begin
		stat_4_reset_1 <= reset_int;
		stat_4_reset_2 <= stat_4_reset_1;
		stat_reset_4 <= stat_4_reset_2;
	end

	always @(posedge stat_clk_5) 
	begin
		stat_5_reset_1 <= reset_int;
		stat_5_reset_2 <= stat_5_reset_1;
		stat_reset_5 <= stat_5_reset_2;
	end

	always @(posedge stat_clk_6) 
	begin
		stat_6_reset_1 <= reset_int;
		stat_6_reset_2 <= stat_6_reset_1;
		stat_reset_6 <= stat_6_reset_2;
	end

	always @(posedge stat_clk_0) 
	begin
	    stat_idle_sync_0 <= stat_idle_in_0;
	end
	
	always @(posedge clk) 
	begin
		stat_0_idle_1 <= stat_idle_sync_0;
		stat_0_idle_2 <= stat_0_idle_1;
		stat_idle[0] <= stat_0_idle_2 & !stat_wr[0] & !stat_start[0];
	end

	always @(posedge stat_clk_1) 
	begin
	    stat_idle_sync_1 <= stat_idle_in_1;
	end
	
	always @(posedge clk) 
	begin
		stat_1_idle_1 <= stat_idle_sync_1;
		stat_1_idle_2 <= stat_1_idle_1;
		stat_idle[1] <= stat_1_idle_2 & !stat_wr[1] & !stat_start[1];
	end

	always @(posedge stat_clk_2) 
	begin
	    stat_idle_sync_2 <= stat_idle_in_2;
	end
	
	always @(posedge clk) 
	begin
		stat_2_idle_1 <= stat_idle_sync_2;
		stat_2_idle_2 <= stat_2_idle_1;
		stat_idle[2] <= stat_2_idle_2 & !stat_wr[2] & !stat_start[2];
	end

	always @(posedge stat_clk_3) 
	begin
	    stat_idle_sync_3 <= stat_idle_in_3;
	end
	
	always @(posedge clk) 
	begin
		stat_3_idle_1 <= stat_idle_sync_3;
		stat_3_idle_2 <= stat_3_idle_1;
		stat_idle[3] <= stat_3_idle_2 & !stat_wr[3] & !stat_start[3];
	end

	always @(posedge stat_clk_4) 
	begin
	    stat_idle_sync_4 <= stat_idle_in_4;
	end
	
	always @(posedge clk) 
	begin
		stat_4_idle_1 <= stat_idle_sync_4;
		stat_4_idle_2 <= stat_4_idle_1;
		stat_idle[4] <= stat_4_idle_2 & !stat_wr[4] & !stat_start[4];
	end

	always @(posedge stat_clk_5) 
	begin
	    stat_idle_sync_5 <= stat_idle_in_5;
	end
	
	always @(posedge clk) 
	begin
		stat_5_idle_1 <= stat_idle_sync_5;
		stat_5_idle_2 <= stat_5_idle_1;
		stat_idle[5] <= stat_5_idle_2 & !stat_wr[5] & !stat_start[5];
	end

	always @(posedge stat_clk_6) 
	begin
	    stat_idle_sync_6 <= stat_idle_in_6;
	end
	
	always @(posedge clk) 
	begin
		stat_6_idle_1 <= stat_idle_sync_6;
		stat_6_idle_2 <= stat_6_idle_1;
		stat_idle[6] <= stat_6_idle_2 & !stat_wr[6] & !stat_start[6];
	end

	always @(posedge fifo_clk) 
    begin
		if (fifo_active)
		begin
			raw_in_data[63:0] <= fifo_re;
            raw_in_data[127:64] <= fifo_im;
            raw_wr <= 1;
		end
		else
            raw_wr <= 0;
    end

    always @(posedge fifo_clk) 
    begin
	   if (fifo_burst)
       begin
            ana_in_data[15:0] <= fifo_sample;
            ana_in_data[24:16] <= fifo_size;
            ana_in_data[44:25] <= fifo_freq;
            ana_in_data[60:45] <= fifo_angle;
            ana_in_data[70:61] <= fifo_doa_error;
            ana_wr <= 1;
       end
       else
            ana_wr <= 0;
    end

    always @(posedge clk) 
    begin
	   if (raw_empty)
	   begin
	       raw_delay <= 5'b11111;
           raw_rd <= 0;
       end
	   else
	   begin
	       if (raw_delay)
	       begin
	           raw_rd <= 0;
	           raw_delay <= raw_delay - 1;
	       end
	       else
	           raw_rd <= 1;
       end
    end

    always @(posedge clk) 
    begin
        raw_out_2 <= raw_out_1;
        raw_out_data <= raw_out_2;
    end

    always @(posedge clk) 
	begin
        if (raw_rd & (!raw_empty))
        begin
            raw_run <= 1;

            re_0 <= raw_re[15:0];
            re_1 <= raw_re[31:16];
            re_2 <= raw_re[47:32];
            re_3 <= raw_re[63:48];

            im_0 <= raw_im[15:0];
            im_1 <= raw_im[31:16];
            im_2 <= raw_im[47:32];
            im_3 <= raw_im[63:48];
        end
        else
            raw_run <= 0;
	end

    always @(posedge clk) 
    begin
		if (valid)
			raw_sample <= raw_sample + 1;
		else
			raw_sample <= 0;
	end

    always @(posedge clk) 
    begin
		if (valid)
        begin
            sample_counter_0 <= sample_counter_0 + 1;
            if (sample_counter_0 == 16'hFFFE)
                sample_ov_0 <= 1;
            else
                sample_ov_0 <= 0;
        end
        else
        begin
            sample_counter_0 <= 0;
            sample_ov_0 <= 0;
        end
    end

    always @(posedge clk) 
    begin
		if (valid)
        begin
            if (sample_ov_0)
                sample_counter_1 <= sample_counter_1 + 1;
            else
            begin
                if (sample_counter_1 == 16'hFFFF)
                    sample_ov_1 <= 1;
                else
                    sample_ov_1 <= 0;
            end
        end
        else
        begin
            sample_counter_1 <= 0;
            sample_ov_1 <= 0;
        end
    end

    always @(posedge clk) 
    begin
		if (valid)
        begin
            if (sample_ov_0 & sample_ov_1)
                sample_counter_2 <= sample_counter_2 + 1;
            else
            begin
                if (sample_counter_2 == 16'hFFFF)
                    sample_ov_2 <= 1;
                else
                    sample_ov_2 <= 0;
            end
        end
        else
        begin
            sample_counter_2 <= 0;
            sample_ov_2 <= 0;
        end
    end

    always @(posedge clk) 
    begin
		if (valid)
        begin
            if (sample_ov_0 & sample_ov_1 & sample_ov_2)
                sample_counter_3 <= sample_counter_3 + 1;
        end
        else
            sample_counter_3 <= 0;
    end
                    
    always @(posedge clk) 
	begin
        reset_int <= reset;
    end

    always @(posedge clk) 
	begin
        if (valid)
        begin
            if (curr_sample == raw_sample)
                ana_trig <= 1;
            else
                ana_trig <= 0;
        end
        else
            ana_trig <= 0;
    end

    // The start of a burst is found by comparing for equality. Discard a burst that is already in the
    // past (for at least 8 clocks, so that the last one has left the FIFO), it would wait forever.
    always @(posedge clk) 
	begin
        ana_late <= valid[0] & !ana_empty & ana_diff[15] & !ana_trig & !ana_rd & !ana_drop;

        if (ana_late & !ana_drop)
            late_count <= late_count + 1;
        else
            late_count <= 0;

        ana_drop <= ana_late & !ana_drop & (late_count == 7);
    end

    always @(posedge clk) 
	begin
        if (ana_trig & !ana_empty)
        begin
     	    curr_error <= 0;
	        casex (stat_idle)
	            7'bxxxxxx1 : curr_stat <= 0;
	            7'bxxxxx10 : curr_stat <= 1;
	            7'bxxxx100 : curr_stat <= 2;
	            7'bxxx1000 : curr_stat <= 3;
	            7'bxx10000 : curr_stat <= 4;
	            7'bx100000 : curr_stat <= 5;
	            7'b1000000 : curr_stat <= 6;
	            default: curr_error <= 1;
    	    endcase
    	end
    end
    
    always @(posedge clk) 
	begin
		if (curr_error)
            stat_start <= 0;
		else
		begin
			if (count == 1)
			begin
				stat_sample <= {pend_cont, pend_sample[60:0]};    // bit 61 is the continuous flag
				stat_freq <= pend_freq;
				stat_angle <= pend_angle;
				stat_doa_error <= pend_doa_error;
				stat_start[curr_stat] <= 1;
			end
			else
				stat_start <= 0;
		end
	end

    always @(posedge clk) 
	begin
        if (ana_trig & !ana_empty)
        begin
            ana_rd <= 1;
            run <= 1;
            size <= ana_out_data[24:16];
            if (curr_cont & ana_out_data[24])
                count <= 9'd256;
            else
                count <= ana_out_data[24:16];
            stat_wr <= 0;
			
            pend_sample <= {sample_counter_3, sample_counter_2, sample_counter_1, sample_counter_0};
            pend_freq <= ana_out_data[44:25];
            pend_angle <= ana_out_data[60:45];
            pend_doa_error <= ana_out_data[70:61];
        end
        else
        begin
            ana_rd <= 0;
			
			if (curr_error)
			begin
                run <= 0;
                stat_wr <= 0;
                count <= 0;
			end
			else
			begin
				if (count)
				begin
					count <= count - 1;
					stat_wr[curr_stat] <= 1;

					stat_env_0 <= env_0;
					stat_env_1 <= env_1;
					stat_env_2 <= env_2;
					stat_env_3 <= env_3;

					stat_phase_0 <= phase_0;
					stat_phase_1 <= phase_1;
					stat_phase_2 <= phase_2;
					stat_phase_3 <= phase_3;                        
				end
				else
				begin
					run <= 0;
					stat_wr <= 0;
					count <= 0;
				end
            end
        end
	end

    // ana_trig is one clock after the compare, so head_cont belongs to the same burst
    always @(posedge clk) 
	begin
        head_cont <= (ana_out_data[24:20] == 5'b11111);
	end

    // Uses the monitor counter, because it also runs when all statistics units are busy
    always @(posedge clk) 
	begin
        if (reset_int)
        begin
            pend_cont <= 0;
            cont_gap <= 0;
        end
        else
        begin
            if (ana_trig & !ana_empty)
                pend_cont <= curr_cont;

            if (mon_count)
                cont_gap <= 0;
            else
                if (!cont_gap[5])
                    cont_gap <= cont_gap + 1;
        end
	end

    // Monitor output. It has its own counter, because pulses are also reported when
    // all statistics units are busy (curr_error).
    always @(posedge clk) 
	begin
        mon_active <= valid[0];

        if (reset_int)
        begin
            mon_count <= 0;
            mon_pulse <= 0;
        end
        else
        begin
            if (ana_trig & !ana_empty)
            begin
                mon_count <= ana_out_data[24:16];
                mon_pulse <= 0;
            end
            else
            begin
                if (mon_count)
                begin
                    mon_count <= mon_count - 1;
                    mon_pulse <= 1;
                    mon_env_0 <= env_0;
                    mon_env_1 <= env_1;
                    mon_env_2 <= env_2;
                    mon_env_3 <= env_3;
                    mon_angle <= pend_angle;
                    mon_freq <= pend_freq;
                end
                else
                    mon_pulse <= 0;
            end
        end
	end

    always @(posedge axi_clk) 
	begin
		case (axi_pend[1:0])
			2'b00: axi_state_01 <= STAT_NONE;
			2'b01: axi_state_01 <= STAT_A;
			2'b10: axi_state_01 <= STAT_B;
			2'b11:
			begin
				axi_state_01 <= STAT_COMP;
				axi_diff_01 <= axi_pos[1] - axi_pos[0];
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		case (axi_pend[3:2])
			2'b00: axi_state_23 <= STAT_NONE;
			2'b01: axi_state_23 <= STAT_A;
			2'b10: axi_state_23 <= STAT_B;
			2'b11:
			begin
				axi_state_23 <= STAT_COMP;
				axi_diff_23 <= axi_pos[3] - axi_pos[2];
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		case (axi_pend[5:4])
			2'b00: axi_state_45 <= STAT_NONE;
			2'b01: axi_state_45 <= STAT_A;
			2'b10: axi_state_45 <= STAT_B;
			2'b11:
			begin
				axi_state_45 <= STAT_COMP;
				axi_diff_45 <= axi_pos[5] - axi_pos[4];
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		if (axi_pend[6])
			axi_state_6 <= STAT_A;
		else
			axi_state_6 <= STAT_NONE;
	end

    always @(posedge axi_clk) 
	begin
		axi_ok_01 <= 1;

		case (axi_state_01)
			STAT_NONE: axi_ok_01 <= 0;
			STAT_A: axi_ind_01 <= 0;
			STAT_B: axi_ind_01 <= 1;
			STAT_COMP: axi_ind_01 <= axi_diff_01[19];
		endcase
	end

    always @(posedge axi_clk) 
	begin
		axi_ok_23 <= 1;
		
		case (axi_state_23)
			STAT_NONE: axi_ok_23 <= 0;
			STAT_A: axi_ind_23 <= 0;
			STAT_B: axi_ind_23 <= 1;
			STAT_COMP: axi_ind_23 <= axi_diff_23[19];
		endcase
	end

    always @(posedge axi_clk) 
	begin
		axi_ok_45 <= 1;
		
		case (axi_state_45)
			STAT_NONE: axi_ok_45 <= 0;
			STAT_A: axi_ind_45 <= 0;
			STAT_B: axi_ind_45 <= 1;
			STAT_COMP: axi_ind_45 <= axi_diff_45[19];
		endcase
	end

    always @(posedge axi_clk) 
	begin
 	    if (axi_state_6 == STAT_NONE)
    		axi_ok_6 <= 0;
        else
            axi_ok_6 <= 1;
	end

    always @(posedge axi_clk) 
	begin
		case ({axi_ok_23, axi_ok_01})
			2'b00: axi_state_03 <= STAT_NONE;
			2'b01: axi_state_03 <= STAT_A;
			2'b10: axi_state_03 <= STAT_B;
			2'b11:
			begin
				axi_state_03 <= STAT_COMP;
				axi_diff_03 <=  axi_pos[2 + axi_ind_23] - axi_pos[axi_ind_01];
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		case ({axi_ok_6, axi_ok_45})
			2'b00: axi_state_46 <= STAT_NONE;
			2'b01: axi_state_46 <= STAT_A;
			2'b10: axi_state_46 <= STAT_B;
			2'b11:
			begin
				axi_state_46 <= STAT_COMP;
				axi_diff_46 <=  axi_pos[6] - axi_pos[4 + axi_ind_45];
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		axi_ok_03 <= 1;
		
		case (axi_state_03)
			STAT_NONE: axi_ok_03 <= 0;
			STAT_A: axi_ind_03 <= {1'b0, axi_ind_01};
			STAT_B: axi_ind_03 <= {1'b1, axi_ind_23};
			STAT_COMP: 
			begin
				if (axi_diff_03[19])
					axi_ind_03 <= {1'b1, axi_ind_23};
				else
					axi_ind_03 <= {1'b0, axi_ind_01};
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		axi_ok_46 <= 1;
		
	    case (axi_state_46)
			STAT_NONE: axi_ok_46 <= 0;
			STAT_A: axi_ind_46 <= {1'b0, axi_ind_45};
			STAT_B: axi_ind_46 <= 2'b10;
			STAT_COMP: 
			begin
				if (axi_diff_46[19])
					axi_ind_46 <= 2'b10;
				else
					axi_ind_46 <= {1'b0, axi_ind_45};
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		case ({axi_ok_46, axi_ok_03})
			2'b00: axi_state <= STAT_NONE;
			2'b01: axi_state <= STAT_A;
			2'b10: axi_state <= STAT_B;
			2'b11:
			begin
				axi_state <= STAT_COMP;
				axi_diff <=  axi_pos[4 + axi_ind_46] - axi_pos[axi_ind_03];
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
		axi_ok <= 1;
		case (axi_state)
			STAT_NONE: axi_ok <= 0;
			STAT_A: axi_ind <= {1'b0, axi_ind_03};
			STAT_B: axi_ind <= {1'b1, axi_ind_46};
			STAT_COMP: 
			begin
				if (axi_diff[19])
					axi_ind <= {1'b1, axi_ind_46};
				else
					axi_ind <= {1'b0, axi_ind_03};
			end
		endcase
	end

    always @(posedge axi_clk) 
	begin
        if (axi_ok)
	    begin
	        axi_pending <= 1;
	        axi_timestamp <= {axi_pos[axi_ind], 2'b00};
        end
        else
            axi_pending <= 0;
	end

    always @(posedge axi_clk) 
	begin
	    if (axi_stat_prepare)
	    begin
	        axi_stat_prepare <= 0;
	        axi_stat_run <= 1;
		    axi_get <= 0;
	        axi_part <= 0;
	        axi_is_header <= 1;
	    end
	    else
	    begin 
            if (axi_stat_run)
	        begin
	            axi_part <= !axi_part;
	            if (axi_part)
    			    axi_is_header <= 0;

			    if (!axi_stat_active[axi_curr_ind])
				    axi_stat_run <= 0;
	        end
	        else
	        begin
    	        if (axi_ok)
	            begin
    	            if (axi_avail[axi_ind])
    	            begin
    	                axi_stat_prepare <= 1;
            	        axi_get[axi_ind] <= 1;
            	        axi_part <= 0;
             	        axi_curr_ind <= axi_ind;
            	    end
    	        end
    	        else
    	        begin
    	            axi_stat_prepare <= 0;
    	            axi_get <= 0;
    	        end
            end
	    end
    end

    always @(posedge axi_clk) 
	begin
	    axi_wr_1 <= axi_wr;
	    axi_wr_2 <= axi_wr_1;
	end

    always @(posedge axi_clk) 
	begin
	    case ({axi_empty, axi_rd, axi_wr_2})
	       3'b000 : ;
	       3'b001 : axi_space <= axi_space - 1;
	       3'b010 : if (axi_space != 14'h3FFF) axi_space <= axi_space + 1;
	       3'b011 : ;
	       3'b100 : axi_space <= 14'h3FFF;
	       3'b101 : axi_space <= 14'h3FFF;
	       3'b110 : axi_space <= 14'h3FFF;
	       3'b111 : axi_space <= 14'h3FFF;
	    endcase
	end

    always @(posedge axi_clk) 
	begin
	    if (axi_stat_run)
	    begin
	        if (axi_part)
	            axi_curr_data[255:128] <= axi_stat_data[axi_curr_ind];
	        else
	            axi_curr_data[127:0] <= axi_stat_data[axi_curr_ind];

	        if (axi_is_header)
	        begin
	            if (axi_part)
                begin
                    if (axi_full)
                    begin
                        axi_stat_wr <= 0;
                        axi_has_space <= 0;
                    end
                    else
                    begin
                        axi_stat_wr <= 1;

                        if (axi_margin[8])
                        begin
                            axi_has_space <= 0;
                            axi_curr_data[71:64] <= 0;    // No room for the samples, size is kept
                        end
                        else
                            axi_has_space <= 1;
                    end
                end
	            else
	            begin
	                if (axi_space[13:8] == 6'b000000)
    	                axi_margin <= axi_space[8:0] - {1'b00, axi_stat_data[axi_curr_ind][71:64]} - 1;
	                else 
	                    axi_margin <= 0;
    	        end
	        end
	        else
    	        axi_stat_wr <= axi_has_space & axi_part;
	    end
	    else
	        axi_stat_wr <= 0;
	end

    always @(posedge axi_clk) 
	begin
		if (axi_curr_data[79])
		begin
	        hdr_sample <= axi_curr_data[63:0];
	        hdr_blocks <= axi_curr_data[71:64];
			hdr_flags <= axi_curr_data[79:72];
			hdr_size <= axi_curr_data[95:80];
			hdr_angle <= axi_curr_data[111:96];
			hdr_doa_error <= axi_curr_data[127:112];
			hdr_freq <= axi_curr_data[159:128];
			hdr_max_env <= axi_curr_data[175:160];
			hdr_max_pos <= axi_curr_data[191:176];
			hdr_env_mean <= axi_curr_data[207:192];				
			hdr_env_std <= axi_curr_data[223:208];				
			hdr_phase_std <= axi_curr_data[239:224];				
			hdr_freq_std <= axi_curr_data[255:240];
		end
    	else
	   	begin
		    c_env_0 <= axi_curr_data[15:0];
	   		c_env_1 <= axi_curr_data[47:32];
			c_env_2 <= axi_curr_data[79:64];
			c_env_3 <= axi_curr_data[111:96];
		    c_env_4 <= axi_curr_data[143:128];
	   		c_env_5 <= axi_curr_data[175:160];
			c_env_6 <= axi_curr_data[207:192];
			c_env_7 <= axi_curr_data[239:224];
		end
    end

    always @(posedge axi_clk) 
	begin
	    if (axi_stat_wr)
	    begin
	        axi_wr <= 1;
	        axi_data <= axi_curr_data;
	    end
	    else
	        axi_wr <= 0;
	end

  end
    
endgenerate

endmodule
