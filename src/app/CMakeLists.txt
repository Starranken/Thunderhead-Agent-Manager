qt_add_executable(thunderhead
    main.cpp
)

set_target_properties(thunderhead PROPERTIES
    OUTPUT_NAME "Thunderhead"
    WIN32_EXECUTABLE ON
)

target_link_libraries(thunderhead PRIVATE thunderhead_gui thunderhead_warnings)

include(GNUInstallDirs)
install(TARGETS thunderhead
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# `cmake --install` also copies the Qt libraries next to the app, so the
# install folder runs on a machine without Qt. Supported on Windows by all
# our Qt versions, and on Linux from Qt 6.5.
if(WIN32 OR Qt6_VERSION VERSION_GREATER_EQUAL 6.5)
    qt_generate_deploy_app_script(
        TARGET thunderhead
        OUTPUT_SCRIPT deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT ${deploy_script})
endif()
