# perf_test: standalone benchmarks for memhawk overhead characterization.
#
# These build as plain executables that perform allocations. Run them
# without LD_PRELOAD for baseline, and with LD_PRELOAD=libmemhawk.so for
# instrumented. The driver script (run_all.sh) does this and produces a
# comparison table.
#
# This subdir is NOT included by the main project unless MEMHAWK_BUILD_PERF
# is set. It does NOT link against memhawk itself.

cmake_minimum_required(VERSION 3.25)
project(memhawk_perf_test CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Mirror the host project's frame-pointer policy so memhawk's frame-pointer
# unwinder gets accurate stacks. -O3 to keep the harness fast. -fno-inline
# selectively on the allocation-site helpers via [[gnu::noinline]] attributes
# in the source.
add_compile_options(-O3 -fno-omit-frame-pointer -funwind-tables -Wall -Wextra)

set(PERF_BENCHES
    bench_hot_loop
    bench_cardinality
    bench_mixed
    bench_threadpool
    bench_thread_churn
    bench_recursion
)

foreach(b ${PERF_BENCHES})
    add_executable(${b} ${b}.cpp)
    target_link_libraries(${b} PRIVATE pthread)
endforeach()
