add_executable(cameratunnel-host WIN32
    main.cpp
    capture.cpp
    convert.cpp
    server.cpp)
target_link_libraries(cameratunnel-host PRIVATE
    cameratunnel-common
    strmiids ole32 oleaut32 shell32 advapi32)
