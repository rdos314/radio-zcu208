# 1. Reset ALL existing synthesis runs first
set all_synth_runs [get_runs -quiet -filter {IS_SYNTHESIS}]
if {[llength $all_synth_runs] > 0} {
    puts "Resetting all synthesis runs..."
    reset_run $all_synth_runs
}

# 2. Regenerate ONLY top-level Block Designs and recreate ps_wrapper as Top
foreach bd_file [get_files -quiet *.bd] {
    if {[get_property PARENT_COMPOSITE_FILE -quiet $bd_file] eq ""} {
        puts "Regenerating top-level BD: $bd_file"
        open_bd_design $bd_file
        validate_bd_design -force
        reset_target all $bd_file
        generate_target all $bd_file

        # Recreate HDL wrapper in adc.gen and set as Top
        set wrapper_file [make_wrapper -files $bd_file -top -force]
        add_files -norecurse -quiet $wrapper_file
        set_property TOP ps_wrapper [current_fileset]
    }
}

# 3. Regenerate ONLY standalone IPs
foreach xci_file [get_files -quiet -of_objects [get_fileset sources_1] *.xci] {
    if {[get_property PARENT_COMPOSITE_FILE -quiet $xci_file] eq ""} {
        puts "Processing standalone IP: $xci_file"
        reset_target all $xci_file
        generate_target all $xci_file
        create_ip_run -force $xci_file
    }
}

# 4. Launch all OOC IP/BD synthesis runs and wait until they finish
set ip_runs [get_runs -quiet -filter {IS_SYNTHESIS && NAME != "synth_1"}]
if {[llength $ip_runs] > 0} {
    puts "Launching [llength $ip_runs] OOC IP/BD synthesis runs..."
    launch_runs $ip_runs -jobs 8
    foreach r $ip_runs { wait_on_run $r }
}

update_compile_order -fileset sources_1
puts "Done! TOP is set to: [get_property TOP [current_fileset]]"
