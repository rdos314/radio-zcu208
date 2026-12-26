`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Company: 
// Engineer: 
// 
// Create Date: 12/26/2026 08:27:39 PM
// Design Name: 
// Module Name: mon_rtdata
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


module mon_rtdata(
	input wire sample_clk,
	input wire sample_wr,
	input wire sample_ok,
	input wire [31:0] sample_power,
	input wire [15:0] sample_direction,
	
	input wire clk,
    input wire config_wr,
    input wire [7:0] config_adr,
    input wire [31:0] config_data,

    output reg wr,
    output reg [4:0] meter,
    output reg [2:0] error_level,
    output reg [7:0] angle,
    output reg [3:0] status_led
    );
endmodule
