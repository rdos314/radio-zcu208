# Adds mon_lcd (LCD data for the R5) and its AXI GPIO to the block design, and connects
# the frequency output of comp_ana. It also clocks the sample side of mon_rtdata with the
# clock its inputs belong to. Run it once, in one of these ways:
#   - in the Tcl console, with the project open:  source <path>/add_mon_lcd.tcl
#   - without the GUI:                            vivado -mode batch -source add_mon_lcd.tcl
set dir [file dirname [file normalize [info script]]]
if {[current_project -quiet] eq ""} { open_project $dir/adc.xpr }

if {[llength [get_files -quiet mon_lcd.v]] == 0} {
    add_files -fileset sources_1 -norecurse [list $dir/adc.srcs/sources_1/new/mon_lcd.v]
}
update_compile_order -fileset sources_1
open_bd_design [get_files ps.bd]
if {[llength [get_bd_cells -quiet mon_lcd_0]] != 0} { error "mon_lcd_0 is already in the block design" }

# comp_ana has a new output, mon_freq
update_module_reference [get_ips -filter {NAME =~ ps_comp_ana_0_*}]

create_bd_cell -type module -reference mon_lcd mon_lcd_0
create_bd_cell -type ip -vlnv xilinx.com:ip:axi_gpio:2.0 axi_mon_lcd
set_property -dict {
    CONFIG.C_ALL_OUTPUTS 1 CONFIG.C_GPIO_WIDTH 16
    CONFIG.C_IS_DUAL 1
    CONFIG.C_ALL_INPUTS_2 1 CONFIG.C_GPIO2_WIDTH 32
} [get_bd_cells axi_mon_lcd]
set_property CONFIG.NUM_MI 9 [get_bd_cells axi_smc]
connect_bd_intf_net [get_bd_intf_pins axi_smc/M08_AXI] [get_bd_intf_pins axi_mon_lcd/S_AXI]

proc con {a b} { connect_bd_net [get_bd_pins $a] [get_bd_pins $b] }

con zynq_ultra_ps_e_0/pl_clk0 axi_mon_lcd/s_axi_aclk
con zynq_ultra_ps_e_0/pl_clk0 mon_lcd_0/clk
con rst_ps8_0_99M/peripheral_aresetn axi_mon_lcd/s_axi_aresetn
con axi_mon_lcd/gpio_io_o mon_lcd_0/axi_in
con mon_lcd_0/axi_out axi_mon_lcd/gpio2_io_i

# Both bands use the same interval, the one in the low band configuration
con adc_control_0/config_low_wr mon_lcd_0/config_wr
con adc_control_0/config_adr mon_lcd_0/config_adr
con adc_control_0/config_data mon_lcd_0/config_data

# The mon_* outputs belong to clk of comp_ana
foreach {band n} {low 0 high 1} {
    con mts_0/comp_ana${n}_clk mon_lcd_0/${band}_clk
    foreach {from to} {active active pulse pulse env_0 env_0 env_1 env_1 env_2 env_2 env_3 env_3 angle direction freq freq} {
        con comp_ana_$band/mon_$from mon_lcd_0/${band}_$to
    }

    # mon_rtdata (LEDs) used fifo_clk of comp_ana, which comes from another MMCM
    set pin [get_bd_pins mon_rtdata_$band/sample_clk]
    disconnect_bd_net [get_bd_nets -of_objects $pin] $pin
    con mts_0/comp_ana${n}_clk mon_rtdata_$band/sample_clk
}

assign_bd_address -offset 0x80070000 -range 8K \
    -target_address_space [get_bd_addr_spaces zynq_ultra_ps_e_0/Data] [get_bd_addr_segs axi_mon_lcd/S_AXI/Reg]
validate_bd_design
save_bd_design
puts "mon_lcd added"
