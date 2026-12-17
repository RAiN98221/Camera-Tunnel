# The VM app, cameratunnel-guest.exe: window, tray icon and installer in one
# file, with the camera DLL embedded.

# Everything but the user interface, as a library so that the developer test
# (tools/guest-app-test) can exercise it.
add_library(cameratunnel-guest-applib STATIC
    launch.cpp
    monitor.cpp
    paths.cpp
    setup.cpp
    state.cpp
    text.cpp)
target_link_libraries(cameratunnel-guest-applib PUBLIC
    cameratunnel-common
    mfplat mf mfuuid mfsensorgroup ole32 oleaut32 uuid advapi32 shell32 version)

# The target cannot be called cameratunnel-guest (that is the DLL); the file is.
add_executable(cameratunnel-guest-app WIN32
    main.cpp
    tray.cpp
    window.cpp
    app.rc          # icons, version information and the camera DLL
    app.manifest)   # merged into the program by the linker
set_target_properties(cameratunnel-guest-app PROPERTIES OUTPUT_NAME cameratunnel-guest)
target_link_libraries(cameratunnel-guest-app PRIVATE
    cameratunnel-guest-applib
    cameratunnel-window-kit)

# app.rc embeds cameratunnel-guest.dll, which it finds through this folder.
add_dependencies(cameratunnel-guest-app cameratunnel-guest)
target_include_directories(cameratunnel-guest-app PRIVATE "$<TARGET_FILE_DIR:cameratunnel-guest>")

# Windows DLLs are loaded from the system folder only, never from the folder
# the program was started from (see cameratunnel_system_dlls_only). The
# program can run with administrator rights out of a download folder.
cameratunnel_system_dlls_only(cameratunnel-guest-app
    mfplat.dll mf.dll mfsensorgroup.dll ole32.dll oleaut32.dll shell32.dll ws2_32.dll advapi32.dll
    user32.dll wtsapi32.dll version.dll gdiplus.dll dwmapi.dll comctl32.dll gdi32.dll)
# The manifest in app.manifest states the rights it starts with.
target_link_options(cameratunnel-guest-app PRIVATE /MANIFESTUAC:NO)
