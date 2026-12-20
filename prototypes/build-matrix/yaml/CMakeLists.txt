# yaml-cpp built from its source at a pinned commit and linked statically (design, decision 7).
# It runs only inside the container of ../Containerfile: third-party code is never run on the host.

cmake_minimum_required(VERSION 3.28)
project(pulsa_yaml_check LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  yaml-cpp
  GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
  GIT_TAG fce6a3c2ead8ac4146e7f6345f8e34b63f989311
)
FetchContent_MakeAvailable(yaml-cpp)

add_executable(yaml_check main.cpp)
target_compile_options(yaml_check PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(yaml_check PRIVATE yaml-cpp::yaml-cpp)
