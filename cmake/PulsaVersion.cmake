# Stamps the version and the commit into the programs (design, section 6.3).
# A release sets PULSA_VERSION (vX.Y.Z); any other build says it is a development build.

set(PULSA_VERSION "" CACHE STRING "Release version, such as v1.0.0; empty for a development build")

find_package(Git QUIET)
set(PULSA_COMMIT "unknown")
if(GIT_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE pulsa_git_commit
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE pulsa_git_result)
  if(pulsa_git_result EQUAL 0 AND pulsa_git_commit)
    set(PULSA_COMMIT "${pulsa_git_commit}")
  endif()
endif()

if(PULSA_VERSION)
  set(PULSA_VERSION_TEXT "${PULSA_VERSION}")
else()
  set(PULSA_VERSION_TEXT "development")
endif()

configure_file("${CMAKE_CURRENT_LIST_DIR}/version.hpp.in" "${CMAKE_BINARY_DIR}/generated/pulsa/version.hpp" @ONLY)
