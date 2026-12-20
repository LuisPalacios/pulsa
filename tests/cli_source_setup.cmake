# Writes the folder of the CLI's source checks: a pulsa.yaml that names a GitHub source, and the script
# of the gh stand-in (tests/fake_gh.cpp). STEP=first serves one site; STEP=changed moves its host.
# Run with: cmake -DFOLDER=<folder> -DSTEP=first|changed -P cli_source_setup.cmake
if(STEP STREQUAL "first")
  file(REMOVE_RECURSE "${FOLDER}")
  file(MAKE_DIRECTORY "${FOLDER}/gh")
  file(WRITE "${FOLDER}/pulsa.yaml" "version: 1
sources:
  - name: team
    type: github
    account: example-user
    repo: example-org/knock-config
    path: pulsa/sites.yaml
")
  set(host "192.0.2.10")
  set(sha "1111111111111111111111111111111111111111")
else()
  set(host "198.51.100.10")
  set(sha "2222222222222222222222222222222222222222")
endif()
file(WRITE "${FOLDER}/gh/served.yaml" "version: 1
sites:
  - name: \"lab\"
    host: \"${host}\"
    open: [\"7101/udp\", \"7102/tcp\"]
")
file(WRITE "${FOLDER}/gh/fake-gh.conf" "version=2.63.0
token.example-user=tok-example-3
api.token=tok-example-3
api.sha=${sha}
api.file=${FOLDER}/gh/served.yaml
")
