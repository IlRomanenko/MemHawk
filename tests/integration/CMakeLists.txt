project(integration_tests)

set(ITEST_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/output")
file(MAKE_DIRECTORY "${ITEST_OUTPUT_DIR}")

# Suppresses logging noise; proto output goes to per-test file.
# The `:` delimiter separates MEMHAWK_OPTS keys (config/parse_struct.h).
set(ITEST_OPTS "logging.log_level=5:logging.main_log=false")

# Deterministic freed-memory fill for every registered test: the environment
# sets MALLOC_PERTURB_=165, nothing else. MALLOC_CHECK_=3 is dropped (the
# user's ruling of 2026-11-26): on glibc 2.44 it loads nothing unless libc's
# debug library is preloaded by hand, with that library active it makes the
# plain-glibc contract run fail, and stacked after the profiler it never sees
# a raw block.
set(ITEST_ENV
    "MALLOC_PERTURB_=165"
)

function(mark_known_defect)
    set_property(TEST ${ARGN} APPEND PROPERTY LABELS known-defect)
    if(MEMHAWK_SKIP_KNOWN_DEFECTS)
        set_property(TEST ${ARGN} PROPERTY DISABLED TRUE)
    endif()
endfunction()

# Register an existing binary (built elsewhere) as an LD_PRELOAD integration test.
function(register_itest name target)
    add_test(
        NAME ${name}
        COMMAND
            ${CMAKE_COMMAND} -E env
            "LD_PRELOAD=$<TARGET_FILE:memhawk>"
            ${ITEST_ENV}
            "ITEST_MODE=preload"
            "MEMHAWK_OPTS=${ITEST_OPTS}:memhawk.writers.proto_writer.filename=${ITEST_OUTPUT_DIR}/${name}.binpb"
            $<TARGET_FILE:${target}>
    )
    set_tests_properties(${name} PROPERTIES TIMEOUT 30 LABELS itest)
endfunction()

# Build <name>.cpp (plus any extra sources in ARGN, e.g. a shared workload)
# as a standalone itest binary. GNU extensions are required for
# dlvsym/dl_iterate_phdr; dl is separate from libc before glibc 2.34.
function(add_itest_binary name)
    add_executable(${name} ${name}.cpp ${ARGN})
    target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
    target_link_libraries(${name} PRIVATE dl)
    memhawk_build(${name})
endfunction()

# Negative controls must report the expected diagnostic and exit status.
function(add_itest_command name expected_exit expected_diagnostic)
    if(expected_diagnostic)
        add_test(NAME ${name} COMMAND "${CMAKE_COMMAND}"
            "-Dexpected_exit=${expected_exit}" "-Dexpected_diagnostic=${expected_diagnostic}"
            -P "${ITEST_DIR}/verify_control.cmake" -- ${ARGN})
    else()
        add_test(NAME ${name} COMMAND ${ARGN})
    endif()
endfunction()

# Register a single mode variant of a test binary.
# MODE selects the instrumentation the binary must verify in CheckMode:
#   preload  - profiler injected via LD_PRELOAD
#   baseline - clean process, no profiler (LD_PRELOAD explicitly unset)
#   excluded - profiler injected, but the program is not tracked
#   guard    - profiler injected, with itest_guardalloc loaded after it
#   linked   - profiler linked into the binary, no LD_PRELOAD
# OPTS appends keys to MEMHAWK_OPTS (joined with `:`), ENV passes extra
# environment variables, and ARG becomes argv[1] of the binary.
# EXPECT_EXIT and EXPECT_DIAGNOSTIC specify a negative control's result.
# ENV comes after ITEST_MODE, so an ENV entry that sets ITEST_MODE overrides
# the mode of that one registration.
function(register_variant name target)
    cmake_parse_arguments(RV "" "MODE;ARG;EXPECT_EXIT;EXPECT_DIAGNOSTIC" "ENV;OPTS" ${ARGN})

    if(NOT RV_MODE)
        message(FATAL_ERROR "register_variant(${name}): MODE is required")
    endif()

    set(command "${CMAKE_COMMAND}" "-E" "env")

    if(RV_MODE STREQUAL "baseline")
        list(APPEND command "--unset=LD_PRELOAD")
    elseif(RV_MODE STREQUAL "preload" OR RV_MODE STREQUAL "excluded")
        list(APPEND command "LD_PRELOAD=$<TARGET_FILE:memhawk>")
    elseif(RV_MODE STREQUAL "guard")
        list(APPEND command "LD_PRELOAD=$<TARGET_FILE:memhawk>:$<TARGET_FILE:itest_guardalloc>")
    elseif(NOT RV_MODE STREQUAL "linked")
        message(FATAL_ERROR "register_variant(${name}): unknown MODE '${RV_MODE}'")
    endif()

    list(APPEND command ${ITEST_ENV} "ITEST_MODE=${RV_MODE}")
    foreach(item ${RV_ENV})
        list(APPEND command "${item}")
    endforeach()

    # baseline has no profiler in the process, so it has no config to pass
    if(NOT RV_MODE STREQUAL "baseline")
        # keep MEMHAWK_OPTS one argument with `:` separators (config/parse_struct.h)
        set(opts "${ITEST_OPTS}")
        if(RV_MODE STREQUAL "excluded" AND NOT RV_OPTS)
            # nothing matches this program name: hooks stay active, tracking off
            set(opts "${opts}:progname_regex=nomatch")
        endif()
        foreach(item ${RV_OPTS})
            set(opts "${opts}:${item}")
        endforeach()
        list(APPEND command
            "MEMHAWK_OPTS=${opts}:memhawk.writers.proto_writer.filename=${ITEST_OUTPUT_DIR}/${name}.binpb")
    endif()

    list(APPEND command "$<TARGET_FILE:${target}>")
    if(RV_ARG)
        list(APPEND command "${RV_ARG}")
    endif()

    add_itest_command(${name} "${RV_EXPECT_EXIT}" "${RV_EXPECT_DIAGNOSTIC}" ${command})
    set_tests_properties(${name} PROPERTIES TIMEOUT 30)
    set_tests_properties(${name} PROPERTIES LABELS "itest;${RV_MODE}")
endfunction()

# Register the standard mode matrix of a test binary: <name> for preload and
# <name>_<mode> for the rest. `linked` is never registered here: it needs a
# binary that links the profiler directly, which the matrix cannot provide —
# register such variants by hand through register_variant when one exists.
# tcache0 and mmap are preload variants that move glibc's allocator onto its
# slow paths via tunables. ENV entries are forwarded to every variant, on top
# of the tunables the tcache0 and mmap variants set for themselves.
function(add_itest_matrix name target)
    cmake_parse_arguments(MX "" "" "EXCLUDE;ENV" ${ARGN})

    if(NOT "preload" IN_LIST MX_EXCLUDE)
        register_variant(${name} ${target} MODE preload ENV ${MX_ENV})
    endif()
    if(NOT "baseline" IN_LIST MX_EXCLUDE)
        register_variant(${name}_baseline ${target} MODE baseline ENV ${MX_ENV})
    endif()
    if(NOT "excluded" IN_LIST MX_EXCLUDE)
        register_variant(${name}_excluded ${target} MODE excluded ENV ${MX_ENV})
    endif()
    if(NOT "guard" IN_LIST MX_EXCLUDE)
        register_variant(${name}_guard ${target} MODE guard ENV ${MX_ENV})
    endif()
    if(NOT "tcache0" IN_LIST MX_EXCLUDE)
        register_variant(${name}_tcache0 ${target} MODE preload
            ENV "GLIBC_TUNABLES=glibc.malloc.tcache_count=0" ${MX_ENV})
    endif()
    if(NOT "mmap" IN_LIST MX_EXCLUDE)
        register_variant(${name}_mmap ${target} MODE preload
            ENV "GLIBC_TUNABLES=glibc.malloc.mmap_threshold=4096:glibc.malloc.trim_threshold=8192" ${MX_ENV})
    endif()
endfunction()

set(ITEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# The two optional allocators are looked up at configure time and never
# installed. Both are searched in the same directories, in the same order:
# the classic ones and, since Debian and Ubuntu keep a library under
# /usr/lib/<target architecture>/ - the multiarch directory that
# CMAKE_LIBRARY_ARCHITECTURE names - that one and its /usr/local counterpart.
# heaptrack keeps its preload library in a heaptrack subdirectory of each.
# find_file caches a miss as well as a hit: a library installed after the
# first configure is found only once its cache entry has been cleared
# (ITEST_JEMALLOC or ITEST_HEAPTRACK in CMakeCache.txt), or the whole cache was.
set(ITEST_JEMALLOC_PATHS /usr/lib /usr/lib64 /usr/local/lib /usr/local/lib64)
set(ITEST_HEAPTRACK_PATHS /usr/lib/heaptrack /usr/lib64/heaptrack /usr/local/lib/heaptrack
    /usr/local/lib64/heaptrack)
if(CMAKE_LIBRARY_ARCHITECTURE)
    list(APPEND ITEST_JEMALLOC_PATHS
        /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE} /usr/local/lib/${CMAKE_LIBRARY_ARCHITECTURE})
    list(APPEND ITEST_HEAPTRACK_PATHS
        /usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/heaptrack
        /usr/local/lib/${CMAKE_LIBRARY_ARCHITECTURE}/heaptrack)
endif()
find_file(ITEST_JEMALLOC NAMES libjemalloc.so.2 PATHS ${ITEST_JEMALLOC_PATHS} NO_DEFAULT_PATH)
find_file(ITEST_HEAPTRACK NAMES libheaptrack_preload.so PATHS ${ITEST_HEAPTRACK_PATHS} NO_DEFAULT_PATH)

# One status line per allocator: where it was found, or that it is missing and
# its contract registrations are therefore not created.
if(ITEST_JEMALLOC)
    message(STATUS "integration tests: jemalloc found at ${ITEST_JEMALLOC}")
else()
    message(STATUS "integration tests: libjemalloc.so.2 not found; the jemalloc registrations are not created")
endif()
if(ITEST_HEAPTRACK)
    message(STATUS "integration tests: heaptrack found at ${ITEST_HEAPTRACK}")
else()
    message(STATUS "integration tests: libheaptrack_preload.so not found; the heaptrack registrations are not created")
endif()

# Build a neutral workload binary: contract_<name>.cpp plus the shared
# workload sources in ARGN, against contract/itest_support.h only.
function(add_contract_binary name)
    add_executable(${name} ${name}.cpp ${ARGN})
    target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
    target_link_libraries(${name} PRIVATE dl)
    memhawk_build(${name})
endfunction()

# One allocator-agnostic registration of a neutral binary. PRELOAD names a
# library that replaces the profiler; without it LD_PRELOAD is unset. ENV
# adds variables on top of ITEST_ENV, and ARG becomes argv[1]. EXPECT_EXIT and
# EXPECT_DIAGNOSTIC specify a negative control's result. TARGET names the binary
# to run and defaults to NAME: an allocator variant registers the plain
# binary of the workload under a name of its own.
function(register_contract name)
    cmake_parse_arguments(RC "" "PRELOAD;ARG;EXPECT_EXIT;EXPECT_DIAGNOSTIC;TARGET" "ENV" ${ARGN})
    set(target "${name}")
    if(RC_TARGET)
        set(target "${RC_TARGET}")
    endif()
    set(command "${CMAKE_COMMAND}" "-E" "env")
    if(RC_PRELOAD)
        list(APPEND command "LD_PRELOAD=${RC_PRELOAD}" "ITEST_EXPECT_ALLOCATOR=${RC_PRELOAD}")
    else()
        list(APPEND command "--unset=LD_PRELOAD" "ITEST_EXPECT_ALLOCATOR=libc")
    endif()
    list(APPEND command ${ITEST_ENV} ${RC_ENV} "$<TARGET_FILE:${target}>")
    if(RC_ARG)
        list(APPEND command "${RC_ARG}")
    endif()
    add_itest_command(${name} "${RC_EXPECT_EXIT}" "${RC_EXPECT_DIAGNOSTIC}" ${command})
    set_tests_properties(${name} PROPERTIES TIMEOUT 30 LABELS "contract")
endfunction()

# heaptrack's preload library alone. It leaves one text dump per process,
# heaptrack.<pid>, in the working directory at exit: the run gets a
# directory of its own and loses it afterwards. TARGET names the binary to
# run and defaults to NAME, like on register_contract.
function(register_contract_heaptrack name)
    cmake_parse_arguments(RH "" "ARG;TARGET" "ENV" ${ARGN})
    set(target "${name}")
    if(RH_TARGET)
        set(target "${RH_TARGET}")
    endif()
    set(dir "${ITEST_OUTPUT_DIR}/heaptrack/${name}")
    set(command sh "${ITEST_DIR}/contract/run_under_heaptrack.sh" "${dir}"
        "${CMAKE_COMMAND}" "-E" "env" "LD_PRELOAD=${ITEST_HEAPTRACK}"
        "ITEST_EXPECT_ALLOCATOR=${ITEST_HEAPTRACK}" ${ITEST_ENV} ${RH_ENV} "$<TARGET_FILE:${target}>")
    if(RH_ARG)
        list(APPEND command "${RH_ARG}")
    endif()
    add_test(NAME ${name} COMMAND ${command})
    set_tests_properties(${name} PROPERTIES TIMEOUT 30 LABELS "contract;heaptrack")
endfunction()

# contract_<name> under plain glibc, plus contract_<name>_jemalloc and
# contract_<name>_heaptrack when found. KNOWN_DEFECTS names affected providers.
# Affected tests stay registered even when their execution is disabled.
function(add_contract_matrix name)
    cmake_parse_arguments(CM "" "ARG;TARGET" "ENV;KNOWN_DEFECTS" ${ARGN})
    if(NOT CM_TARGET)
        set(CM_TARGET "contract_${name}")
    endif()
    set(args TARGET "${CM_TARGET}")
    if(CM_ARG)
        list(APPEND args ARG "${CM_ARG}")
    endif()
    list(APPEND args ENV ${CM_ENV})
    register_contract("contract_${name}" ${args})
    if(ITEST_JEMALLOC)
        register_contract("contract_${name}_jemalloc" PRELOAD "${ITEST_JEMALLOC}" ${args})
        set_tests_properties("contract_${name}_jemalloc" PROPERTIES LABELS "contract;jemalloc")
    endif()
    if(ITEST_HEAPTRACK)
        register_contract_heaptrack("contract_${name}_heaptrack" ${args})
    endif()
    foreach(provider IN LISTS CM_KNOWN_DEFECTS)
        if(TEST "contract_${name}_${provider}")
            mark_known_defect("contract_${name}_${provider}")
        endif()
    endforeach()
endfunction()

# The two suites of the split: contract/ registers the allocator-agnostic
# runs of the shared workloads, memhawk/ the profiler-specific ones.
add_subdirectory(memhawk)
add_subdirectory(contract)
