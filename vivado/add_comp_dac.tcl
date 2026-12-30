# Adds comp_dac to the block design: the DAC gets the composite signal of the low or the high
# band instead of always the low one. Run it once, in one of these ways:
#   - in the Tcl console, with the project open:  source <path>/add_comp_dac.tcl
#   - without the GUI:                            vivado -mode batch -source add_comp_dac.tcl
set dir [file dirname [file normalize [info script]]]
if {[current_project -quiet] eq ""} { open_project $dir/adc.xpr }

if {[llength [get_files -quiet comp_dac.v]] == 0} {
    add_files -fileset sources_1 -norecurse [list $dir/adc.srcs/sources_1/new/comp_dac.v]
}
update_compile_order -fileset sources_1
open_bd_design [get_files ps.bd]
if {[llength [get_bd_cells -quiet comp_dac_0]] != 0} { error "comp_dac_0 is already in the block design" }

# comp_high has a new output, comp
update_module_reference [get_ips -filter {NAME =~ ps_comp_high_0_*}]

create_bd_cell -type module -reference comp_dac comp_dac_0

proc con {a b} { connect_bd_net [get_bd_pins $a] [get_bd_pins $b] }

foreach pin {s20_axis_tdata s20_axis_tvalid} {
    set pin [get_bd_pins usp_rf_data_converter_0/$pin]
    disconnect_bd_net [get_bd_nets -of_objects $pin] $pin
}
con comp_dac_0/dac_data usp_rf_data_converter_0/s20_axis_tdata
con comp_dac_0/dac_valid usp_rf_data_converter_0/s20_axis_tvalid
con mts_0/deci_clk comp_dac_0/dac_clk

foreach {band n} {low 0 high 1} {
    con mts_0/comp${n}_clk comp_dac_0/${band}_clk
    con mts_0/comp${n}_reset comp_dac_0/${band}_reset
    con comp_$band/comp comp_dac_0/${band}_comp
}

# One setting for both bands, in the low band configuration
con zynq_ultra_ps_e_0/pl_clk0 comp_dac_0/config_clk
con adc_control_0/config_low_wr comp_dac_0/config_wr
con adc_control_0/config_adr comp_dac_0/config_adr
con adc_control_0/config_data comp_dac_0/config_data

validate_bd_design
save_bd_design
puts "comp_dac added"
