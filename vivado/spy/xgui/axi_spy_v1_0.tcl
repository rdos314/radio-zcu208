# Definitional proc to organize widgets for parameters.
proc init_gui { IPINST } {
  ipgui::add_param $IPINST -name "Component_Name"
  #Adding Page
  set Page_0 [ipgui::add_page $IPINST -name "Page 0"]
  ipgui::add_param $IPINST -name "TARGET_OFFSET" -parent ${Page_0}


}

proc update_PARAM_VALUE.TARGET_OFFSET { PARAM_VALUE.TARGET_OFFSET } {
	# Procedure called to update TARGET_OFFSET when any of the dependent parameters in the arguments change
}

proc validate_PARAM_VALUE.TARGET_OFFSET { PARAM_VALUE.TARGET_OFFSET } {
	# Procedure called to validate TARGET_OFFSET
	return true
}


proc update_MODELPARAM_VALUE.TARGET_OFFSET { MODELPARAM_VALUE.TARGET_OFFSET PARAM_VALUE.TARGET_OFFSET } {
	# Procedure called to set VHDL generic/Verilog parameter value(s) based on TCL parameter value
	set_property value [get_property value ${PARAM_VALUE.TARGET_OFFSET}] ${MODELPARAM_VALUE.TARGET_OFFSET}
}

