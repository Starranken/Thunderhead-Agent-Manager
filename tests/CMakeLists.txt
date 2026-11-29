# One executable per test file, each registered with CTest.
function(thunderhead_add_test name)
    cmake_parse_arguments(ARG "" "" "LIBS" ${ARGN})
    qt_add_executable(${name} ${name}.cpp)
    # Console programs on Windows, so test output reaches CTest and the CI log
    # (qt_standard_project_setup makes executables GUI programs by default).
    set_target_properties(${name} PROPERTIES WIN32_EXECUTABLE FALSE)
    target_link_libraries(${name} PRIVATE Qt6::Test thunderhead_warnings ${ARG_LIBS})
    add_test(NAME ${name} COMMAND ${name})
    # GUI tests run without a display (CI, SSH sessions).
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endfunction()

thunderhead_add_test(tst_appinfo LIBS thunderhead_core)
thunderhead_add_test(tst_workspace LIBS thunderhead_core)
thunderhead_add_test(tst_workspacestore LIBS thunderhead_core)
thunderhead_add_test(tst_activitymonitor LIBS thunderhead_core)
thunderhead_add_test(tst_permissions LIBS thunderhead_core)
thunderhead_add_test(tst_safetycore LIBS thunderhead_core)
thunderhead_add_test(tst_mainwindow LIBS thunderhead_gui)
thunderhead_add_test(tst_worldview LIBS thunderhead_gui)
thunderhead_add_test(tst_panels LIBS thunderhead_gui)
thunderhead_add_test(tst_safetypanels LIBS thunderhead_gui)
