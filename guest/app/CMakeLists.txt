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
    gdiplus dwmapi comctl32 user32 gdi32)

# app.rc embeds cameratunnel-guest.dll, which it finds through this folder.
add_dependencies(cameratunnel-guest-app cameratunnel-guest)
target_include_directories(cameratunnel-guest-app PRIVATE "$<TARGET_FILE_DIR:cameratunnel-guest>")

target_link_options(cameratunnel-guest-app PRIVATE
    # Windows DLLs this program is linked against are loaded from the system
    # folder only, never from the folder the program was started from. The
    # program can run with administrator rights out of a download folder.
    /DEPENDENTLOADFLAG:0x800
    # The manifest in app.manifest states the rights it starts with.
    /MANIFESTUAC:NO)
