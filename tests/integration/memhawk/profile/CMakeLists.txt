add_itest_binary(itest_profile_batch)
add_itest_binary(itest_profile_proto_check)
target_link_libraries(itest_profile_proto_check PRIVATE proto_files libzstd_static)

function(add_profile_proto_test scenario workload)
    add_test(NAME itest_profile_proto_${scenario}
        COMMAND "${CMAKE_COMMAND}"
            "-Dscenario=${scenario}"
            "-Dworkload=$<TARGET_FILE:${workload}>"
            "-Dchecker=$<TARGET_FILE:itest_profile_proto_check>"
            "-Dprofiler=$<TARGET_FILE:memhawk>"
            "-Dprofiler_opts=${ITEST_OPTS}"
            "-Dtest_env=${ITEST_ENV}"
            "-Doutput_dir=${ITEST_OUTPUT_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_profile_proto.cmake")
    set_tests_properties(itest_profile_proto_${scenario} PROPERTIES TIMEOUT 30 LABELS "itest;preload")
endfunction()

add_profile_proto_test(handoff itest_profile_record)
add_profile_proto_test(batch itest_profile_batch)

# Audit A12: a successful non-exec child must emit its own heap profile.
add_itest_binary(itest_profile_fork_child)
add_test(NAME itest_profile_fork_child
    COMMAND "${CMAKE_COMMAND}"
        "-Dworkload=$<TARGET_FILE:itest_profile_fork_child>"
        "-Dprofiler=$<TARGET_FILE:memhawk>"
        "-Dprofiler_opts=${ITEST_OPTS}"
        "-Dtest_env=${ITEST_ENV}"
        "-Doutput_dir=${ITEST_OUTPUT_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_profile_fork_child.cmake")
set_tests_properties(itest_profile_fork_child PROPERTIES TIMEOUT 30 LABELS "itest;preload")
mark_known_defect(itest_profile_fork_child)

# Audit A13: the final dump must identify frames from a closed plugin.
add_itest_binary(itest_profile_plugin_trace)
add_dependencies(itest_profile_plugin_trace itest_plugin)
target_compile_definitions(itest_profile_plugin_trace PRIVATE ITEST_PROFILE_PLUGIN="$<TARGET_FILE:itest_plugin>")
foreach(scenario IN ITEMS loaded unloaded)
    add_test(NAME itest_profile_plugin_trace_${scenario}
        COMMAND "${CMAKE_COMMAND}"
            "-Dscenario=${scenario}"
            "-Dworkload=$<TARGET_FILE:itest_profile_plugin_trace>"
            "-Dplugin=$<TARGET_FILE:itest_plugin>"
            "-Dprofiler=$<TARGET_FILE:memhawk>"
            "-Dprofiler_opts=${ITEST_OPTS}"
            "-Dtest_env=${ITEST_ENV}"
            "-Doutput_dir=${ITEST_OUTPUT_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_profile_plugin_trace.cmake")
    set_tests_properties(itest_profile_plugin_trace_${scenario} PROPERTIES TIMEOUT 30 LABELS "itest;preload")
endforeach()
mark_known_defect(itest_profile_plugin_trace_unloaded)
