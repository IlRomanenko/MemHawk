string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
set(missing "${output_dir}/missing-allocator-${run_id}.so")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LD_PRELOAD=${missing}" "ITEST_EXPECT_ALLOCATOR=${missing}" "${workload}"
    TIMEOUT 5
    RESULT_VARIABLE status
    ERROR_VARIABLE error)

if(NOT status STREQUAL "1" OR NOT error MATCHES "FAIL contract_realloc_threads: malloc provider mismatch:")
    message(FATAL_ERROR "Expected the missing allocator to be rejected with status 1, got ${status}\n${error}")
endif()
