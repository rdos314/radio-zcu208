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


module spi_gain(
    input wire clk,
    input wire resetn,
    input wire [15:0] axi_in,
    output reg [15:0] axi_out,
	output reg spi_clk,
    input wire spi_in,
	output reg spi_out,
	output reg [2:0] spi_sel
    );
	
    (* ASYNC_REG = "TRUE" *) reg spi_in_1;
    (* ASYNC_REG = "TRUE" *) reg spi_in_2;
    reg curr_in;

    reg toggle_clk;
	reg [9:0] delay;
	reg prev;
	reg start;
	reg busy;
	reg curr_clk;
	reg curr_out;
    reg curr_rd;
	reg [2:0] curr_sel;
	reg [3:0] counter;
	reg [14:0] shift_data;

	ila_2 ila_i (
		.clk(clk),                    // input wire clk
		.probe0(prev),                // input wire [0:0]  probe3
		.probe1(start),               // input wire [0:0]  probe3
		.probe2(busy),                // input wire [0:0]  probe3
		.probe3(curr_sel),            // input wire [2:0]  probe3
		.probe4(curr_clk),            // input wire [0:0]  probe3
		.probe5(curr_out),            // input wire [0:0]  probe3
		.probe6(curr_in),             // input wire [0:0]  probe3
		.probe7(curr_rd),             // input wire [0:0]  probe3        
		.probe8(counter),             // input wire [3:0]  probe3
		.probe9(shift_data),          // input wire [14:0]  probe3
		.probe10(delay),               // input wire [9:0]  probe3
		.probe11(toggle_clk),          // input wire [0:0]  probe3
		.probe12(spi_clk),             // input wire [0:0]  probe3
		.probe13(spi_out),             // input wire [0:0]  probe3
		.probe14(spi_sel),              // input wire [2:0]  probe3
		.probe15(axi_out)               // input wire [15:0]  probe3
	);


generate
  begin : spi_gain

    always @(posedge clk) 
    begin
        if (resetn & curr_rd)
        begin
            spi_in_1 <= spi_in;
            spi_in_2 <= spi_in_1;
            curr_in <= spi_in_2;
        end
        else
        begin
            spi_in_1 <= 0;
            spi_in_2 <= 0;
            curr_in <= 0;
        end
    end

	always @(posedge clk) 
	begin
	   if (resetn)
	   begin
	       if (axi_in[15] != prev)
	       begin
	           prev <= axi_in[15];

	           if (axi_in[15])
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
               curr_rd <= axi_in[14];
	           curr_sel <= axi_in[13:11];
	           curr_out <= axi_in[14];
	           shift_data[14:11] <= 0;
	           shift_data[10:0] <= axi_in[10:0];
	           busy <= 1;
               axi_out[7:0] <= 0;
               counter <= 15;
    	   end
	       else
	       begin
	           if (toggle_clk)
    	       begin
    	           curr_clk <= ~curr_clk;
	   		       if (curr_clk)
				   begin
				        curr_out <= shift_data[14];
				        shift_data[14:1] <= shift_data[13:0];
				        shift_data[0] <= 0;
				    
				        if (counter)
				            counter <= counter - 1;
    				    else
	   			            busy <= 0;

                        if (curr_rd)
                        begin
                            axi_out[0] <= curr_in;
                            axi_out[7:1] <= axi_out[6:0];
                        end
                    end
                end
            end
        end
        else
        begin
            busy <= 0;
            counter <= 0;
            curr_clk <= 0;
            curr_out <= 0;
            curr_rd <= 0;
            axi_out[7:0] <= 0;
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
					    if (curr_rd & (counter[3] == 0))
					       delay <= 800;
					    else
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

    		if (busy)
	   	    begin
    		    spi_sel <= curr_sel;
    		    axi_out[15] <= 1; 
            end
            else
            begin
                spi_sel <= 3'b111;
                axi_out[15] <= 0;
            end
        end
        else
        begin
            spi_sel <= 3'b111;
            spi_clk <= 0;
            spi_out <= 0;
            axi_out[15:8] <= 0;
        end
	end
		
  end
     
endgenerate

endmodule
