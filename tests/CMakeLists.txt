# Unit tests: one program, run by CTest. The harness is Pulsa's own (tests/harness.hpp), so the
# tests add no dependency.
add_executable(pulsa-tests
  harness.cpp
  test_config.cpp
  test_engine.cpp
  test_monitor.cpp
  test_net.cpp
  test_service.cpp
  test_settings.cpp
  test_sources.cpp
  test_store.cpp
  test_tray.cpp
)
target_link_libraries(pulsa-tests PRIVATE pulsa-tray-model pulsa-settings-model pulsa_warnings)
if(TARGET pulsa-startup)
  target_link_libraries(pulsa-tests PRIVATE pulsa-startup)
  target_compile_definitions(pulsa-tests PRIVATE PULSA_TEST_POSIX_STARTUP)
endif()
# A stand-in for gh, so the remote sources run the real process code with no network.
add_executable(fake-gh fake_gh.cpp)
target_link_libraries(fake-gh PRIVATE pulsa_warnings)
add_dependencies(pulsa-tests fake-gh)
target_compile_definitions(pulsa-tests PRIVATE PULSA_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
  PULSA_FAKE_GH="$<TARGET_FILE:fake-gh>")

add_test(NAME unit COMMAND pulsa-tests)

# The CLI's own checks: its exit codes on a valid and an invalid file.
add_test(NAME cli-check-valid COMMAND pulsa check "${CMAKE_CURRENT_SOURCE_DIR}/data/valid/example.yaml")
add_test(NAME cli-check-invalid COMMAND pulsa check "${CMAKE_CURRENT_SOURCE_DIR}/data/invalid/unknown-key.yaml")
set_tests_properties(cli-check-invalid PROPERTIES WILL_FAIL TRUE)
add_test(NAME cli-version COMMAND pulsa version)

# The site commands in a throwaway configuration folder, in order.
set(cli_folder "${CMAKE_CURRENT_BINARY_DIR}/cli-config")
set(cli pulsa --config-dir "${cli_folder}")
add_test(NAME cli-clean COMMAND "${CMAKE_COMMAND}" -E rm -rf "${cli_folder}")
add_test(NAME cli-site-add COMMAND ${cli} site add lab --host 192.0.2.10 --open 7000/udp,8000/tcp --probe-port 22)
add_test(NAME cli-site-add-twice COMMAND ${cli} site add lab --host 192.0.2.10 --open 7000/udp)
add_test(NAME cli-site-add-bad COMMAND ${cli} site add other --host 192.0.2.10 --open 7000)
add_test(NAME cli-site-edit COMMAND ${cli} site edit lab --delay 300ms --no-probe --name lab-2)
add_test(NAME cli-list COMMAND ${cli} list)
add_test(NAME cli-check-folder COMMAND ${cli} check)
add_test(NAME cli-site-remove COMMAND ${cli} site remove lab-2)
add_test(NAME cli-open-unknown COMMAND ${cli} open lab-2)
add_test(NAME cli-usage COMMAND ${cli} site add)
set_tests_properties(cli-clean PROPERTIES FIXTURES_SETUP cli-folder)
set_tests_properties(cli-site-add cli-site-add-twice cli-site-add-bad cli-site-edit cli-list cli-check-folder
  cli-site-remove cli-open-unknown cli-usage PROPERTIES FIXTURES_REQUIRED cli-folder RESOURCE_LOCK cli-folder)
set_tests_properties(cli-site-add-twice cli-site-add-bad cli-open-unknown cli-usage PROPERTIES WILL_FAIL TRUE)
set_tests_properties(cli-site-add-twice PROPERTIES DEPENDS cli-site-add)
set_tests_properties(cli-site-add-bad PROPERTIES DEPENDS cli-site-add-twice)
set_tests_properties(cli-site-edit PROPERTIES DEPENDS cli-site-add-bad)
set_tests_properties(cli-list PROPERTIES DEPENDS cli-site-edit PASS_REGULAR_EXPRESSION "lab-2  \\(sites.yaml; 2 open step\\(s\\), no close, no probe\\)")
set_tests_properties(cli-check-folder PROPERTIES DEPENDS cli-list)
set_tests_properties(cli-site-remove PROPERTIES DEPENDS cli-check-folder)
set_tests_properties(cli-open-unknown PROPERTIES DEPENDS cli-site-remove)

