# Build-time D3DCompile. Keep the WARP reference targets on the original
# source path; only an explicit edf6_embed_dxbc(target) opts in.
option(EDF6_ENABLE_DXBC "Embed DX11 shader bytecode in the game plugin" ON)
target_sources(EDF6VehicleCrew PRIVATE src/scene_draw/occlusion_shader.cpp)
if(EDF6_ENABLE_DXBC AND WIN32 AND NOT CMAKE_CROSSCOMPILING)
    set(_dxbc_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/dxbc")
    file(MAKE_DIRECTORY "${_dxbc_dir}")
    set(_dxbc_sources src/thermal_gpu.cpp src/gpufx/gpufx_gpu.cpp src/gpufx/gpufx_compute.cpp src/radar_dots_shader.cpp
        src/scene_draw/occlusion_shader.cpp)
    add_custom_command(OUTPUT "${_dxbc_dir}/dxbc_recipes.inc"
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/dxbc_recipes.py"
                "${_dxbc_dir}/dxbc_recipes.inc"
        DEPENDS tools/dxbc_recipes.py src/gpufx/gpufx_soot.inc ${_dxbc_sources} src/gpufx/mech_worm_gpu.inc
        COMMENT "Collecting DX11 shader sources and entry points" VERBATIM)
    add_executable(edf6_dxbc_bake EXCLUDE_FROM_ALL tools/bake_dxbc.cpp "${_dxbc_dir}/dxbc_recipes.inc")
    target_include_directories(edf6_dxbc_bake PRIVATE src "${_dxbc_dir}")
    target_compile_options(edf6_dxbc_bake PRIVATE /W4 /WX /utf-8 /permissive-)
    # The tool includes the simulation's actual headers; changed constants
    # rebuild the tool and then invalidate the table. Publish only on success.
    add_custom_command(OUTPUT "${_dxbc_dir}/dxbc_table.inc"
        COMMAND edf6_dxbc_bake "${_dxbc_dir}/dxbc_table.tmp"
        COMMAND "${CMAKE_COMMAND}" -E rename "${_dxbc_dir}/dxbc_table.tmp" "${_dxbc_dir}/dxbc_table.inc"
        DEPENDS edf6_dxbc_bake "${_dxbc_dir}/dxbc_recipes.inc"
        COMMENT "Compiling embedded DX11 shaders" VERBATIM)
    add_custom_target(edf6_dxbc_table DEPENDS "${_dxbc_dir}/dxbc_table.inc")
    # Scope definitions to these units and this consumer. In particular, no
    # change to all of the unrelated plugin translation units or the tests.
    # radar_dots_draw.cpp holds no shader but names dxbc::Code, whose type the definition picks.
    set_property(SOURCE ${_dxbc_sources} src/radar_dots_draw.cpp src/embedded_dxbc.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "$<$<BOOL:$<TARGET_PROPERTY:EDF6_EMBED_DXBC>>:EDF6_EMBED_DXBC=1>")
    set_property(SOURCE src/embedded_dxbc.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${_dxbc_dir}")
endif()
function(edf6_embed_dxbc target)
    if(TARGET edf6_dxbc_table)
        add_dependencies(${target} edf6_dxbc_table)
        target_sources(${target} PRIVATE src/embedded_dxbc.cpp)
        set_property(TARGET ${target} PROPERTY EDF6_EMBED_DXBC TRUE)
    endif()
endfunction()
