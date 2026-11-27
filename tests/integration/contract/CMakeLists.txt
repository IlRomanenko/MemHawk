include_directories(${CMAKE_CURRENT_SOURCE_DIR})

add_contract_binary(contract_aligned_realloc workloads/aligned_realloc.cpp)
add_contract_matrix(aligned_realloc)

add_contract_binary(contract_alloc_contract workloads/alloc_contract.cpp)
# heaptrack exports none of free_sized, free_aligned_sized, memalign, pvalloc,
# reallocarray, malloc_usable_size, and jemalloc does not export reallocarray:
# glibc's own functions serve those calls.
add_contract_matrix(alloc_contract)

# jemalloc 5.4.0 serves pvalloc(0) from an 8-byte size class once its small
# bins are in use: measured at offset 64 in a page, usable size 8. glibc,
# heaptrack and tcmalloc page-align it.
add_contract_binary(contract_pvalloc_zero workloads/pvalloc_zero.cpp)
add_contract_matrix(pvalloc_zero KNOWN_DEFECTS jemalloc)

add_contract_binary(contract_alloc_sizes workloads/alloc_sizes.cpp)
# heaptrack exports neither pvalloc nor malloc_usable_size: glibc's own
# functions serve those calls.
add_contract_matrix(alloc_sizes)

add_contract_binary(contract_cpp_new_delete workloads/cpp_new_delete.cpp)
add_contract_matrix(cpp_new_delete)
add_contract_matrix(cpp_new_handler TARGET contract_cpp_new_delete ARG --new-handler)

add_contract_binary(contract_libc_allocators workloads/libc_allocators.cpp)
# Neither jemalloc nor heaptrack exports reallocarray: glibc's wrapper calls
# the interposed realloc, so the call is still the allocator's.
add_contract_matrix(libc_allocators)

# The plugins the dlopen workload loads (contract_dlopen below): itest_plugin
# is the well-formed one, itest_plugin_bad the one dlopen(RTLD_NOW) must reject.
add_library(itest_plugin MODULE workloads/plugin.cpp)
target_compile_definitions(itest_plugin PRIVATE _GNU_SOURCE)
add_library(itest_plugin_bad MODULE workloads/plugin_bad.cpp)
target_compile_definitions(itest_plugin_bad PRIVATE _GNU_SOURCE)

add_contract_binary(contract_dlopen workloads/dlopen.cpp)
add_contract_matrix(dlopen ENV ITEST_PLUGIN=$<TARGET_FILE:itest_plugin> ITEST_PLUGIN_BAD=$<TARGET_FILE:itest_plugin_bad>)

add_contract_binary(contract_threads_handoff workloads/threads_handoff.cpp)
add_contract_matrix(threads_handoff)

add_contract_binary(contract_fork_cases workloads/fork_cases.cpp)
add_contract_matrix(fork_cases)

add_contract_binary(contract_fork_process workloads/fork_process.cpp)
add_contract_matrix(fork_process)

add_contract_binary(contract_dl_iter_phdr workloads/dl_iter_phdr.cpp)
# heaptrack 1.5.0 deadlocks on this workload: it unwinds on every allocation.
# A thread that allocates inside a dl_iterate_phdr callback holds the loader
# lock while it waits for libunwind's registry lock, which another thread
# holds while it waits for the loader lock.
add_contract_matrix(dl_iter_phdr KNOWN_DEFECTS heaptrack)

add_contract_binary(contract_exit_call workloads/exit_call.cpp)
add_contract_matrix(exit_call)

add_contract_binary(contract_not_joined_threads workloads/not_joined_threads.cpp)
add_contract_matrix(not_joined_threads)

add_contract_binary(contract_rapid_threads workloads/rapid_threads.cpp)
add_contract_matrix(rapid_threads)

