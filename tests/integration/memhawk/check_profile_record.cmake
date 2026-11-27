# Run the workload in a fresh process so the checker contributes no allocations.
string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(run_dir "${output_dir}/profile_record_${run_id}")
file(MAKE_DIRECTORY "${run_dir}")

set(opts "${profiler_opts}:logging.log_dir=${run_dir}:memhawk.dumping_period=60000")
string(APPEND opts ":memhawk.writers.proto_writer.enabled=false:memhawk.writers.text_writer.enabled=true")
string(APPEND opts ":memhawk.writers.text_writer.ext.by_total_count=128")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=${profiler}" "ITEST_MODE=preload"
        "MEMHAWK_OPTS=${opts}" ${test_env} "${workload}"
    WORKING_DIRECTORY "${run_dir}"
    TIMEOUT 20
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Profile workload failed (${result}) in ${run_dir}\n${output}\n${errors}")
endif()

if(NOT output MATCHES "^PROFILE_RECORD ([0-9]+) ([0-9]+) ([0-9]+) ([0-9]+)\n$")
    message(FATAL_ERROR "Expected the workload's four trace IDs in ${run_dir}, got ${output}")
endif()
set(retained "${CMAKE_MATCH_1}")
set(handed_off "${CMAKE_MATCH_2}")
set(original "${CMAKE_MATCH_3}")
set(grown "${CMAKE_MATCH_4}")
set(trace_ids "${retained}" "${handed_off}" "${original}" "${grown}")
list(REMOVE_DUPLICATES trace_ids)
list(LENGTH trace_ids trace_count)
if(NOT trace_count EQUAL 4)
    message(FATAL_ERROR "The workload needs four distinct trace IDs in ${run_dir}, got ${output}")
endif()

file(GLOB summaries "${run_dir}/memhawk_*_summary.log")
list(LENGTH summaries summary_count)
if(NOT summary_count EQUAL 1)
    message(FATAL_ERROR "Expected one profile summary in ${run_dir}, found ${summary_count}")
endif()
list(GET summaries 0 summary_file)
file(READ "${summary_file}" summary)
string(FIND "${summary}" "Application heap:" final_summary_start REVERSE)
if(final_summary_start LESS 0)
    message(FATAL_ERROR "Missing application heap summary in ${summary_file}")
endif()
string(SUBSTRING "${summary}" "${final_summary_start}" -1 final_summary)

string(FIND "${final_summary}" "External index:\n" external_start)
string(FIND "${final_summary}" "Internal index:\n" internal_start)
if(external_start LESS 0 OR internal_start LESS_EQUAL external_start)
    message(FATAL_ERROR "Missing trace indexes in the final summary in ${summary_file}")
endif()
math(EXPR external_length "${internal_start} - ${external_start}")
string(SUBSTRING "${final_summary}" "${external_start}" "${external_length}" external_index)
string(FIND "${external_index}" "ByTotalCount\n" count_index_start)
if(count_index_start LESS 0)
    message(FATAL_ERROR "Missing the external allocation-count index in ${summary_file}")
endif()
string(SUBSTRING "${external_index}" "${count_index_start}" -1 count_index)

function(require_trace label trace_id size active bytes)
    # For one live block, the average is its exact byte count. The displayed
    # MiB value alone would round away small errors such as header overhead.
    set(trace_row "TraceId: +${trace_id}, size: +${size}[.]000 mb, active: +${active}, total: +1,")
    string(APPEND trace_row " average: +${bytes}[.]000 bytes,")
    if(NOT count_index MATCHES "(^|\n)${trace_row}")
        message(FATAL_ERROR
            "External trace ${trace_id} (${label}) must have ${bytes} live bytes, ${active} live blocks and one allocation in ${summary_file}")
    endif()
endfunction()

require_trace("retained allocation" "${retained}" 1 1 1048576)
require_trace("cross-thread free" "${handed_off}" 0 0 0)
require_trace("original realloc block" "${original}" 0 0 0)
require_trace("grown realloc block" "${grown}" 4 1 4194304)
file(REMOVE_RECURSE "${run_dir}")
