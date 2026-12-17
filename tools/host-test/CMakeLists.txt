add_executable(host-test main.cpp)
target_link_libraries(host-test PRIVATE cameratunnel-host-parts)
target_link_options(host-test PRIVATE /DEPENDENTLOADFLAG:0x800)
