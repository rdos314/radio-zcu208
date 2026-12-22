`timescale 1ns / 1ps
//////////////////////////////////////////////////////////////////////////////////
// Company: 
// Engineer: 
// 
// Create Date: 01.01.2026 15:03:48
// Design Name: 
// Module Name: spi gain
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


module spi_sim_dir(
    input wire clk,
    input wire resetn,
    input wire [31:0] axi_in,
    output reg [31:0] axi_out,
    output reg spi_clk,
    output reg spi_out,
    output reg spi_cs
    );
	
    reg toggle_clk;
	reg [7:0] delay;
	reg prev;
	reg start;
	reg busy;
	reg tail;
	reg curr_clk;
	reg curr_out;
	reg [4:0] counter;
	reg [22:0] shift_data;
/*
	ila_3 ila_i (
		.clk(clk),                    // input wire clk
		.probe0(prev),                // input wire [0:0]  probe3
		.probe1(start),               // input wire [0:0]  probe3
		.probe2(busy),                // input wire [0:0]  probe3
		.probe3(curr_clk),            // input wire [0:0]  probe3
		.probe4(curr_out),            // input wire [0:0]  probe3
		.probe5(counter),             // input wire [4:0]  probe3
		.probe6(shift_data),          // input wire [22:0]  probe3
		.probe7(delay),               // input wire [7:0]  probe3
		.probe8(toggle_clk),          // input wire [0:0]  probe3
		.probe9(spi_clk),             // input wire [0:0]  probe3
		.probe10(spi_out),             // input wire [0:0]  probe3
		.probe11(spi_cs)               // input wire [0:0]  probe3
	);
*/	

generate
  begin : spi_sim_dir_mod

	always @(posedge clk) 
	begin
	   if (resetn)
	   begin
	       if (axi_in[31] != prev)
	       begin
	           prev <= axi_in[31];

	           if (axi_in[31])
	               start <= 1;
	           else
	               start <= 0;
	       end
	       else
	           start <= 0;
	   end
	   else
	   begin
	       prev <= 0;
	       start <= 0;
	   end
    end

	always @(posedge clk) 
	begin
	   if (resetn)
	   begin
    	   if (start)
	       begin
	           curr_out <= axi_in[23];
	           shift_data <= axi_in[22:0];
	           counter <= 23;
	           busy <= 1;
	           tail <= 0;
    	   end
	       else
	       begin
	           if (toggle_clk & tail)
	           begin
	               // Keep CS low for one half-period after the 24th falling
	               // clock edge, so the 4024 on sim_spi reaches 24 and pulls
	               // RCLK low. Raising CS then clears the counter, and RCLK
	               // rises and latches the 595s.
	               tail <= 0;
	               busy <= 0;
	           end
	           else if (toggle_clk)
    	       begin
    	           curr_clk <= ~curr_clk;
	   		       if (curr_clk)
				   begin
				        curr_out <= shift_data[22];
				        shift_data[22:1] <= shift_data[21:0];
				        shift_data[0] <= 0;
				    
				        if (counter)
				            counter <= counter - 1;
    				    else
	   			            tail <= 1;
    				end
                end
            end
        end
        else
        begin
            busy <= 0;
            tail <= 0;
            counter <= 0;
            curr_clk <= 0;
            curr_out <= 0;
        end
    end

	always @(posedge clk) 
	begin
		if (resetn)
		begin
			if (delay)
			begin
			    if (busy)
			    begin
    				if (delay == 1)
	   			    begin
					    toggle_clk <= 1;
					    delay <= 200;
    				end
	    			else
		    		begin
				    	toggle_clk <= 0;
			    		delay <= delay - 1;
    				end
    			end
    			else
                begin
                    toggle_clk <= 0;
    			    delay <= 0;
                end
			end
			else
			begin
				toggle_clk <= 0;
			    if (busy)
			        delay <= 200;
			    
			end
		end
		else
		begin
			toggle_clk <= 0;
			delay <= 0;
		end
	end

	always @(posedge clk) 
	begin
	    if (resetn)	    
	    begin
    	    spi_clk <= curr_clk;
	   	    spi_out <= curr_out;
			spi_cs <= ~busy;
            axi_out <= {busy, 7'h5A, 24'd0};
        end
        else
        begin
            spi_cs <= 1;
            spi_clk <= 0;
            spi_out <= 0;
            axi_out <= 0;
        end
	end
		
  end
     
endgenerate

endmodule
