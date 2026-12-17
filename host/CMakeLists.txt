add_executable(cameratunnel-host WIN32
    main.cpp
    capture.cpp
    control.cpp
    convert.cpp
    engine.cpp
    install.cpp
    server.cpp
    settings.cpp
    status.cpp
    tray.cpp
    vmstatus.cpp
    host.rc          # icons and version information
    host.manifest)   # merged into the program by the linker
target_link_libraries(cameratunnel-host PRIVATE
    cameratunnel-common
    strmiids ole32 oleaut32 shell32 advapi32 uuid)

# Windows DLLs this program is linked against are loaded from the system
# folder only, never from the folder the program is in. That folder belongs to
# the user, and the program has to get as far as refusing to run when it is
# started with administrator rights (main.cpp) before anything else is loaded.
target_link_options(cameratunnel-host PRIVATE /DEPENDENTLOADFLAG:0x800)
