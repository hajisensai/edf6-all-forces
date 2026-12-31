# The scene's draws (src/scene_draw): measured first, then rewritten.
set(scene_native_tests scene_occlusion scene_terrain scene_map_poses scene_view_events)
foreach(name scene_measure material_key ${scene_native_tests})
    add_executable(${name}_test EXCLUDE_FROM_ALL tests/${name}_test.cpp)
    target_include_directories(${name}_test PRIVATE src common)
    target_compile_options(${name}_test PRIVATE /W4 /WX /utf-8 /permissive-)
    add_dependencies(offline_checks ${name}_test)
    if(name IN_LIST scene_native_tests)
        target_link_libraries(${name}_test PRIVATE edf6common d3d11 dxgi d3dcompiler)
        add_test(NAME ${name} COMMAND ${name}_test "${EDF6_NATIVE_DLL}")
        set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
    elseif(name STREQUAL "material_key")
        add_test(NAME material_key COMMAND material_key_test "${EDF6_NATIVE_DLL}")
    else()
        add_test(NAME ${name} COMMAND ${name}_test)
    endif()
    set_tests_properties(${name} PROPERTIES TIMEOUT 170)
endforeach()
target_compile_definitions(scene_terrain_test PRIVATE EDF_RENDER_COVERAGE=1)
# These tests locate frame_pacing.cpp via __FILE__, which a shared cache hit can point at another worktree.
set_property(TARGET scene_measure_test scene_view_events_test PROPERTY CXX_COMPILER_LAUNCHER "")
target_sources(EDF6VehicleCrew PRIVATE
    src/scene_draw/measure.cpp
    src/scene_draw/occlusion.cpp
    src/scene_draw/terrain.cpp
    src/scene_draw/map_poses.cpp)
