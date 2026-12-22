
project(flamegraph)

collect_project_sources(HEADERS SOURCES ${PROJECT_SOURCE_DIR})
set(HEADERS_IMPL ${HEADERS})
set(SOURCES_IMPL ${SOURCES})

add_executable(${PROJECT_NAME} ${HEADERS_IMPL} ${SOURCES_IMPL})

target_link_libraries(${PROJECT_NAME}
    PRIVATE
    absl::flat_hash_map
)

# link flamegrpah binary statically with all it's dependencies.
# The sanitizers cannot link a static executable: under them the helper stays dynamic.
if(NOT ASAN AND NOT TSAN AND NOT UBSAN)
    target_link_libraries(${PROJECT_NAME}
        PRIVATE
        -Wl,--whole-archive
        $<TARGET_FILE:absl::base>
        pthread
        -Wl,--no-whole-archive
    )

    target_link_options(${PROJECT_NAME}
        PRIVATE
        -static
    )
    set_target_properties(${PROJECT_NAME} PROPERTIES
        SKIP_INSTALL_RPATH TRUE
        INSTALL_RPATH ""
        INSTALL_RPATH_USE_LINK_PATH FALSE
    )
else()
    message(NOTICE "Link flamegraph dynamically under sanitizers")
endif()

install(TARGETS ${PROJECT_NAME}
    DESTINATION ${CMAKE_INSTALL_PREFIX}/memhawk/monitoring/clickhouse/udfs
)

memhawk_build(${PROJECT_NAME})

if(MEMHAWK_BUILD_TESTING)
    add_subdirectory(tests)
endif()
