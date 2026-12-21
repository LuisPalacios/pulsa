# pulsa-settings-model: the part of the settings window every system shares, with no UI code
# (design, section 3.8).
add_library(pulsa-settings-model STATIC model.cpp)
target_include_directories(pulsa-settings-model PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(pulsa-settings-model PUBLIC pulsa-core PRIVATE pulsa_warnings)

# pulsa-settings: the native window of each system, a thin layer over the model. It is built into the
# tray's folder, because the tray starts it from beside itself.
if(WIN32)
  add_executable(pulsa-settings WIN32 windows/main.cpp windows/startup.cpp windows/pulsa-settings.manifest)
  target_compile_definitions(pulsa-settings PRIVATE UNICODE _UNICODE)
  target_link_libraries(pulsa-settings PRIVATE pulsa-settings-model pulsa_warnings user32 gdi32 shell32 comctl32 advapi32 ole32 uuid)
endif()

if(APPLE)
  enable_language(OBJCXX)
  # A bundle of its own beside pulsa-tray.app: a regular application with a Dock icon while it is open.
  add_executable(pulsa-settings MACOSX_BUNDLE macos/main.mm)
  string(REGEX REPLACE "^v" "" pulsa_bundle_version "${PULSA_VERSION}")
  if(NOT pulsa_bundle_version)
    set(pulsa_bundle_version "0.0.0")
  endif()
  set_target_properties(pulsa-settings PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${pulsa_bundle_version}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${pulsa_bundle_version}")
  target_compile_options(pulsa-settings PRIVATE -fobjc-arc)
  target_link_libraries(pulsa-settings PRIVATE pulsa-settings-model pulsa_warnings "-framework AppKit")
  add_custom_command(TARGET pulsa-settings POST_BUILD
    COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:pulsa-settings>"
    VERBATIM)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # GTK 4, linked dynamically as a library of the desktop. Without it the window is left out and the
  # tray and the CLI stay whole.
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(GTK4 IMPORTED_TARGET gtk4)
  endif()
  if(GTK4_FOUND)
    add_executable(pulsa-settings linux/main.cpp)
    target_link_libraries(pulsa-settings PRIVATE pulsa-settings-model pulsa_warnings PkgConfig::GTK4)
  else()
    message(STATUS "pulsa-settings: GTK 4 not found, the Linux settings window is not built")
  endif()
endif()

if(TARGET pulsa-settings AND UNIX)
  add_library(pulsa-startup STATIC startup_posix.cpp)
  target_include_directories(pulsa-startup PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_link_libraries(pulsa-startup PRIVATE pulsa-core pulsa_warnings)
  if(APPLE)
    set_source_files_properties(startup_posix.cpp PROPERTIES LANGUAGE OBJCXX)
    target_compile_options(pulsa-startup PRIVATE -fobjc-arc)
    target_link_libraries(pulsa-startup PRIVATE "-framework Foundation")
  else()
    target_link_libraries(pulsa-startup PRIVATE PkgConfig::GTK4)
  endif()
  target_link_libraries(pulsa-settings PRIVATE pulsa-startup)
endif()

if(TARGET pulsa-settings)
  set_target_properties(pulsa-settings PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/src/tray")
  if(TARGET pulsa-tray)
    add_dependencies(pulsa-tray pulsa-settings)
  endif()
endif()
