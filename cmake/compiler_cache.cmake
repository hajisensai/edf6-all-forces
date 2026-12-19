# The compile cache and the debug information (include() it right after project(), before any target).
#
# Debug information: /Z7 (in the .obj) where there is any, not /Zi (a PDB every compile of a target writes through
# mspdbsrv): a compile cache can only keep a compile whose whole output is its .obj. The plugin DLLs, edf6common and
# the CMPL DLL keep it and link /DEBUG (their PDBs, for a crash dump); the executables (offline checks, tests, tools:
# never shipped, no test reads their symbols) have none and link without /DEBUG and /INCREMENTAL, which took about
# 2.5 s a link over ~400 of them (edf6_exe_no_debug_apply, at the end of the directory like cmake/toolcrt.cmake).
#
# The cache: sccache (winget install Mozilla.sccache), found on PATH or as EDF6_SCCACHE, compiles every C++ file
# through tools/cc_launcher.py, which shares one cache (%LOCALAPPDATA%\edf6-sccache) across the worktrees and keeps
# ninja's header dependencies in this one. Without sccache (CI) or with EDF6_SCCACHE=0 (environment or -D): the
# compiler as before. A checkout or a /showIncludes prefix that is not ASCII goes without the cache too (the launcher
# reads cl's output byte for byte; VSLANG=1033 in build.cmd keeps the prefix English).
include_guard(GLOBAL)

# CMakeLists.txt sets CMP0141 before project(); an older CMake (no CMP0141) keeps its /Zi and no cache would take it.
if(POLICY CMP0141)
  foreach(_edf6_config RELWITHDEBINFO DEBUG)
    # A build folder configured before CMP0141 still has /Zi in its cached flags: the format is the property's now.
    string(REGEX REPLACE "(^| )[/-]Z[iI7]( |$)" " " CMAKE_CXX_FLAGS_${_edf6_config} "${CMAKE_CXX_FLAGS_${_edf6_config}}")
    string(REGEX REPLACE "(^| )[/-]INCREMENTAL(:NO)?( |$)" " " CMAKE_EXE_LINKER_FLAGS_${_edf6_config} "${CMAKE_EXE_LINKER_FLAGS_${_edf6_config}}")
    string(REGEX REPLACE "(^| )[/-]debug( |$)" " " CMAKE_EXE_LINKER_FLAGS_${_edf6_config} "${CMAKE_EXE_LINKER_FLAGS_${_edf6_config}}")
    string(APPEND CMAKE_EXE_LINKER_FLAGS_${_edf6_config} " /INCREMENTAL:NO")
  endforeach()
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()

function(edf6_exe_no_debug_apply)
  get_directory_property(targets BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    if(type STREQUAL "EXECUTABLE")
      set_target_properties(${target} PROPERTIES MSVC_DEBUG_INFORMATION_FORMAT "")
    endif()
  endforeach()
endfunction()

macro(edf6_exe_no_debug_at_end)
  cmake_language(DEFER CALL edf6_exe_no_debug_apply)
endmacro()

set(EDF6_SCCACHE "$ENV{EDF6_SCCACHE}" CACHE STRING "sccache.exe for the compile cache (cmake/compiler_cache.cmake); 0: none; empty: from PATH")
unset(EDF6_COMPILER_LAUNCHER)
if(MSVC AND NOT EDF6_SCCACHE STREQUAL "0")
  if(EDF6_SCCACHE)
    set(_edf6_sccache "${EDF6_SCCACHE}")
  else()
    find_program(_edf6_sccache_found NAMES sccache NO_CACHE)
    set(_edf6_sccache "${_edf6_sccache_found}")
  endif()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  string(REGEX MATCH "[^ -~]" _edf6_wide "${CMAKE_SOURCE_DIR}${CMAKE_CL_SHOWINCLUDES_PREFIX}")
  if(_edf6_sccache AND EXISTS "${_edf6_sccache}" AND CMAKE_CL_SHOWINCLUDES_PREFIX AND NOT _edf6_wide)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" _edf6_root)
    # The cache's generation, in every compile's command line (tools/cc_launcher.py EPOCH): raise it when the cache
    # may have handed out a wrong object, and every build folder compiles all again. 2: preprocessor cache mode off
    # (its header list mixed up the worktrees: a playerjet.obj from before a4c2060d, LNK2019 ImpactDamage).
    set(_edf6_cache_epoch 2)
    set(EDF6_COMPILER_LAUNCHER "${Python3_EXECUTABLE};-I;-S;${CMAKE_SOURCE_DIR}/tools/cc_launcher.py;epoch=${_edf6_cache_epoch};${_edf6_root};${_edf6_sccache};${CMAKE_CL_SHOWINCLUDES_PREFIX}")
    message(STATUS "Compile cache: ${_edf6_sccache} (tools/cc_launcher.py)")
  else()
    message(STATUS "Compile cache: none (sccache not found, or a non-ASCII path / include prefix)")
  endif()
endif()
set(CMAKE_CXX_COMPILER_LAUNCHER "${EDF6_COMPILER_LAUNCHER}")
# The sccache this configure took ("" none): tools/check.py configures again when it is gone or one appeared on PATH.
if(EDF6_COMPILER_LAUNCHER)
  set(EDF6_COMPILE_CACHE "${_edf6_sccache}" CACHE INTERNAL "")
else()
  set(EDF6_COMPILE_CACHE "" CACHE INTERNAL "")
endif()
