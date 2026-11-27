string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(run_dir "${output_dir}/profile_fork_child_${run_id}")
file(MAKE_DIRECTORY "${run_dir}")

set(opts "${profiler_opts}:logging.log_dir=${run_dir}:memhawk.dumping_period=60000")
string(APPEND opts ":memhawk.writers.proto_writer.enabled=false:memhawk.writers.text_writer.enabled=true")
string(APPEND opts ":memhawk.writers.text_writer.ext.by_total_count=128")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=${profiler}" "ITEST_MODE=preload"
        "MEMHAWK_OPTS=${opts}" ${test_env} "${workload}"
    WORKING_DIRECTORY "${run_dir}"
    TIMEOUT 20
    RESULT_VARIABLE status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Fork workload failed (${status}) in ${run_dir}\n${output}\n${errors}")
endif()
if(NOT output MATCHES "^FORK_CHILD ([1-9][0-9]*) ([1-9][0-9]*)\n$")
    message(FATAL_ERROR "Expected a child PID and trace ID in ${run_dir}, got ${output}")
endif()
set(child "${CMAKE_MATCH_1}")
set(trace "${CMAKE_MATCH_2}")
set(summary_file "${run_dir}/memhawk_itest_profile_fork_child_${child}_summary.log")
if(NOT EXISTS "${summary_file}")
    message(FATAL_ERROR "Child ${child} exited successfully but wrote no profile summary in ${run_dir}")
endif()
file(READ "${summary_file}" summary)
string(FIND "${summary}" "Application heap:" final_start REVERSE)
if(final_start LESS 0)
    message(FATAL_ERROR "Missing final heap summary in ${summary_file}")
endif()
string(SUBSTRING "${summary}" "${final_start}" -1 final_summary)
string(FIND "${final_summary}" "Internal index:\n" internal_start)
if(internal_start LESS 0)
    message(FATAL_ERROR "Missing trace indexes in ${summary_file}")
endif()
string(SUBSTRING "${final_summary}" 0 "${internal_start}" external_summary)
set(row "TraceId: +${trace}, size: +1[.]000 mb, active: +1, total: +1, average: +1048576[.]000 bytes,")
if(NOT external_summary MATCHES "(^|\n)${row}")
    message(FATAL_ERROR "Child trace ${trace} did not record one live 1 MiB allocation in ${summary_file}")
endif()
file(REMOVE_RECURSE "${run_dir}")
