include_directories(${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../contract)

# The guard allocator: one mapping per raw block of the profiler, ending at a
# PROT_NONE page, unmapped on free (itest_guardalloc.cpp).
add_library(itest_guardalloc SHARED itest_guardalloc.cpp)
target_compile_definitions(itest_guardalloc PRIVATE _GNU_SOURCE)

# The registration the test had in legacy/: preload, labelled itest only.
add_itest_binary(itest_aligned_realloc ../contract/workloads/aligned_realloc.cpp)
register_itest(itest_aligned_realloc itest_aligned_realloc)

add_itest_binary(itest_pvalloc_zero ../contract/workloads/pvalloc_zero.cpp)
register_variant(itest_pvalloc_zero itest_pvalloc_zero MODE preload)
register_variant(itest_pvalloc_zero_guard itest_pvalloc_zero MODE guard)
mark_known_defect(itest_pvalloc_zero itest_pvalloc_zero_guard)

# Allocator contract workload across the mode matrix; the guard variant is
# registered explicitly below.
add_itest_binary(itest_alloc_contract ../contract/workloads/alloc_contract.cpp)
add_itest_matrix(itest_alloc_contract itest_alloc_contract EXCLUDE baseline guard)

# The guard library is defined at the top of this file; the matrix above
# excludes guard, so the guard variant is registered here by hand.
register_variant(itest_alloc_contract_guard itest_alloc_contract MODE guard)

# Mode guard control, passing when the workload refuses the run: the profiler
# is preloaded, but the ENV entry comes after ITEST_MODE and declares the mode
# baseline, so the process does not look like what the binary was told. The
# workload must stop at its mode check with the expected status and diagnostic.
register_variant(itest_mode_mismatch itest_alloc_contract MODE preload
    ENV ITEST_MODE=baseline
    EXPECT_EXIT 1 EXPECT_DIAGNOSTIC "^FAIL itest_alloc_contract: expected mode")

# The same workload through the other way of using the profiler: the binary
# links memhawk as a dependency, no LD_PRELOAD. The C++ runtime's constructors
# then run before the profiler's, so the runtime's early allocations take the
# profiler's pre-init path. No guard variant here: a preloaded guard library
# would come first in the search order and take over the binary's malloc.
add_itest_binary(itest_linked_binary ../contract/workloads/alloc_contract.cpp)
target_link_libraries(itest_linked_binary PRIVATE memhawk)
register_variant(itest_linked_binary itest_linked_binary MODE linked)

# The registration the test had in legacy/: preload, labelled itest only.
add_itest_binary(itest_alloc_sizes ../contract/workloads/alloc_sizes.cpp itest_alloc_sizes_profiler.cpp)
register_itest(itest_alloc_sizes itest_alloc_sizes)

# Every operator new/delete form libmemhawk replaces, plus the standard
# library's own allocations on top of them.
#   excluded - not registered; the split keeps the registrations this workload had
add_itest_binary(itest_cpp_new_delete ../contract/workloads/cpp_new_delete.cpp)
add_itest_matrix(itest_cpp_new_delete itest_cpp_new_delete EXCLUDE baseline excluded tcache0)
register_variant(itest_cpp_new_handler itest_cpp_new_delete MODE preload ARG --new-handler)
mark_known_defect(itest_cpp_new_handler)

# libc functions that allocate internally (strdup, getline, glob, realpath,
# ...): ten tracked neighbour blocks surround every libc allocation and are
# re-checked after each call, so damage to a neighbour is seen. tcache0 is
# registered on purpose: glibc fills freed memory only when the tcache is off
# (it skips the fill for chunks of up to about 1 KiB that go to the tcache),
# so a libc call that keeps reading a buffer it has released is seen there.
# Excluded modes:
#   excluded - not registered; the split keeps the registrations this workload had
#   mmap     - with the tunables every neighbour block past 4096 bytes becomes
#              an isolated mapping that no libc allocation can touch, so the
#              damage this workload looks for cannot be seen there at all.
add_itest_binary(itest_libc_allocators ../contract/workloads/libc_allocators.cpp)
add_itest_matrix(itest_libc_allocators itest_libc_allocators EXCLUDE baseline excluded mmap)

# The shared workload checks the libc API contract. This executable checks
# which DSO serves the public relocations and MemHawk's compatibility names.
add_itest_binary(itest_glibc_bindings)
add_itest_matrix(itest_glibc_bindings itest_glibc_bindings EXCLUDE baseline tcache0 mmap)
register_variant(itest_glibc_bindings_wrong_provider itest_glibc_bindings MODE preload
    ARG wrong-provider EXPECT_EXIT 1 EXPECT_DIAGNOSTIC "^FAIL itest_glibc_bindings: calloc resolved outside the malloc provider")

# dlopen/dlsym workload. The plugin allocates three canary blocks in its
# constructor, which runs inside the loader during dlopen, carries a __thread
# variable in the dynamic TLS model and exports functions that allocate and
# free; itest_plugin_bad references a symbol it does not define, so
# dlopen(RTLD_NOW) must reject it. In four worker threads the plugin's
# functions are called a hundred rounds each, and after that blocks cross
# threads: each thread frees, through the plugin, the blocks another thread
# allocated. The test takes both plugin paths from its environment, which
# add_itest_matrix forwards to every variant. Registered
# modes: preload, tcache0 and guard - the loader allocates through
# the profiler while a library is opened and closed, so the guard must see
# those raw blocks too. excluded - not registered; the split keeps the
# registrations this workload had
add_itest_binary(itest_dlopen ../contract/workloads/dlopen.cpp)
add_itest_matrix(itest_dlopen itest_dlopen EXCLUDE baseline excluded mmap
    ENV ITEST_PLUGIN=$<TARGET_FILE:itest_plugin> ITEST_PLUGIN_BAD=$<TARGET_FILE:itest_plugin_bad>)

# Blocks handed between threads: producer -> consumer through a static ring,
# blocks that outlive their thread, allocations and frees from thread_local
# destructors, a detached thread racing the main thread's checks, and
# allocations and frees from a thread-specific-data destructor (the profiler
# records those into its exiting-thread tracker). tcache0 is registered on
# purpose: with the tcache off, every free takes glibc's consolidating paths
# instead of handing the chunk to the freeing thread's own cache, and glibc
# fills the freed memory (it skips the fill for chunks of up to about 1 KiB
# that go to the tcache), so a block released in one thread is seen to stay
# untouched until it is reused. Only profiler modes make sense here:
#   baseline - no profiler, so there is no header for the ledger to verify;
#   excluded - not registered; the split keeps the registrations this workload had
#   mmap     - every block of this workload stays far below the tunable's
#              threshold, so the isolated-mapping paths are never reached.
add_itest_binary(itest_threads_handoff ../contract/workloads/threads_handoff.cpp)
add_itest_matrix(itest_threads_handoff itest_threads_handoff EXCLUDE baseline excluded mmap)

# Fork, exec, spawn and atfork-handler workload. Six forks drive the
# profiler's pthread_atfork handlers (registered in its constructor) while
# idle threads and the tracking worker are alive: a fork child frees one
# parent block and allocates fresh ones, a fork plus execv runs this binary
# again as a tracked child, system/popen drive the posix_spawn path, three of
# the test's own atfork handlers allocate and free, and three more fork
# children allocate right after their fork. Not a matrix test: the children
# that exit normally write their profiles into a directory of their own, one
# per registration under ITEST_OUTPUT_DIR, and never touch the parent's output
# file, whose size the parent watches across the forks; the test empties that
# directory first and checks it once every child is gone.
#   ITEST_CHILD_MEMHAWK_OPTS - the child's full MEMHAWK_OPTS: its
#                              logging.log_dir names ITEST_CHILD_OUT and no
#                              file name is given, so the profiler's default
#                              file name applies inside that directory
#   ITEST_CHILD_OUT          - the directory the children's profiles go to
#   ITEST_PROFILE            - the parent's .binpb path
# The two registrations differ only in the tunables of ENV.
function(register_fork_cases name)
    cmake_parse_arguments(FC "" "" "ENV" ${ARGN})
    set(ITEST_CHILD_OUT "${ITEST_OUTPUT_DIR}/${name}_children")
    set(ITEST_CHILD_OPTS "${ITEST_OPTS}:logging.log_dir=${ITEST_CHILD_OUT}")
    register_variant(${name} itest_fork_cases MODE preload
        ENV ${FC_ENV}
             ITEST_CHILD_MEMHAWK_OPTS=${ITEST_CHILD_OPTS}
             ITEST_CHILD_OUT=${ITEST_CHILD_OUT}
             ITEST_PROFILE=${ITEST_OUTPUT_DIR}/${name}.binpb)
endfunction()
add_itest_binary(itest_fork_cases ../contract/workloads/fork_cases.cpp)
register_fork_cases(itest_fork_cases)
register_fork_cases(itest_fork_cases_mmap
    ENV GLIBC_TUNABLES=glibc.malloc.mmap_threshold=4096:glibc.malloc.trim_threshold=8192)

# The five stress workloads that moved out of legacy/: each keeps the
# registration the test had there, preload and labelled itest only, under
# the same ctest name.
add_itest_binary(itest_fork_process ../contract/workloads/fork_process.cpp)
register_itest(itest_fork_process itest_fork_process)

add_itest_binary(itest_dl_iter_phdr ../contract/workloads/dl_iter_phdr.cpp)
register_itest(itest_dl_iter_phdr itest_dl_iter_phdr)

add_itest_binary(itest_exit_call ../contract/workloads/exit_call.cpp) # explicit exit() exercises OwnedGuards::Drain()
register_itest(itest_exit_call itest_exit_call)

add_itest_binary(itest_not_joined_threads ../contract/workloads/not_joined_threads.cpp)
register_itest(itest_not_joined_threads itest_not_joined_threads)

add_itest_binary(itest_rapid_threads ../contract/workloads/rapid_threads.cpp) # tracker ID pool under high thread churn
register_itest(itest_rapid_threads itest_rapid_threads)

# Pattern control: the ledger must be able to fail its own check. The other
# controls verify that the instrumentation behind each mode really catches the
# mistake the case commits.
add_itest_binary(itest_selfcheck ../contract/workloads/selfcheck.cpp)
register_variant(itest_selfcheck_pattern itest_selfcheck MODE preload
    ARG pattern
    EXPECT_EXIT 1 EXPECT_DIAGNOSTIC "^FAIL itest_selfcheck: pattern")
# The positive counterpart: MALLOC_PERTURB_=165 must leave every byte of a
# fresh 5000-byte block at 0x5A (165 xor 255). Unlike the controls below it
# passes while the instrumentation is in place, and turns red when the byte
# fill is missing.
register_variant(itest_selfcheck_perturb itest_selfcheck MODE preload ARG perturb)

# With the guard, the profiler's own raw blocks must catch the mistakes; the
# double free control shows that plain preload mode catches it without one.
# The child commits the mistake. JudgeMistake validates the child's signal
# and, for foreign free, the guard's diagnostic. The control then requires
# the parent's success status and its matching diagnostic.
register_variant(itest_selfcheck_overflow_guard itest_selfcheck MODE guard
    ARG overflow EXPECT_EXIT 0 EXPECT_DIAGNOSTIC "^judge: overflow: the child died from signal 11")
register_variant(itest_selfcheck_use_after_free_guard itest_selfcheck MODE guard
    ARG use_after_free EXPECT_EXIT 0 EXPECT_DIAGNOSTIC "^judge: use after free: the child died from signal 11")
register_variant(itest_selfcheck_foreign_free_guard itest_selfcheck MODE guard
    ARG foreign_free EXPECT_EXIT 0 EXPECT_DIAGNOSTIC "^judge: foreign free: the child died from signal 6")
register_variant(itest_selfcheck_double_free itest_selfcheck MODE preload
    ARG double_free EXPECT_EXIT 0 EXPECT_DIAGNOSTIC "^judge: double free: the child died from signal 6")
# The MemHawk child sometimes receives SIGSEGV where plain glibc reports SIGABRT.
mark_known_defect(itest_selfcheck_double_free)

# Control for the ledger's header check: it must be able to fail on a
# corrupted header while the profiler is loaded.
register_variant(itest_selfcheck_header itest_selfcheck MODE preload ARG header
    EXPECT_EXIT 1 EXPECT_DIAGNOSTIC "^FAIL itest_selfcheck: the header size does not match")

# Pre-init allocations handed over to the initialized path: allocations from
# .preinit_array take the profiler's mmap fallback, and the first realloc after
# initialization must hand each of them over to the tracked path. Only profiler
# modes make sense here: baseline has no header to verify, and in excluded mode
# the handed-over block carries no trace id.
add_itest_binary(itest_preinit_alloc)
add_itest_matrix(itest_preinit_alloc itest_preinit_alloc EXCLUDE baseline excluded mmap)
add_itest_binary(itest_bootstrap_realloc_zero)
register_variant(itest_bootstrap_realloc_zero itest_bootstrap_realloc_zero MODE preload)
mark_known_defect(itest_bootstrap_realloc_zero)

# The checker runs outside the profiler and reads the child's final summary.
add_itest_binary(itest_profile_record)
add_test(NAME itest_profile_record
    COMMAND "${CMAKE_COMMAND}"
        "-Dworkload=$<TARGET_FILE:itest_profile_record>"
        "-Dprofiler=$<TARGET_FILE:memhawk>"
        "-Dprofiler_opts=${ITEST_OPTS}"
        "-Dtest_env=${ITEST_ENV}"
        "-Doutput_dir=${ITEST_OUTPUT_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_profile_record.cmake")
set_tests_properties(itest_profile_record PROPERTIES TIMEOUT 30 LABELS "itest;preload")

add_subdirectory(profile)

# Audit A11: a needed library registers its allocating handlers before MemHawk.
add_itest_binary(itest_fork_handlers ../contract/workloads/fork_handlers.cpp)
target_link_libraries(itest_fork_handlers PRIVATE contract_early_handlers)
register_variant(itest_fork_handlers itest_fork_handlers MODE preload
    OPTS memhawk.writers.proto_writer.enabled=false)
mark_known_defect(itest_fork_handlers)

include(../contract/register_exit_order.cmake)
add_itest_binary(itest_exit_order ../contract/workloads/exit_order.cpp)
target_link_libraries(itest_exit_order PRIVATE itest_exit_order_lib)
register_exit_order_case(itest_exit_order itest_exit_order preload)
register_exit_order_case(itest_exit_order_guard itest_exit_order guard)
register_exit_order_case(itest_exit_order_explicit itest_exit_order preload exit)
register_exit_order_case(itest_exit_order_explicit_guard itest_exit_order guard exit)

# Like fork_cases, this workload has no guard variant. Each exec child uses
# the default PID-based filename in a separate directory from the parent.
add_itest_binary(itest_fork_busy ../contract/workloads/fork_busy.cpp)
file(MAKE_DIRECTORY "${ITEST_OUTPUT_DIR}/itest_fork_busy_children")
register_variant(itest_fork_busy itest_fork_busy MODE preload
    ENV ITEST_CHILD_MEMHAWK_OPTS=${ITEST_OPTS}:logging.log_dir=${ITEST_OUTPUT_DIR}/itest_fork_busy_children)

add_itest_binary(itest_dlopen_threads ../contract/workloads/dlopen_threads.cpp)
add_dependencies(itest_dlopen_threads itest_reusable_plugin)
# Both preload and guard reached the 30-second timeout on concurrent load
# and unload. Keep both behaviors visible in CTest.
register_variant(itest_dlopen_threads itest_dlopen_threads MODE preload
    ENV ITEST_REUSABLE_PLUGIN=$<TARGET_FILE:itest_reusable_plugin>)
register_variant(itest_dlopen_threads_guard itest_dlopen_threads MODE guard
    ENV ITEST_REUSABLE_PLUGIN=$<TARGET_FILE:itest_reusable_plugin>)
mark_known_defect(itest_dlopen_threads itest_dlopen_threads_guard)

add_itest_binary(itest_tls_plugin ../contract/workloads/tls_plugin.cpp)
add_dependencies(itest_tls_plugin itest_tls_plugin_lib)
register_variant(itest_tls_plugin itest_tls_plugin MODE preload ENV ITEST_TLS_PLUGIN=$<TARGET_FILE:itest_tls_plugin_lib>)
register_variant(itest_tls_plugin_guard itest_tls_plugin MODE guard ENV ITEST_TLS_PLUGIN=$<TARGET_FILE:itest_tls_plugin_lib>)

add_itest_binary(itest_realloc_threads ../contract/workloads/realloc_threads.cpp)
register_variant(itest_realloc_threads itest_realloc_threads MODE preload)
register_variant(itest_realloc_threads_guard itest_realloc_threads MODE guard)
