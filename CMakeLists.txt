cmake_minimum_required(VERSION 3.21)

project(ThunderheadAgentManager
    VERSION 0.1.0
    DESCRIPTION "A GUI manager for teams of AI agents, directed by a central agent"
    HOMEPAGE_URL "https://github.com/starranken/thunderhead-agent-manager"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(THUNDERHEAD_BUILD_TESTS "Build the unit tests" ON)
option(THUNDERHEAD_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

# Qt 6.8 LTS is the supported version. 6.4 is the oldest that builds
# (it is what Ubuntu 24.04 ships), so Linux contributors can use distro packages.
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

# Shared warning settings, applied to every target we own.
add_library(thunderhead_warnings INTERFACE)
if(MSVC)
    target_compile_options(thunderhead_warnings INTERFACE /W4 /permissive- /utf-8)
    if(THUNDERHEAD_WARNINGS_AS_ERRORS)
        target_compile_options(thunderhead_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(thunderhead_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
    if(THUNDERHEAD_WARNINGS_AS_ERRORS)
        target_compile_options(thunderhead_warnings INTERFACE -Werror)
    endif()
endif()

add_subdirectory(src)

if(THUNDERHEAD_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_subdirectory(tests)
endif()
