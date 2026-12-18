# The Ubuntu side of Camera Tunnel. A project of its own: the top-level one is
# MSVC on Windows only. Built and tested by .github/workflows/linux.yml.
#
#   cmake -S linux -B build-linux -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-linux && ctest --test-dir build-linux
cmake_minimum_required(VERSION 3.25)

project(CameraTunnelLinux LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "This is the Ubuntu side; on Windows build the top-level project.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_compile_options(-Wall -Wextra -Wpedantic -Werror -fstack-protector-strong)
add_compile_definitions(_GNU_SOURCE $<$<CONFIG:Release>:_FORTIFY_SOURCE=3>)
add_link_options(-pie -Wl,-z,relro,-z,now)

# The camera device and the question whether an app is using it.
add_library(camera-tunnel-parts STATIC loopback.cpp usage.cpp)
target_include_directories(camera-tunnel-parts PUBLIC "${CMAKE_SOURCE_DIR}/..")

# Increment 1: shows a test picture and prints what it notices.
add_executable(camera-tunnel-probe probe.cpp)
target_link_libraries(camera-tunnel-probe PRIVATE camera-tunnel-parts)

enable_testing()
add_executable(usage-test tests/usage_test.cpp)
target_link_libraries(usage-test PRIVATE camera-tunnel-parts)
add_test(NAME usage COMMAND usage-test)
