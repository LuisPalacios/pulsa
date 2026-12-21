# Stamps the version and the commit into the programs (design, section 6.3).
# A release sets PULSA_VERSION (vX.Y.Z); any other build says it is a development build.

set(PULSA_VERSION "" CACHE STRING "Release version, such as v1.0.0; empty for a development build")

# The Linux release container builds an archive without .git. Its caller supplies HEAD.
if(NOT DEFINED PULSA_COMMIT)
  find_package(Git QUIET)
endif()
if(NOT DEFINED PULSA_COMMIT AND GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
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

if(DEFINED PULSA_COMMIT)
  string(LENGTH "${PULSA_COMMIT}" commit_length)
  if(NOT commit_length EQUAL 40 OR NOT PULSA_COMMIT MATCHES "^[0-9a-f]+$")
    message(FATAL_ERROR "PULSA_COMMIT must be a full Git commit ID")
  endif()
elseif(PULSA_VERSION)
  message(FATAL_ERROR "A release needs a Git checkout or -DPULSA_COMMIT=<full commit ID>")
else()
  set(PULSA_COMMIT "unknown")
endif()

if(PULSA_VERSION)
  if(NOT PULSA_VERSION MATCHES "^v[0-9]+[.][0-9]+[.][0-9]+$")
    message(FATAL_ERROR "PULSA_VERSION must have the form vX.Y.Z")
  endif()
  set(PULSA_VERSION_TEXT "${PULSA_VERSION}")
else()
  set(PULSA_VERSION_TEXT "development")
endif()

configure_file("${CMAKE_CURRENT_LIST_DIR}/version.hpp.in" "${CMAKE_BINARY_DIR}/generated/pulsa/version.hpp" @ONLY)
