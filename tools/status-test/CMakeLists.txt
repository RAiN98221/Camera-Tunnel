# The self-test also checks what the host program reports as a stream comes and
# goes, so the two host files that decide that are built in.
add_executable(status-test
    main.cpp
    ${CMAKE_SOURCE_DIR}/host/status.cpp
    ${CMAKE_SOURCE_DIR}/host/vmstatus.cpp)
target_link_libraries(status-test PRIVATE cameratunnel-common)
