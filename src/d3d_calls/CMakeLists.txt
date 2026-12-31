# RelWithDebInfo's /Ob1 leaves every std::atomic access a function call, on a path taken by each D3D11 call.
string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
# The plugin links the first, executables the second: one CRT per link, as in common/CMakeLists.txt.
foreach(crt IN ITEMS "" _dyn)
    add_library(edf6d3dcalls${crt} STATIC EXCLUDE_FROM_ALL calls.cpp thunks.cpp)
    target_link_libraries(edf6d3dcalls${crt} PUBLIC edf6common${crt})
    target_compile_options(edf6d3dcalls${crt} PRIVATE /W4 /WX /utf-8 /permissive- /EHsc)
endforeach()
set_target_properties(edf6d3dcalls_dyn PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
