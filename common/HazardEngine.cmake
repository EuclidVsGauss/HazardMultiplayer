# Builds the Hazard: Revenge engine (src/ and win2sdl/ of the HazardRevenge submodule) plus the multiplayer runtime in common/ as one static library.
#
#   include(<repo>/common/HazardEngine.cmake)
#   hz_add_engine(hazard_mp_engine)
#   target_link_libraries(my_exe PRIVATE hazard_mp_engine)
#
# src/ is used as is. The few engine files the multiplayer runtime has to hook are copied and patched at
# configure time by common/tools/prepare_engine.py (see common/engine_patches.json); the copies replace the
# originals in this build only.

get_filename_component(HZ_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# The engine source: https://github.com/EuclidVsGauss/HazardRevenge, checked out as the HazardRevenge/
# submodule (git clone --recursive, or git submodule update --init). -DHZ_ENGINE_DIR=<path> uses another checkout.
set(HZ_ENGINE_DIR "${HZ_ROOT}/HazardRevenge" CACHE PATH "HazardRevenge checkout (engine source)")
get_filename_component(HZ_ENGINE "${HZ_ENGINE_DIR}" ABSOLUTE)
if(NOT EXISTS "${HZ_ENGINE}/src/globals.cpp" OR NOT EXISTS "${HZ_ENGINE}/win2sdl/sdl3/windows.cpp")
  message(FATAL_ERROR "Engine source not found in ${HZ_ENGINE}. Run: git submodule update --init "
    "(or pass -DHZ_ENGINE_DIR=<HazardRevenge checkout>)")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

function(hz_find_sdl3 out_var)
  find_package(SDL3 CONFIG QUIET)
  if(TARGET SDL3::SDL3)
    set(${out_var} SDL3::SDL3 PARENT_SCOPE)
    return()
  endif()
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(HZSDL3 QUIET IMPORTED_TARGET sdl3)
    if(TARGET PkgConfig::HZSDL3)
      set(${out_var} PkgConfig::HZSDL3 PARENT_SCOPE)
      return()
    endif()
  endif()
  include(FetchContent)
  FetchContent_Declare(SDL GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-3.2.0 GIT_SHALLOW TRUE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(SDL)
  set(${out_var} SDL3::SDL3 PARENT_SCOPE)
endfunction()

function(hz_add_engine target)
  set(out_dir "${CMAKE_BINARY_DIR}/hz_engine")
  execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${HZ_ROOT}/common/tools/prepare_engine.py" "${HZ_ROOT}" "${HZ_ENGINE}" "${out_dir}"
    OUTPUT_VARIABLE patched_lines
    RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "prepare_engine.py failed (a patch in common/engine_patches.json no longer matches the engine source?)")
  endif()

  file(GLOB_RECURSE engine_sources CONFIGURE_DEPENDS "${HZ_ENGINE}/src/cpp/*.cpp")
  list(FILTER engine_sources EXCLUDE REGEX "/__callback/")
  list(APPEND engine_sources
    "${HZ_ENGINE}/src/globals.cpp"
    "${HZ_ENGINE}/src/cpp/__callback/GameLoopCallback.sdl3.cpp"
    "${HZ_ENGINE}/win2sdl/sdl3/windows.cpp"
    "${HZ_ENGINE}/win2sdl/sdl3/audio.cpp"
    "${HZ_ENGINE}/win2sdl/sdl3/graphics.cpp")

  # Swap patched copies in. Each output line is "<rel>;<abs>", so the whole output is a flat list of pairs.
  string(STRIP "${patched_lines}" patched_lines)
  string(REPLACE "\n" ";" patched_lines "${patched_lines}")
  set(i 0)
  list(LENGTH patched_lines n)
  while(i LESS n)
    list(GET patched_lines ${i} rel)
    math(EXPR j "${i} + 1")
    list(GET patched_lines ${j} abs)
    if(rel MATCHES "\\.cpp$")
      list(REMOVE_ITEM engine_sources "${HZ_ENGINE}/${rel}")
      list(APPEND engine_sources "${abs}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HZ_ENGINE}/${rel}")
    math(EXPR i "${i} + 2")
  endwhile()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${HZ_ROOT}/common/engine_patches.json" "${HZ_ROOT}/common/tools/prepare_engine.py")

  file(GLOB common_sources CONFIGURE_DEPENDS "${HZ_ROOT}/common/src/*.cpp")
  file(GLOB fingerprint_inputs CONFIGURE_DEPENDS "${HZ_ROOT}/common/src/*" "${HZ_ROOT}/common/include/mp/*")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${fingerprint_inputs})

  hz_find_sdl3(sdl_target)

  add_library(${target} STATIC ${engine_sources} ${common_sources})
  target_compile_features(${target} PUBLIC cxx_std_17)
  # Order matters: patched headers shadow src/hpp.
  target_include_directories(${target} BEFORE PUBLIC
    "${out_dir}/include"
    "${HZ_ENGINE}/src/hpp"
    "${HZ_ENGINE}/win2sdl"
    "${HZ_ENGINE}/win2sdl/sdl3"
    "${HZ_ROOT}/common/include"
    "${HZ_ROOT}/messages/include")
  target_compile_definitions(${target} PUBLIC HZ_MULTIPLAYER=1)
  if(NOT MSVC)
    # Lockstep: both sides must compute bit-identical results. No FMA contraction, wrapping signed overflow
    # (PseudoRng relies on it), no strict-aliasing assumptions (the decompiled code type-puns).
    target_compile_options(${target} PUBLIC -ffp-contract=off -fwrapv -fno-strict-aliasing -fdeclspec
      -Wno-unknown-pragmas -Wno-deprecated-declarations)
    target_compile_options(${target} PRIVATE -w
      -include "${HZ_ROOT}/common/include/mp/EngineCompat.h")
  endif()
  target_link_libraries(${target} PUBLIC ${sdl_target})
endfunction()
