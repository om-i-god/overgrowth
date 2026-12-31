cmake_minimum_required(VERSION 3.20)
project(overgrowth VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(APPLE)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "")
endif()

option(OVERGROWTH_BUILD_PLUGIN "Build the OBS plugin (needs deps/obs-studio headers + OBS.app)" ON)

file(GLOB OG_CORE_SRC CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/core/*.c")
add_library(og_core STATIC ${OG_CORE_SRC})
target_include_directories(og_core PUBLIC src)
set_target_properties(og_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  # C4013: implicit function declaration — an error everywhere else, only a warning in MSVC C
  target_compile_options(og_core PRIVATE /W3 /we4013)
  target_compile_definitions(og_core PUBLIC _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
else()
  target_compile_options(og_core PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  target_link_libraries(og_core PUBLIC m)
endif()
find_package(Threads REQUIRED)
target_link_libraries(og_core PUBLIC Threads::Threads)

enable_testing()
# og_test(<name>): tests/test_<name>.c -> og_<name>_tests, registered with ctest.
function(og_test name)
  add_executable(og_${name}_tests tests/test_${name}.c)
  target_link_libraries(og_${name}_tests PRIVATE og_core)
  target_include_directories(og_${name}_tests PRIVATE tests)
  target_compile_definitions(og_${name}_tests PRIVATE OG_DATA_DIR="${CMAKE_SOURCE_DIR}/data")
  add_test(NAME ${name} COMMAND og_${name}_tests)
endfunction()

og_test(audio)
og_test(world)
og_test(pad)
og_test(gamepad_logic)

# og_obs_module(<target> <data dir> <sources...>): an OBS plugin module linked against og_core.
# macOS: <target>.plugin bundle with <data dir> in Contents/Resources. Windows: <target>.dll staged as
# build/stage/<target>/{<target>.dll,data} (OBS 33's layout of C:/ProgramData/obs-studio/plugins/<target>).
function(og_obs_module name datadir)
  add_library(${name} MODULE ${ARGN})
  target_include_directories(${name} PRIVATE "${OBS_SRC}/libobs" "${GEN_INC}" "${CMAKE_SOURCE_DIR}/deps/simde" src)
  if(APPLE)
    target_link_libraries(${name} PRIVATE og_core "-F${OBS_APP}/Contents/Frameworks" "-framework libobs")
    target_compile_options(${name} PRIVATE -Wall -Wno-unused-parameter -Wno-deprecated-declarations)
    set_target_properties(${name} PROPERTIES
      BUNDLE TRUE
      BUNDLE_EXTENSION plugin
      OUTPUT_NAME ${name}
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/src/obs/Info.plist.in"
      MACOSX_BUNDLE_GUI_IDENTIFIER "wtf.omigod.${name}"
      MACOSX_BUNDLE_BUNDLE_NAME ${name}
      MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
      BUILD_WITH_INSTALL_RPATH TRUE
      INSTALL_RPATH "@executable_path/../Frameworks")
    file(GLOB_RECURSE DATA_FILES RELATIVE "${CMAKE_SOURCE_DIR}/${datadir}" "${CMAKE_SOURCE_DIR}/${datadir}/*")
    foreach(f ${DATA_FILES})
      get_filename_component(d "${f}" DIRECTORY)
      target_sources(${name} PRIVATE "${datadir}/${f}")
      set_source_files_properties("${datadir}/${f}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${d}")
    endforeach()
  else()
    target_include_directories(${name} PRIVATE "${OBS_SRC}/deps/w32-pthreads")
    target_link_libraries(${name} PRIVATE og_core "${OBS_LIB}" "${PTHREADS_LIB}")
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(${name} PRIVATE "$<$<COMPILE_LANGUAGE:C>:/W3>" "$<$<COMPILE_LANGUAGE:C>:/we4013>")
    set_target_properties(${name} PROPERTIES OUTPUT_NAME ${name} PREFIX "")
    set(STAGE "${CMAKE_BINARY_DIR}/stage/${name}")
    add_custom_command(TARGET ${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "${STAGE}"
      COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${name}>" "${STAGE}/"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/${datadir}" "${STAGE}/data")
  endif()
endfunction()

set(OG_OBS_OK OFF)
if(OVERGROWTH_BUILD_PLUGIN AND APPLE)
  set(OBS_SRC "${CMAKE_SOURCE_DIR}/deps/obs-studio" CACHE PATH "obs-studio source (headers)")
  set(OBS_APP "/Applications/OBS.app" CACHE PATH "OBS.app to link against")
  if(EXISTS "${OBS_SRC}/libobs/obs-module.h")
    set(GEN_INC "${CMAKE_BINARY_DIR}/generated")
    file(WRITE "${GEN_INC}/obsconfig.h"
      "#pragma once\n#define OBS_DATA_PATH \"../Resources\"\n#define OBS_PLUGIN_PATH \"../PlugIns\"\n#define OBS_PLUGIN_DESTINATION \"PlugIns\"\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n#define OBS_INSTALL_PREFIX \"\"\n")
    set(OG_OBS_OK ON)
  else()
    message(WARNING "deps/obs-studio not found — skipping OBS plugin. Run tools/fetch-deps.sh")
  endif()
endif()

# Windows: build the dll against libobs headers + import libraries for OBS's own dlls
# (OBS_LIB = obs.lib, PTHREADS_LIB = w32-pthreads.lib).
if(OVERGROWTH_BUILD_PLUGIN AND WIN32)
  set(OBS_SRC "${CMAKE_SOURCE_DIR}/deps/obs-studio" CACHE PATH "obs-studio source (headers)")
  set(OBS_LIB "" CACHE FILEPATH "import library for obs.dll")
  set(PTHREADS_LIB "" CACHE FILEPATH "import library for w32-pthreads.dll")
  set(FRONTEND_LIB "" CACHE FILEPATH "import library for obs-frontend-api.dll (the game controller reader)")
  if(EXISTS "${OBS_SRC}/libobs/obs-module.h" AND EXISTS "${OBS_LIB}" AND EXISTS "${PTHREADS_LIB}")
    set(GEN_INC "${CMAKE_BINARY_DIR}/generated")
    file(WRITE "${GEN_INC}/obsconfig.h"
      "#pragma once\n#define OBS_DATA_PATH \"../../data\"\n#define OBS_PLUGIN_PATH \"../../obs-plugins/64bit\"\n#define OBS_PLUGIN_DESTINATION \"obs-plugins/64bit\"\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n#define OBS_INSTALL_PREFIX \"\"\n")
    set(OG_OBS_OK ON)
  else()
    message(WARNING "Windows plugin needs deps/obs-studio (tools/fetch-deps.sh), -DOBS_LIB=<obs.lib> and "
      "-DPTHREADS_LIB=<w32-pthreads.lib> — skipping plugin")
  endif()
endif()


# the OBS plugin: src/obs/*.c + og_core -> build/overgrowth.plugin (macOS) / build/stage/overgrowth (Windows)
if(OG_OBS_OK)
  file(GLOB OG_OBS_SRC CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/obs/*.c")
  og_obs_module(overgrowth data ${OG_OBS_SRC})
endif()

# Game controller: Overgrowth's own reader (src/obs/og_gamepad.c), static SDL3 (gamepad/joystick/HIDAPI only, the
# same pinned tag as Recur) plus obs-frontend-api (it starts on FINISHED_LOADING). macOS: deps/sdl3 from
# tools/fetch-deps.sh; Windows: -DSDL3_DIR=<sdl3 install>/cmake and -DFRONTEND_LIB=<obs-frontend-api.lib> (CI builds
# and makes them). Without them the plugin builds, loads and runs with no reader (Recur's hand-off still plays it).
option(OVERGROWTH_GAMEPAD "Game controller reader (static SDL3 + obs-frontend-api)" ON)
set(OG_SDL_OK OFF)
if(OVERGROWTH_GAMEPAD)
  # an explicit -DSDL3_DIR wins over the search path
  find_package(SDL3 CONFIG QUIET COMPONENTS SDL3-static PATHS "${CMAKE_SOURCE_DIR}/deps/sdl3" NO_DEFAULT_PATH)
  if(SDL3_FOUND AND TARGET SDL3::SDL3-static)
    set(OG_SDL_OK ON)
  else()
    message(STATUS "Overgrowth: SDL3 not found (run tools/fetch-deps.sh, or -DSDL3_DIR=...) — building without the game controller")
  endif()
else()
  message(STATUS "Overgrowth: game controller off (OVERGROWTH_GAMEPAD=OFF)")
endif()
if(OG_OBS_OK AND OG_SDL_OK)
  if(APPLE)
    set(FRONTEND_LIB "${OBS_APP}/Contents/Frameworks/obs-frontend-api.dylib")
  endif()
  if(EXISTS "${FRONTEND_LIB}" AND EXISTS "${OBS_SRC}/frontend/api/obs-frontend-api.h")
    target_compile_definitions(overgrowth PRIVATE OG_HAVE_GAMEPAD=1)
    target_include_directories(overgrowth PRIVATE "${OBS_SRC}/frontend/api")
    target_link_libraries(overgrowth PRIVATE SDL3::SDL3-static "${FRONTEND_LIB}")
    message(STATUS "Overgrowth: game controller on (SDL ${SDL3_VERSION}, static)")
  else()
    message(STATUS "Overgrowth: obs-frontend-api not found (${OBS_SRC}/frontend/api from tools/fetch-deps.sh; Windows: "
      "-DFRONTEND_LIB=<obs-frontend-api.lib>) — building without the game controller")
  endif()
endif()
if(OG_SDL_OK)
  # og_pad_probe: the pads SDL sees, read from a non-main thread as the plugin reads them (diagnostics, no OBS)
  add_executable(og_pad_probe tools/og_pad_probe.c)
  target_link_libraries(og_pad_probe PRIVATE SDL3::SDL3-static Threads::Threads)
endif()

# headless OBS host test: loads the plugin into the real libobs with a throwaway config and renders frames
# (tools/og_host_test.c). ctest `host` runs every case but `budget` (timing needs a quiet machine). Windows
# builds the exe only (CI runs it from OBS's bin/64bit against D3D11).
if(OG_OBS_OK)
  add_executable(og_host_test tools/og_host_test.c)
  target_link_libraries(og_host_test PRIVATE og_core) # og_world drives the pixel.effect compile case
  target_include_directories(og_host_test PRIVATE "${OBS_SRC}/libobs" "${GEN_INC}" "${CMAKE_SOURCE_DIR}/deps/simde")
  if(APPLE)
    target_link_libraries(og_host_test PRIVATE "-F${OBS_APP}/Contents/Frameworks" "-framework libobs" "-Wl,-rpath,${OBS_APP}/Contents/Frameworks")
    target_compile_options(og_host_test PRIVATE -Wall -Wno-unused-parameter -Wno-deprecated-declarations)
  else()
    target_include_directories(og_host_test PRIVATE "${OBS_SRC}/deps/w32-pthreads")
    target_link_libraries(og_host_test PRIVATE "${OBS_LIB}" "${PTHREADS_LIB}")
    target_compile_definitions(og_host_test PRIVATE _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  endif()
  add_dependencies(og_host_test overgrowth)
endif()
if(OG_OBS_OK AND APPLE)
  add_test(NAME host COMMAND og_host_test "${CMAKE_BINARY_DIR}/overgrowth.plugin" "${CMAKE_BINARY_DIR}/host")
  set_tests_properties(host PROPERTIES ENVIRONMENT "OG_NO_BUDGET=1;OG_FIXED_DT=0.0166667" TIMEOUT 5400
    SKIP_RETURN_CODE 77) # 77: OBS is open, so the host left the GPU alone
endif()
