# The build matrix of phase 0: one executable per C++23 feature the design may use.
# Each probe is its own target, so a missing feature fails alone.

cmake_minimum_required(VERSION 3.28)

# macOS builds are for Apple silicon only (design, decision 7). Both must be set before project().
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "")

project(pulsa_build_matrix LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

function(matrix_target name source)
  add_executable(${name} ${source})
  if(MSVC)
    target_compile_options(${name} PRIVATE /W4 /permissive- /utf-8 /EHsc)
  else()
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

matrix_target(about about.cpp)

file(GLOB probes CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/features/*.cpp")
foreach(source IN LISTS probes)
  get_filename_component(name "${source}" NAME_WE)
  matrix_target(f_${name} "${source}")
endforeach()

# libstdc++ keeps std::stacktrace in a library of its own.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_link_libraries(f_stacktrace PRIVATE stdc++exp)
endif()

message(STATUS "matrix: compiler=${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "matrix: standard option=${CMAKE_CXX23_STANDARD_COMPILE_OPTION} generator=${CMAKE_GENERATOR}")
if(APPLE)
  message(STATUS "matrix: architectures=${CMAKE_OSX_ARCHITECTURES} deployment target=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
