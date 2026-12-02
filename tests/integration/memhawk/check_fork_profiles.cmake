string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(run_dir "${output_dir}/${test_name}_${run_id}")
set(child_dir "${run_dir}/children")
set(parent_profile "${run_dir}/parent.binpb")
file(MAKE_DIRECTORY "${child_dir}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=${profiler}" "ITEST_MODE=preload"
        "ITEST_CHILD_OUT=${child_dir}" "ITEST_PROFILE=${parent_profile}"
        "ITEST_CHILD_MEMHAWK_OPTS=${profiler_opts}:logging.log_dir=${child_dir}"
        "MEMHAWK_OPTS=${profiler_opts}:logging.log_dir=${run_dir}:memhawk.writers.proto_writer.filename=${parent_profile}"
        "${workload}"
    TIMEOUT 25
    RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "${test_name} failed (${result}); profiles are in ${run_dir}")
endif()
file(REMOVE_RECURSE "${run_dir}")
