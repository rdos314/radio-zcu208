`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Module Name: comp_dac
// Description: Sends the composite signal of one of the bands to the DAC, so it can be
//              measured with an oscilloscope. Four samples per clock, 2 GSPS.
//
// comp_low and comp_high have clocks from another PLL than the DAC, and the one of
// comp_high is inverted. All of them have the same frequency (500 MHz from pl_clk), so
// each band has a small FIFO that is written and read at every clock. It is read when a
// few words are in it, and starts again if it ever becomes empty.
//
// The composites are 0 when there are no samples, so dac_valid is always 1.
//
// Configuration (config_clk, the low band strobe is used):
//   13 : DAC_BAND     0 = low band (also after reset), 1 = high band
//
// The clock domain crossings are XPM macros, which bring their own constraints.
//////////////////////////////////////////////////////////////////////////////////

module comp_dac(
    input wire low_clk,
    input wire low_reset,
    input wire [63:0] low_comp,

    input wire high_clk,
    input wire high_reset,
    input wire [63:0] high_comp,

    input wire config_clk,
    input wire config_wr,
    input wire [7:0] config_adr,
    input wire [31:0] config_data,

    input wire dac_clk,
    output reg [63:0] dac_data,
    output wire dac_valid
);

    localparam [7:0] CONFIG_DAC_BAND = 8'd13;

    reg band = 0;
    wire dac_band;

    wire [63:0] low_data;
    wire [63:0] high_data;

    assign dac_valid = 1'b1;

    always @(posedge config_clk)
    begin
        if (config_wr && config_adr == CONFIG_DAC_BAND)
            band <= config_data[0];
    end

    xpm_cdc_single #(
        .DEST_SYNC_FF(3),
        .SRC_INPUT_REG(1)
    ) band_cdc_i (
        .src_clk(config_clk),
        .src_in(band),
        .dest_clk(dac_clk),
        .dest_out(dac_band)
    );

    comp_dac_fifo low_fifo_i (
        .wr_clk(low_clk),
        .wr_reset(low_reset),
        .wr_data(low_comp),
        .rd_clk(dac_clk),
        .rd_data(low_data)
    );

    comp_dac_fifo high_fifo_i (
        .wr_clk(high_clk),
        .wr_reset(high_reset),
        .wr_data(high_comp),
        .rd_clk(dac_clk),
        .rd_data(high_data)
    );

    always @(posedge dac_clk)
        dac_data <= dac_band ? high_data : low_data;

endmodule


// Moves a word per clock between two clocks with the same frequency and unknown phase
module comp_dac_fifo(
    input wire wr_clk,
    input wire wr_reset,
    input wire [63:0] wr_data,

    input wire rd_clk,
    output reg [63:0] rd_data       // 0 when there is nothing to read
);

    reg reset = 1;
    reg [63:0] data;
    wire full;
    wire wr_busy;

    wire [63:0] fifo_data;
    wire empty;
    wire rd_busy;
    reg [2:0] wait_cnt = 0;
    reg run = 0;
    reg valid = 0;
    wire rd_en = run & ~empty & ~rd_busy;

    always @(posedge wr_clk)
    begin
        reset <= wr_reset;
        data <= wr_data;
    end

    xpm_fifo_async #(
        .FIFO_MEMORY_TYPE("distributed"),
        .FIFO_WRITE_DEPTH(32),
        .WRITE_DATA_WIDTH(64),
        .READ_DATA_WIDTH(64),
        .READ_MODE("std"),
        .FIFO_READ_LATENCY(1),
        .CDC_SYNC_STAGES(3),
        .USE_ADV_FEATURES("0000")
    ) fifo_i (
        .rst(reset),
        .wr_clk(wr_clk),
        .wr_en(~reset & ~wr_busy & ~full),
        .din(data),
        .full(full),
        .wr_rst_busy(wr_busy),
        .rd_clk(rd_clk),
        .rd_en(rd_en),
        .dout(fifo_data),
        .empty(empty),
        .rd_rst_busy(rd_busy),
        .sleep(1'b0),
        .injectsbiterr(1'b0),
        .injectdbiterr(1'b0)
    );

    // The FIFO gets a word per clock, so waiting fills it
    always @(posedge rd_clk)
    begin
        if (empty | rd_busy)
        begin
            wait_cnt <= 0;
            run <= 0;
        end
        else if (wait_cnt == 3'd7)
            run <= 1;
        else
            wait_cnt <= wait_cnt + 1;
    end

    always @(posedge rd_clk)
    begin
        valid <= rd_en;
        rd_data <= valid ? fifo_data : 64'd0;
    end

endmodule
