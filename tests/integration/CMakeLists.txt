project(integration_tests)

set(ITEST_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/output")
file(MAKE_DIRECTORY "${ITEST_OUTPUT_DIR}")

# Suppresses logging noise; proto output goes to per-test file.
# The `:` delimiter separates MEMHAWK_OPTS keys (config/parse_struct.h).
set(ITEST_OPTS "logging.log_level=5:logging.main_log=false")

# Make glibc's freed-memory fill deterministic where it applies.
set(ITEST_ENV
    "MALLOC_PERTURB_=165"
)

# The timeout of every registration.
set(ITEST_TIMEOUT 30)

# The ASan and TSan builds link their runtime into every test executable. The runtime
# defines malloc there and serves it from its own allocator: no preloaded library can
# replace it, and a preloaded profiler takes the process down in the loader. Such a build
# runs the contract suite against the runtime's allocator and lists the profiler's
# registrations as disabled.
set(ITEST_PLAIN_ALLOCATOR "libc")
set(ITEST_SANITIZER_BUILD NO)
if(ASAN OR TSAN)
    set(ITEST_SANITIZER_BUILD YES)
    set(ITEST_PLAIN_ALLOCATOR "sanitizer")
    # An oversized request returns null, as under glibc, instead of ending the process.
    if(ASAN)
        list(APPEND ITEST_ENV "ASAN_OPTIONS=allocator_may_return_null=1")
    else()
        list(APPEND ITEST_ENV "TSAN_OPTIONS=allocator_may_return_null=1")
    endif()
    # The runtimes slow process start-up considerably: contract_fork_busy takes 68 s
    # under TSan, 16 s under ASan and under a second otherwise.
    set(ITEST_TIMEOUT 300)
endif()

function(mark_known_defect)
    set_property(TEST ${ARGN} APPEND PROPERTY LABELS known-defect)
    if(MEMHAWK_SKIP_KNOWN_DEFECTS)
        set_property(TEST ${ARGN} PROPERTY DISABLED TRUE)
    endif()
endfunction()

# Cases that cannot pass under the allocator of the ASan or TSan runtimes. They are
# listed in every build and are disabled where a sanitizer runtime serves malloc because
# of the build itself.
function(skip_under_sanitizers)
    set_property(TEST ${ARGN} APPEND PROPERTY LABELS skip-under-sanitizers)
    if(ITEST_SANITIZER_BUILD)
        set_property(TEST ${ARGN} PROPERTY DISABLED TRUE)
    endif()
endfunction()

# For a directory that registers profiler runs, to call after its last registration. In
# an ASan or TSan build the executable's runtime serves malloc, so a registration that
# loads the profiler would crash in the loader. Each keeps its name and labels and is
# listed as disabled with the reason attached. A registration labelled `baseline` runs
# without the profiler and stays enabled.
function(disable_profiler_registrations_under_sanitizers)
    if(NOT ITEST_SANITIZER_BUILD)
        return()
    endif()
    get_directory_property(registrations TESTS)
    foreach(registration IN LISTS registrations)
        get_property(labels TEST ${registration} PROPERTY LABELS)
        if("itest" IN_LIST labels AND NOT "baseline" IN_LIST labels)
            set_tests_properties(${registration} PROPERTIES DISABLED TRUE)
            set_property(TEST ${registration} APPEND PROPERTY LABELS sanitizer-no-preload)
        endif()
    endforeach()
    unset(registrations)
    unset(labels)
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
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ITEST_TIMEOUT} LABELS itest)
endfunction()

# Build <name>.cpp (plus any extra sources in ARGN, e.g. a shared workload)
# as a standalone itest binary. GNU extensions are required for
# dlvsym/dl_iterate_phdr; dl is separate from libc before glibc 2.34.
function(add_itest_binary name)
    add_executable(${name} ${name}.cpp ${ARGN})
    target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
    target_link_libraries(${name} PRIVATE dl absl::core_headers)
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
        add_dependencies(${target} itest_guardalloc)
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
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ITEST_TIMEOUT})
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

if(MEMHAWK_SKIP_EXTERNAL_ITESTS OR ITEST_SANITIZER_BUILD)
    # Hide cached detections when reconfiguring an existing local build.
    set(ITEST_JEMALLOC "")
    set(ITEST_HEAPTRACK "")
    message(STATUS "integration tests: skipping external provider variants")
else()
    # Search the standard and multiarch library directories. Heaptrack puts
    # its preload library in a heaptrack subdirectory.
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
endif()

# Build a neutral workload binary: contract_<name>.cpp plus the shared
# workload sources in ARGN, against contract/itest_support.h only.
function(add_contract_binary name)
    add_executable(${name} ${name}.cpp ${ARGN})
    target_compile_definitions(${name} PRIVATE _GNU_SOURCE)
    target_link_libraries(${name} PRIVATE dl absl::core_headers)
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
        list(APPEND command "--unset=LD_PRELOAD" "ITEST_EXPECT_ALLOCATOR=${ITEST_PLAIN_ALLOCATOR}")
    endif()
    list(APPEND command ${ITEST_ENV} ${RC_ENV} "$<TARGET_FILE:${target}>")
    if(RC_ARG)
        list(APPEND command "${RC_ARG}")
    endif()
    add_itest_command(${name} "${RC_EXPECT_EXIT}" "${RC_EXPECT_DIAGNOSTIC}" ${command})
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ITEST_TIMEOUT} LABELS "contract")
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
    set_tests_properties(${name} PROPERTIES TIMEOUT ${ITEST_TIMEOUT} LABELS "contract;heaptrack")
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
