# Draw packets (src/draw) and what is drawn through them.
add_executable(submit11_test EXCLUDE_FROM_ALL tests/submit11_test.cpp src/draw/submit11.cpp)
target_include_directories(submit11_test PRIVATE src common)
target_link_libraries(submit11_test PRIVATE d3d11 d3dcompiler dxguid)
target_compile_options(submit11_test PRIVATE /W4 /WX /utf-8 /permissive-)
add_dependencies(offline_checks submit11_test)
add_test(NAME submit11 COMMAND submit11_test)
set_tests_properties(submit11 PROPERTIES TIMEOUT 170)
