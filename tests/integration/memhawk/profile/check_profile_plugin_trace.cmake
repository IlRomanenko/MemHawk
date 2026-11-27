string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(run_dir "${output_dir}/profile_plugin_trace_${scenario}_${run_id}")
file(MAKE_DIRECTORY "${run_dir}")

set(opts "${profiler_opts}:logging.log_dir=${run_dir}:memhawk.dumping_period=60000")
string(APPEND opts ":memhawk.writers.proto_writer.enabled=false:memhawk.writers.text_writer.enabled=true")
string(APPEND opts ":memhawk.writers.text_writer.ext.by_total_count=128")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=${profiler}" "ITEST_MODE=preload"
        "MEMHAWK_OPTS=${opts}" "ITEST_PLUGIN_MARKER=${run_dir}/plugin-finalized" ${test_env}
        "${workload}" "${scenario}"
    WORKING_DIRECTORY "${run_dir}"
    TIMEOUT 20
    RESULT_VARIABLE status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Plugin workload failed (${status}) in ${run_dir}\n${output}\n${errors}")
endif()
if(NOT output MATCHES "^PLUGIN_TRACE ([1-9][0-9]*)\n$")
    message(FATAL_ERROR "Expected a plugin trace ID in ${run_dir}, got ${output}")
endif()
set(trace "${CMAKE_MATCH_1}")
file(GLOB stacktraces "${run_dir}/memhawk_itest_profile_plugin_trace_*_stacktraces.log")
list(LENGTH stacktraces file_count)
if(NOT file_count EQUAL 1)
    message(FATAL_ERROR "Expected one stack trace file in ${run_dir}, found ${file_count}")
endif()
file(READ "${stacktraces}" frames)
if(NOT frames MATCHES "(^|\n)TraceId: ${trace}\n([^\n]+\n)+")
    message(FATAL_ERROR "Plugin trace ${trace} is missing from ${stacktraces}")
endif()
set(trace_block "${CMAKE_MATCH_0}")
get_filename_component(plugin_file "${plugin}" NAME)
string(FIND "${trace_block}" "${plugin_file} + 0x" plugin_frame)
if(plugin_frame LESS 0)
    message(FATAL_ERROR "Trace ${trace} lost its ${scenario} plugin frame in ${stacktraces}\n${trace_block}")
endif()
file(REMOVE_RECURSE "${run_dir}")
