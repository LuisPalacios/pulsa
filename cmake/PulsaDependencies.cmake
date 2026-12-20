# Third-party code, built from its source at a commit pinned here and linked statically
# (design, decision 7). Each one has its entry in NOTICE.

include(FetchContent)

# yaml-cpp, MIT (design, section 4.3 and decision 5).
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(YAML_MSVC_SHARED_RT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  yaml-cpp
  GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
  GIT_TAG fce6a3c2ead8ac4146e7f6345f8e34b63f989311
  SYSTEM
)
FetchContent_MakeAvailable(yaml-cpp)
