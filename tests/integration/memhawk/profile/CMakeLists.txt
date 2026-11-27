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
