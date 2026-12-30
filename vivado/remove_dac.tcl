# Removes the DAC from the block design: comp_dac (if add_comp_dac.tcl has been used), the comp
# outputs of comp_low and comp_high, the DAC in the RF data converter and its external ports.
# Run it once, in one of these ways:
#   - in the Tcl console, with the project open:  source <path>/remove_dac.tcl
#   - without the GUI:                            vivado -mode batch -source remove_dac.tcl
set dir [file dirname [file normalize [info script]]]
if {[current_project -quiet] eq ""} { open_project $dir/adc.xpr }
open_bd_design [get_files ps.bd]

set rf usp_rf_data_converter_0
if {[get_property CONFIG.DAC_Slice20_Enable [get_bd_cells $rf]] ne "true"} { error "The DAC is already removed" }

if {[llength [get_bd_cells -quiet comp_dac_0]] != 0} { delete_bd_objs [get_bd_cells comp_dac_0] }

# The nets keep their other connections
foreach pin [list $rf/s20_axis_tdata $rf/s20_axis_tvalid $rf/s2_axis_aclk $rf/s2_axis_aresetn comp_low/comp comp_high/comp] {
    set pin [get_bd_pins -quiet $pin]
    if {[llength $pin] == 0} { continue }
    set net [get_bd_nets -quiet -of_objects $pin]
    if {[llength $net] != 0} { disconnect_bd_net $net $pin }
}
foreach port {dac2_clk vout20 dac0_clk vout00} {
    set port [get_bd_intf_ports -quiet $port]
    if {[llength $port] == 0} { continue }
    set net [get_bd_intf_nets -quiet -of_objects $port]
    if {[llength $net] != 0} { delete_bd_objs $net }
    delete_bd_objs $port
}
set_property CONFIG.DAC_Slice20_Enable false [get_bd_cells $rf]

# comp_low and comp_high have no comp output any more
set old [get_files -quiet comp_dac.v]
if {[llength $old] != 0} { remove_files $old }
update_compile_order -fileset sources_1
update_module_reference [get_ips -filter {NAME =~ ps_comp_low_0_* || NAME =~ ps_comp_high_0_*}]

# A net without a load is left if comp_dac was its only one
foreach net [get_bd_nets] {
    if {[llength [get_bd_pins -quiet -of_objects $net]] + [llength [get_bd_ports -quiet -of_objects $net]] < 2} { delete_bd_objs $net }
}

validate_bd_design
save_bd_design
puts "DAC removed"
