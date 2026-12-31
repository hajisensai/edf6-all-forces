# Draw packets (src/draw) and what is drawn through them.
add_executable(submit11_test EXCLUDE_FROM_ALL tests/submit11_test.cpp src/draw/submit11.cpp)
target_include_directories(submit11_test PRIVATE src common)
target_link_libraries(submit11_test PRIVATE d3d11 d3dcompiler dxguid)
target_compile_options(submit11_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks submit11_test)
add_test(NAME submit11 COMMAND submit11_test)
set_tests_properties(submit11 PROPERTIES TIMEOUT 170)

add_executable(radar_dots_test EXCLUDE_FROM_ALL tests/radar_dots_test.cpp src/draw/submit11.cpp
    src/radar_dots.cpp src/radar_dots_shader.cpp src/radar_dots_draw.cpp)
target_include_directories(radar_dots_test PRIVATE src common)
target_link_libraries(radar_dots_test PRIVATE d3d11 d3dcompiler)
target_compile_options(radar_dots_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks radar_dots_test)
add_test(NAME radar_dots COMMAND radar_dots_test "${EDF6_NATIVE_DLL}")
set_tests_properties(radar_dots PROPERTIES TIMEOUT 170)

target_sources(EDF6VehicleCrew PRIVATE src/draw/submit11.cpp src/radar_dots.cpp src/radar_dots_shader.cpp
    src/radar_dots_draw.cpp src/radar_dots_native.cpp)
add_test(NAME radar_dots_guard COMMAND "${EDF6_GUARDS}" --root "${CMAKE_SOURCE_DIR}" radar_dots_guard)
