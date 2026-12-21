# pulsa-tray-model: the part of the tray every system shares, with no UI code (design, section 4.2).
add_library(pulsa-tray-model STATIC
  controller.cpp
  icon.cpp
  model.cpp
)
target_include_directories(pulsa-tray-model PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(pulsa-tray-model PUBLIC pulsa-core PRIVATE pulsa_warnings)

# pulsa-tray: the native backend of each system, a thin layer over the model.
if(WIN32)
  add_executable(pulsa-tray WIN32 windows/main.cpp windows/panel.cpp windows/pulsa-tray.manifest)
  target_compile_definitions(pulsa-tray PRIVATE UNICODE _UNICODE)
  # The shell, the window manager, GDI and the scaling API, libraries of the system.
  target_link_libraries(pulsa-tray PRIVATE pulsa-tray-model pulsa_warnings user32 gdi32 shell32 shcore comctl32)
endif()

if(APPLE)
  enable_language(OBJCXX)
  # A bundle, so LaunchServices starts it in the graphical session and its Info.plist hides the Dock icon.
  add_executable(pulsa-tray MACOSX_BUNDLE macos/main.mm)
  string(REGEX REPLACE "^v" "" pulsa_bundle_version "${PULSA_VERSION}")
  if(NOT pulsa_bundle_version)
    set(pulsa_bundle_version "0.0.0")
  endif()
  set_target_properties(pulsa-tray PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${pulsa_bundle_version}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${pulsa_bundle_version}")
  target_compile_options(pulsa-tray PRIVATE -fobjc-arc)
  target_link_libraries(pulsa-tray PRIVATE pulsa-tray-model pulsa_warnings "-framework AppKit")
  # Apple silicon runs no unsigned code: an ad-hoc signature over the whole bundle, until the release signs it.
  add_custom_command(TARGET pulsa-tray POST_BUILD
    COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:pulsa-tray>"
    VERBATIM)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # StatusNotifierItem over sd-bus: libsystemd is the one library it needs, linked dynamically as a
  # library of the system. Without it the tray is left out and the CLI stays whole.
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(SYSTEMD IMPORTED_TARGET libsystemd)
  endif()
  if(SYSTEMD_FOUND)
    add_executable(pulsa-tray linux/main.cpp)
    target_link_libraries(pulsa-tray PRIVATE pulsa-tray-model pulsa_warnings PkgConfig::SYSTEMD)
  else()
    message(STATUS "pulsa-tray: libsystemd not found, the Linux tray is not built")
  endif()
endif()
