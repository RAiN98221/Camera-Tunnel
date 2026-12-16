add_executable(cameratunnel-guest-setup main.cpp)
target_include_directories(cameratunnel-guest-setup PRIVATE "${CMAKE_SOURCE_DIR}")
target_link_libraries(cameratunnel-guest-setup PRIVATE mfplat mf mfuuid mfsensorgroup ole32)
