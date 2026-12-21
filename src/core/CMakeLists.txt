# pulsa-core: the configuration, the knock engine, the probe and the state machine.
# It links no UI code and includes no UI header (design, section 3.1).
add_library(pulsa-core STATIC
  config.cpp
  engine.cpp
  files.cpp
  gh.cpp
  monitor.cpp
  net.cpp
  paths.cpp
  process.cpp
  service.cpp
  site_state.cpp
  sources.cpp
  store.cpp
  yaml_scan.cpp
)
target_include_directories(pulsa-core
  PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_BINARY_DIR}/generated"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(pulsa-core PRIVATE pulsa_warnings yaml-cpp::yaml-cpp)
if(WIN32)
  # Winsock, the security API and the IP helper, libraries of the system.
  target_link_libraries(pulsa-core PUBLIC ws2_32 advapi32 iphlpapi)
endif()
