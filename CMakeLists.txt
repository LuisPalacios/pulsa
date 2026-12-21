# Pulsa: a port knocking client for Windows, macOS and Linux. See docs/design.md.

cmake_minimum_required(VERSION 3.28)

# macOS builds are for Apple silicon only (design, decision 7). Both must be set before project().
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "")

project(pulsa LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Pulsa uses no C++ modules; without this, CMake looks for clang-scan-deps beside Clang.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Third-party code is compiled in and linked statically; only the system is linked dynamically
# (design, decision 7). On Windows that includes the C++ runtime, so no redistributable is needed.
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(PULSA_BUILD_TESTS "Build the unit tests" ON)
option(PULSA_BUILD_FUZZERS "Build the fuzz targets (Clang and libFuzzer; see tests/fuzz)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(PulsaWarnings)
include(PulsaVersion)
include(PulsaDependencies)

add_subdirectory(src/core)
add_subdirectory(src/cli)
add_subdirectory(src/tray)
add_subdirectory(src/settings)

# Both graphical programs carry the same application icon. The tray draws its status separately.
foreach(program IN ITEMS pulsa-tray pulsa-settings)
  if(WIN32)
    target_sources(${program} PRIVATE src/tray/windows/pulsa.rc)
    target_include_directories(${program} PRIVATE src/tray/windows)
  elseif(APPLE)
    set(icon "${CMAKE_CURRENT_SOURCE_DIR}/src/tray/macos/pulsa.icns")
    target_sources(${program} PRIVATE "${icon}")
    set_target_properties(${program} PROPERTIES RESOURCE "${icon}" MACOSX_BUNDLE_ICON_FILE pulsa.icns)
    # Re-run the post-build signature even when only the icon changed.
    set_property(TARGET ${program} APPEND PROPERTY LINK_DEPENDS "${icon}")
  endif()
endforeach()

# Keep the full build identity in each executable, including the two GUI programs.
configure_file(cmake/build-id.cpp.in "${CMAKE_BINARY_DIR}/generated/build-id.cpp" @ONLY)
foreach(program IN ITEMS pulsa pulsa-tray pulsa-settings)
  if(TARGET ${program})
    target_sources(${program} PRIVATE "${CMAKE_BINARY_DIR}/generated/build-id.cpp")
  endif()
endforeach()

if(PULSA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(PULSA_BUILD_FUZZERS)
  add_subdirectory(tests/fuzz)
endif()