add_contract_binary(contract_selfcheck workloads/selfcheck.cpp)
# The perturb fill and the double-free abort are glibc's behaviour, not an
# allocator contract: these three are registered under plain glibc only.
register_contract(contract_selfcheck_pattern TARGET contract_selfcheck
    ARG pattern EXPECT_EXIT 1 EXPECT_DIAGNOSTIC "^FAIL contract_selfcheck: pattern")
register_contract(contract_selfcheck_perturb TARGET contract_selfcheck ARG perturb)
# The double free is judged in a forked child (JudgeMistake, the same body the
# profiler suite runs): the control passes on the judge's line, never on a
# crash of its own.
register_contract(contract_selfcheck_double_free TARGET contract_selfcheck
    ARG double_free EXPECT_EXIT 0 EXPECT_DIAGNOSTIC "^judge: double free: the child died from signal 6")

# A DT_NEEDED library registers these handlers before a preloaded allocator.
add_library(contract_early_handlers SHARED workloads/fork_handlers_lib.cpp)
target_link_libraries(contract_early_handlers PRIVATE Threads::Threads)
add_contract_binary(contract_fork_handlers workloads/fork_handlers.cpp)
target_link_libraries(contract_fork_handlers PRIVATE contract_early_handlers)
add_contract_matrix(fork_handlers)

# A needed DSO performs its allocation checks during ELF finalization.
include(register_exit_order.cmake)
add_library(itest_exit_order_lib SHARED workloads/exit_order_lib.cpp)
add_contract_binary(contract_exit_order workloads/exit_order.cpp)
target_link_libraries(contract_exit_order PRIVATE itest_exit_order_lib)
register_exit_order_case(contract_exit_order contract_exit_order baseline)
register_exit_order_case(contract_exit_order_explicit contract_exit_order baseline exit)
if(ITEST_JEMALLOC)
    register_exit_order_case(contract_exit_order_jemalloc contract_exit_order jemalloc)
    register_exit_order_case(contract_exit_order_explicit_jemalloc contract_exit_order jemalloc exit)
endif()
if(ITEST_HEAPTRACK)
    register_exit_order_case(contract_exit_order_heaptrack contract_exit_order heaptrack)
    register_exit_order_case(contract_exit_order_explicit_heaptrack contract_exit_order heaptrack exit)
endif()

add_contract_binary(contract_fork_busy workloads/fork_busy.cpp)
# Heaptrack 1.5.0 leaves a child blocked when another thread is allocating
# at fork. The child watchdog ended the reproducing run with SIGALRM.
add_contract_matrix(fork_busy KNOWN_DEFECTS heaptrack)

add_library(itest_reusable_plugin MODULE workloads/plugin_reusable.cpp)
add_contract_binary(contract_dlopen_threads workloads/dlopen_threads.cpp)
add_dependencies(contract_dlopen_threads itest_reusable_plugin)
# Heaptrack 1.5.0 reached the 30-second timeout on the sixth repetition of
# this concurrent load/unload workload. Successful repetitions took <0.1 s.
add_contract_matrix(dlopen_threads KNOWN_DEFECTS heaptrack
    ENV ITEST_REUSABLE_PLUGIN=$<TARGET_FILE:itest_reusable_plugin>)

add_library(itest_tls_plugin_lib MODULE workloads/tls_plugin_lib.cpp)
add_contract_binary(contract_tls_plugin workloads/tls_plugin.cpp)
add_dependencies(contract_tls_plugin itest_tls_plugin_lib)
add_contract_matrix(tls_plugin ENV ITEST_TLS_PLUGIN=$<TARGET_FILE:itest_tls_plugin_lib>)

add_contract_binary(contract_realloc_threads workloads/realloc_threads.cpp)
add_contract_matrix(realloc_threads)

add_test(NAME contract_missing_allocator
    COMMAND "${CMAKE_COMMAND}"
        "-Dworkload=$<TARGET_FILE:contract_realloc_threads>"
        "-Doutput_dir=${ITEST_OUTPUT_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_missing_allocator.cmake")
set_tests_properties(contract_missing_allocator PROPERTIES TIMEOUT 30 LABELS contract)
