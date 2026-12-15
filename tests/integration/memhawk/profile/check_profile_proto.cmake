string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(run_dir "${output_dir}/profile_proto_${scenario}_${run_id}")
file(MAKE_DIRECTORY "${run_dir}")
set(profile "${run_dir}/record.binpb")
set(opts "${profiler_opts}:logging.log_dir=${run_dir}:memhawk.dumping_period=60000")
if(scenario STREQUAL "sampling")
    # The scale is pinned: the workload keeps its reference weights in units of 1 / 512, like the
    # profiler's default scale, and the checker compares the rounded results exactly.
    string(APPEND opts ":sampling.enabled=1:sampling.bytes_interval=32:sampling.scaling_coef=512")
else()
    string(APPEND opts ":sampling.enabled=0")
endif()
string(APPEND opts ":memhawk.writers.proto_writer.filename=${profile}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=${profiler}" "ITEST_MODE=preload"
        "MEMHAWK_OPTS=${opts}" ${test_env} "${workload}"
    WORKING_DIRECTORY "${run_dir}"
    TIMEOUT 20
    RESULT_VARIABLE result
    OUTPUT_VARIABLE trace_ids
    ERROR_VARIABLE errors)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Profile workload failed (${result}) in ${run_dir}\n${trace_ids}\n${errors}")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env --unset=LD_PRELOAD "${checker}" "${profile}" "${scenario}" "${trace_ids}"
    WORKING_DIRECTORY "${run_dir}"
    TIMEOUT 5
    RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Protobuf accounting check failed (${result}); profile is in ${run_dir}")
endif()
file(REMOVE_RECURSE "${run_dir}")
