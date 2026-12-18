# The parts of the host program that tools/host-test checks on their own:
# settings and install paths, install and remove, the runtime check, the
# control pipe's client and the setup window's wording.
add_library(cameratunnel-host-parts STATIC
    install.cpp
    pipe_client.cpp
    runtime_setup.cpp
    runtimes.cpp
    settings.cpp
    setup_text.cpp)
target_link_libraries(cameratunnel-host-parts PUBLIC
    cameratunnel-common
    ole32 oleaut32 shell32 advapi32 uuid
    winhttp wintrust crypt32)  # runtime_setup: the download and its signature

add_executable(cameratunnel-host WIN32
    main.cpp
    capture.cpp
    control.cpp
    convert.cpp
    engine.cpp
    server.cpp
    setup_window.cpp
    status.cpp
    tray.cpp
    vmstatus.cpp
    host.rc          # icons and version information
    host.manifest)   # merged into the program by the linker
target_link_libraries(cameratunnel-host PRIVATE
    cameratunnel-host-parts
    cameratunnel-window-kit
    strmiids)

# Windows DLLs are loaded from the system folder only, never from the folder
# the program is in (see cameratunnel_system_dlls_only). That folder belongs
# to the user, and the program has to get as far as refusing to run when it is
# started with administrator rights (main.cpp) before anything else is loaded.
cameratunnel_system_dlls_only(cameratunnel-host
    ole32.dll oleaut32.dll shell32.dll ws2_32.dll advapi32.dll user32.dll wtsapi32.dll version.dll
    gdiplus.dll dwmapi.dll comctl32.dll gdi32.dll winhttp.dll wintrust.dll crypt32.dll)