# The source commands against the gh stand-in, in order: read, list, a held change, open refused, accept.
set(src_folder "${CMAKE_CURRENT_BINARY_DIR}/cli-source")
set(src_cli pulsa --config-dir "${src_folder}")
add_test(NAME cli-source-setup COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${src_folder}" -DSTEP=first
  -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_source_setup.cmake")
add_test(NAME cli-source-refresh COMMAND ${src_cli} source refresh)
add_test(NAME cli-source-list COMMAND ${src_cli} source list)
add_test(NAME cli-source-sites COMMAND ${src_cli} list)
add_test(NAME cli-source-change COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${src_folder}" -DSTEP=changed
  -P "${CMAKE_CURRENT_SOURCE_DIR}/cli_source_setup.cmake")
add_test(NAME cli-source-held COMMAND ${src_cli} source refresh team)
add_test(NAME cli-source-open-held COMMAND ${src_cli} open lab)
add_test(NAME cli-source-accept COMMAND ${src_cli} source accept team --yes)
add_test(NAME cli-source-accepted COMMAND ${src_cli} list)
add_test(NAME cli-source-add COMMAND ${src_cli} source add example-user
  https://github.com/example-org/other-config/blob/main/more.knock.yaml)
add_test(NAME cli-source-add-listed COMMAND ${src_cli} source list)
add_test(NAME cli-source-edit-refused COMMAND ${src_cli} source edit more --account example-nobody)
add_test(NAME cli-source-edit COMMAND ${src_cli} source edit more
  --link https://github.com/example-org/other-config/blob/main/again.knock.yaml)
add_test(NAME cli-source-remove COMMAND ${src_cli} source remove more)
add_test(NAME cli-source-remove-hand COMMAND ${src_cli} source remove team)
set(src_tests cli-source-refresh cli-source-list cli-source-sites cli-source-change cli-source-held
  cli-source-open-held cli-source-accept cli-source-accepted cli-source-add cli-source-add-listed cli-source-edit-refused cli-source-edit cli-source-remove
  cli-source-remove-hand)
set_tests_properties(cli-source-setup PROPERTIES FIXTURES_SETUP cli-source)
set_tests_properties(${src_tests} PROPERTIES FIXTURES_REQUIRED cli-source RESOURCE_LOCK cli-source
  ENVIRONMENT "GH_PATH=$<TARGET_FILE:fake-gh>;GH_CONFIG_DIR=${src_folder}/gh")
set_tests_properties(cli-source-refresh PROPERTIES PASS_REGULAR_EXPRESSION "team: read, and the cache updated")
set_tests_properties(cli-source-list PROPERTIES DEPENDS cli-source-refresh PASS_REGULAR_EXPRESSION "cached: blob 111111111111")
set_tests_properties(cli-source-sites PROPERTIES DEPENDS cli-source-list
  PASS_REGULAR_EXPRESSION "lab  \\(source team; 2 open step\\(s\\), no close, no probe\\)")
set_tests_properties(cli-source-change PROPERTIES DEPENDS cli-source-sites)
set_tests_properties(cli-source-held PROPERTIES DEPENDS cli-source-change PASS_REGULAR_EXPRESSION "waits.*lab: host")
set_tests_properties(cli-source-open-held PROPERTIES DEPENDS cli-source-held WILL_FAIL TRUE)
set_tests_properties(cli-source-accept PROPERTIES DEPENDS cli-source-open-held PASS_REGULAR_EXPRESSION "accepted the change of team")
set_tests_properties(cli-source-accepted PROPERTIES DEPENDS cli-source-accept FAIL_REGULAR_EXPRESSION "changed upstream")
set_tests_properties(cli-source-add PROPERTIES DEPENDS cli-source-accepted
  PASS_REGULAR_EXPRESSION "added the source more to sites.yaml: 1 site\\(s\\), read as example-user")
set_tests_properties(cli-source-add-listed PROPERTIES DEPENDS cli-source-add PASS_REGULAR_EXPRESSION "more  \\(github.*; in sites.yaml\\)")
# A change that does not work says why, in plain words, and changes nothing.
set_tests_properties(cli-source-edit-refused PROPERTIES DEPENDS cli-source-add-listed
  PASS_REGULAR_EXPRESSION "gh is not signed in as example-nobody on github.com. Sign in with: gh auth login")
set_tests_properties(cli-source-edit PROPERTIES DEPENDS cli-source-edit-refused
  PASS_REGULAR_EXPRESSION "changed the source more: 1 site\\(s\\), read as example-user")
set_tests_properties(cli-source-remove PROPERTIES DEPENDS cli-source-edit PASS_REGULAR_EXPRESSION "removed the source more")
set_tests_properties(cli-source-remove-hand PROPERTIES DEPENDS cli-source-remove WILL_FAIL TRUE)
