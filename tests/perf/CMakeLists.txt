# Build as part of MEMHAWK_BUILD_TESTING or with cmake -S tests/perf.
cmake_minimum_required(VERSION 3.25)
project(memhawk_perf_test LANGUAGES CXX)

find_package(Threads REQUIRED)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(PERF_BENCHES
    bench_hot_loop
    bench_cardinality
    bench_mixed
    bench_threadpool
    bench_thread_churn
    bench_recursion
)

foreach(benchmark IN LISTS PERF_BENCHES)
    add_executable(${benchmark} ${benchmark}.cpp)
    target_compile_options(${benchmark} PRIVATE -O3 -fno-omit-frame-pointer -funwind-tables -Wall -Wextra)
    target_link_libraries(${benchmark} PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endforeach()

if(MEMHAWK_BUILD_TESTING AND NOT ASAN AND NOT TSAN)
    find_package(Python3 3.11 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME perf_runner_smoke
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/check_runner.py"
                "$<TARGET_FILE_DIR:bench_hot_loop>")
        set_tests_properties(perf_runner_smoke PROPERTIES LABELS perf TIMEOUT 30)
    endif()
endif()
