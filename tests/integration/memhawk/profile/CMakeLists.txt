add_itest_binary(itest_profile_batch)
add_executable(itest_profile_proto_check itest_profile_proto_check.cpp)
target_compile_definitions(itest_profile_proto_check PRIVATE _GNU_SOURCE)
target_link_libraries(itest_profile_proto_check PRIVATE dl absl::core_headers proto_files libzstd_static)
memhawk_build(itest_profile_proto_check)

function(add_profile_proto_test scenario workload)
    add_dependencies(${workload} itest_profile_proto_check)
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
    set_tests_properties(itest_profile_proto_${scenario} PROPERTIES TIMEOUT ${ITEST_TIMEOUT} LABELS "itest;preload")
endfunction()

add_profile_proto_test(handoff itest_profile_record)
add_profile_proto_test(batch itest_profile_batch)
add_itest_binary(itest_profile_sampling)
add_profile_proto_test(sampling itest_profile_sampling)
# The churned threads must keep one trace although the descriptor limit leaves room for
# a few dozen descriptors: one trace that counts every allocation of every thread.
add_itest_binary(itest_profile_thread_churn ../../contract/workloads/thread_churn.cpp)
add_profile_proto_test(thread_churn itest_profile_thread_churn)

# Check that a child that forks without exec leaves no text profile and that
# the parent's text profile is intact.
add_itest_binary(itest_profile_fork_child)
add_test(NAME itest_profile_fork_child
    COMMAND "${CMAKE_COMMAND}"
        "-Dworkload=$<TARGET_FILE:itest_profile_fork_child>"
        "-Dprofiler=$<TARGET_FILE:memhawk>"
        "-Dprofiler_opts=${ITEST_OPTS}"
        "-Dtest_env=${ITEST_ENV}"
        "-Doutput_dir=${ITEST_OUTPUT_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_profile_fork_child.cmake")
set_tests_properties(itest_profile_fork_child PROPERTIES TIMEOUT ${ITEST_TIMEOUT} LABELS "itest;preload")

# The final dump must identify frames from a closed plugin.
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
    set_tests_properties(itest_profile_plugin_trace_${scenario} PROPERTIES TIMEOUT ${ITEST_TIMEOUT} LABELS "itest;preload")
endforeach()
mark_known_defect(itest_profile_plugin_trace_unloaded)

disable_profiler_registrations_under_sanitizers()
