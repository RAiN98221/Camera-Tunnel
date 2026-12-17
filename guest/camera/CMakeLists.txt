add_library(cameratunnel-guest SHARED
    dll.cpp
    activator.cpp
    media_source.cpp
    media_stream.cpp
    receiver.cpp
    camera.rc               # version information
    cameratunnel-guest.def)
target_link_libraries(cameratunnel-guest PRIVATE
    cameratunnel-common
    mfplat mf mfuuid mfsensorgroup propsys ole32 advapi32)
