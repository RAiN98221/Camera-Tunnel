cmake_minimum_required(VERSION 3.25)

project(CameraTunnel VERSION 1.2.2 LANGUAGES CXX)  # keep in step with common/version.h

if(NOT MSVC)
    message(FATAL_ERROR "Camera Tunnel builds with MSVC on Windows only.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Camera Tunnel is x64 only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT: the binaries copied into the VM must not need a runtime install.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_options(/W4 /permissive- /utf-8)
add_compile_definitions(UNICODE _UNICODE NOMINMAX)

# All binaries land in one folder so they are easy to copy to the VM.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# VMware's VMCI sockets header ships with Workstation; it is not vendored here.
set(VMCI_SDK_INCLUDE
    "C:/Program Files/Common Files/VMware/Drivers/vmci/sockets/include"
    CACHE PATH "Folder containing vmci_sockets.h")
if(NOT EXISTS "${VMCI_SDK_INCLUDE}/vmci_sockets.h")
    message(WARNING "vmci_sockets.h not found in ${VMCI_SDK_INCLUDE}; set VMCI_SDK_INCLUDE.")
endif()

# Shared code: the wire format, the VMCI socket wrapper, the logger, the check
# on the VM's log folder, the "more rights than the desktop" test and two
# questions about a file (the same file? which version?).
add_library(cameratunnel-common STATIC
    common/vmci_socket.cpp common/log.cpp common/status_query.cpp common/admin_folder.cpp
    common/desktop_rights.cpp common/files.cpp)
target_include_directories(cameratunnel-common
    PUBLIC "${CMAKE_SOURCE_DIR}"
    PRIVATE "${VMCI_SDK_INCLUDE}")
target_link_libraries(cameratunnel-common PUBLIC ws2_32 advapi32 user32 wtsapi32 version)

# The look the windows of the VM app and of the host program share.
add_library(cameratunnel-window-kit STATIC common/window_kit.cpp)
target_link_libraries(cameratunnel-window-kit PUBLIC cameratunnel-common gdiplus dwmapi comctl32 gdi32)

# For the two programs a user starts from a folder they do not control (a
# download folder): every Windows DLL comes from the system folder, also the
# ones those DLLs need in turn. /DEPENDENTLOADFLAG covers the program's own
# imports only; a system DLL it imports still looks for its own dependencies
# in the program's folder first (advapi32 for SspiCli.dll, seen on
# 2026-12-17). So every DLL but kernel32 is delay-loaded: it is loaded at its
# first call, after SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32),
# which is the program's first statement and then holds for the dependencies
# too. List exactly what the program imports (dumpbin /imports): a name it
# does not import is a linker warning.
function(cameratunnel_system_dlls_only target)
    target_link_options(${target} PRIVATE /DEPENDENTLOADFLAG:0x800)
    foreach(dll IN LISTS ARGN)
        target_link_options(${target} PRIVATE /DELAYLOAD:${dll})
    endforeach()
    target_link_libraries(${target} PRIVATE delayimp)
endfunction()

add_subdirectory(tools/vmci-spike)       # step 2

add_subdirectory(host)                   # step 3
add_subdirectory(guest/camera)           # step 4
add_subdirectory(guest/app)              # the VM app: window, tray icon and installer
add_subdirectory(tools/source-test)      # developer test for the guest DLL
add_subdirectory(tools/status-test)      # asks the host program for its status, from the VM
add_subdirectory(tools/guest-app-test)   # developer test for the VM app
add_subdirectory(tools/host-test)        # developer test for the host program's setup parts
