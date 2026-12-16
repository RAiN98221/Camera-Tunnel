add_executable(source-test main.cpp)
target_include_directories(source-test PRIVATE "${CMAKE_SOURCE_DIR}")
target_link_libraries(source-test PRIVATE mfplat mf mfreadwrite mfuuid ole32)
add_dependencies(source-test cameratunnel-guest)
