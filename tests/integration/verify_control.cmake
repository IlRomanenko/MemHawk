# The workload command follows the -- after cmake's script arguments.
math(EXPR last_arg "${CMAKE_ARGC} - 1")
set(command)
foreach(index RANGE 6 ${last_arg})
    string(REPLACE ";" "\\;" argument "${CMAKE_ARGV${index}}")
    list(APPEND command "${argument}")
endforeach()
execute_process(
    COMMAND ${command}
    TIMEOUT 20
    RESULT_VARIABLE status
    OUTPUT_VARIABLE output
    ERROR_VARIABLE output)
if(NOT status STREQUAL expected_exit OR NOT output MATCHES "${expected_diagnostic}")
    message(FATAL_ERROR "Expected status ${expected_exit} and ${expected_diagnostic}, got ${status}\n${output}")
endif()
