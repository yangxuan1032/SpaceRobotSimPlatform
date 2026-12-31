add_test(NAME integration.cli_version
  COMMAND srsp_cli version)
set_tests_properties(integration.cli_version PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "srsp-cli 0\\.1\\.0")

add_test(NAME integration.cli_demo_inproc
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin>)
set_tests_properties(integration.cli_demo_inproc PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "\"ok\":true")

add_test(NAME integration.cli_demo_unknown_method
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin> --method nope.missing)
set_tests_properties(integration.cli_demo_unknown_method PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)

# The same call over the sidecar transport must produce the same payload.
if(TARGET srsp_sidecar)
  add_test(NAME integration.cli_demo_sidecar
    COMMAND srsp_cli demo --transport sidecar
            --sidecar-exe $<TARGET_FILE:srsp_sidecar>
            --plugin $<TARGET_FILE:srsp_hello_plugin>)
  set_tests_properties(integration.cli_demo_sidecar PROPERTIES
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "\"ok\":true")
else()
  message(STATUS "srsp_sidecar not built; integration.cli_demo_sidecar is not registered")
endif()

# Cross-language path: a Python sidecar driven by the same C++ host.
#
# The sidecar script needs grpcio; probing it at configure time turns a missing
# package into a visible skip instead of a red test that looks like a host bug
# (the CI job installs mingw-w64-ucrt-x86_64-python-grpcio for this reason).
set(SRSP_PY_SIDECAR_READY OFF)
if(TARGET srsp_sidecar AND DEFINED Python3_EXECUTABLE)
  execute_process(
    COMMAND "${Python3_EXECUTABLE}" -c "import grpc"
    RESULT_VARIABLE SRSP_GRPC_PROBE
    OUTPUT_QUIET ERROR_QUIET)
  if(SRSP_GRPC_PROBE EQUAL 0)
    set(SRSP_PY_SIDECAR_READY ON)
  else()
    message(STATUS "python-grpcio not importable; Python sidecar tests are skipped")
  endif()
endif()

if(SRSP_PY_SIDECAR_READY)
  add_test(NAME integration.cli_demo_sidecar_python
    COMMAND srsp_cli demo --transport sidecar
            --sidecar-exe "${Python3_EXECUTABLE}"
            --sidecar-script "${CMAKE_SOURCE_DIR}/tools/sidecar/srsp_sidecar.py"
            --plugin $<TARGET_FILE:srsp_hello_plugin>)
  set_tests_properties(integration.cli_demo_sidecar_python PROPERTIES
    TIMEOUT 180
    PASS_REGULAR_EXPRESSION "\"lang\":[ ]?\"python\"")

  # Fault injection: the sidecar fails the first Invoke; the CLI must restart
  # it once and then succeed (M0 T3.3).
  add_test(NAME integration.cli_demo_sidecar_restart
    COMMAND srsp_cli demo --transport sidecar
            --sidecar-exe "${Python3_EXECUTABLE}"
            --sidecar-script "${CMAKE_SOURCE_DIR}/tools/sidecar/srsp_sidecar.py"
            --plugin $<TARGET_FILE:srsp_hello_plugin>)
  set_tests_properties(integration.cli_demo_sidecar_restart PROPERTIES
    TIMEOUT 180
    ENVIRONMENT "SRSP_SIDECAR_FAULT=first-invoke"
    PASS_REGULAR_EXPRESSION "restarting the sidecar")

  # A failing heartbeat must be reported and must not succeed.
  add_test(NAME integration.cli_demo_sidecar_heartbeat_failure
    COMMAND srsp_cli demo --transport sidecar
            --sidecar-exe "${Python3_EXECUTABLE}"
            --sidecar-script "${CMAKE_SOURCE_DIR}/tools/sidecar/srsp_sidecar.py"
            --plugin $<TARGET_FILE:srsp_hello_plugin>
            --heartbeat-ms 100 --retries 1)
  set_tests_properties(integration.cli_demo_sidecar_heartbeat_failure PROPERTIES
    TIMEOUT 180
    ENVIRONMENT "SRSP_SIDECAR_FAULT=ping-fail"
    PASS_REGULAR_EXPRESSION "error: sidecar heartbeat failed")
endif()
# Component manifest validation (W1): the example manifest must pass, and a
# deliberately broken one must fail with every problem reported.
add_test(NAME integration.cli_component_valid
  COMMAND srsp_cli component validate
          "${CMAKE_SOURCE_DIR}/examples/hello_plugin/component.json")
set_tests_properties(integration.cli_component_valid PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "component valid: kind=control\\.controller")

add_test(NAME integration.cli_component_invalid
  COMMAND srsp_cli component validate
          "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/component_invalid.json")
set_tests_properties(integration.cli_component_invalid PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)
# W3.5: the world path publishes one snapshot and one subscription event per
# step, and the recorder writes the same generation that inspect reads back.
add_test(NAME integration.cli_world
  COMMAND srsp_cli world --steps 5)
set_tests_properties(integration.cli_world PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "world steps=5 generation=5 events=5 entities=2")

add_test(NAME integration.cli_world_record
  COMMAND srsp_cli world --steps 3 --record "${CMAKE_CURRENT_BINARY_DIR}/world.mcap")
set_tests_properties(integration.cli_world_record PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "world steps=3 generation=3 events=3")

add_test(NAME integration.cli_world_record_inspect
  COMMAND srsp_cli inspect "${CMAKE_CURRENT_BINARY_DIR}/world.mcap")
set_tests_properties(integration.cli_world_record_inspect PROPERTIES
  TIMEOUT 30
  DEPENDS integration.cli_world_record
  PASS_REGULAR_EXPRESSION "channels=1")
# W6.5/W6.6: an assembly steps through the World mover, optionally under PID.
add_test(NAME integration.cli_world_assembly
  COMMAND srsp_cli world --model "${CMAKE_SOURCE_DIR}/examples/models/arm6.srm.json"
          --steps 50 --law pid --target 0.2
          --record "${CMAKE_CURRENT_BINARY_DIR}/assembly.mcap")
set_tests_properties(integration.cli_world_assembly PROPERTIES
  TIMEOUT 60
  PASS_REGULAR_EXPRESSION "assembly nq=13 nv=12 law=pid")

add_test(NAME integration.cli_world_assembly_inspect
  COMMAND srsp_cli inspect "${CMAKE_CURRENT_BINARY_DIR}/assembly.mcap")
set_tests_properties(integration.cli_world_assembly_inspect PROPERTIES
  TIMEOUT 30
  DEPENDS integration.cli_world_assembly
  PASS_REGULAR_EXPRESSION "channels=1")
# B3: a pin file must name the plugin and its exact version.
set(SRSP_PIN_DIR "${CMAKE_CURRENT_BINARY_DIR}")
file(WRITE "${SRSP_PIN_DIR}/hello.pin" "org.srsp.examples.hello@0.1.0#test#1\n")
file(WRITE "${SRSP_PIN_DIR}/hello-old.pin" "org.srsp.examples.hello@9.9.9#test#1\n")
file(WRITE "${SRSP_PIN_DIR}/other.pin" "org.srsp.other@0.1.0#test#1\n")

add_test(NAME integration.cli_demo_pinned
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin>
          --lock "${SRSP_PIN_DIR}/hello.pin")
set_tests_properties(integration.cli_demo_pinned PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "\"ok\":true")

add_test(NAME integration.cli_demo_pin_version_mismatch
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin>
          --lock "${SRSP_PIN_DIR}/hello-old.pin")
set_tests_properties(integration.cli_demo_pin_version_mismatch PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)

add_test(NAME integration.cli_demo_pin_missing
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin>
          --lock "${SRSP_PIN_DIR}/other.pin")
set_tests_properties(integration.cli_demo_pin_missing PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)
# B3 also covers the long-running soak path; a mismatch must fail before the loop.
add_test(NAME integration.cli_soak_pinned
  COMMAND srsp_cli soak --plugin $<TARGET_FILE:srsp_hello_plugin>
          --minutes 0.001 --sleep-ms 0
          --lock "${SRSP_PIN_DIR}/hello.pin")
set_tests_properties(integration.cli_soak_pinned PROPERTIES
  TIMEOUT 60
  PASS_REGULAR_EXPRESSION "SUMMARY")

add_test(NAME integration.cli_soak_pin_mismatch
  COMMAND srsp_cli soak --plugin $<TARGET_FILE:srsp_hello_plugin>
          --minutes 0.001 --lock "${SRSP_PIN_DIR}/hello-old.pin")
set_tests_properties(integration.cli_soak_pin_mismatch PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)
# D2: a celestial manifest becomes a live environment instance in the CLI world.
add_test(NAME integration.cli_world_celestial
  COMMAND srsp_cli world --celestial "${CMAKE_SOURCE_DIR}/examples/components/earth.component.json" --steps 3)
set_tests_properties(integration.cli_world_celestial PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "world steps=3 .*celestial=earth")

add_test(NAME integration.cli_world_celestial_invalid
  COMMAND srsp_cli world --celestial "${CMAKE_CURRENT_BINARY_DIR}/missing.component.json" --steps 1)
set_tests_properties(integration.cli_world_celestial_invalid PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)
# B1: sidecar-only trust must never reach the in-process loader.
add_test(NAME integration.cli_demo_trust_inproc
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin> --trust isolated)
set_tests_properties(integration.cli_demo_trust_inproc PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)

if(TARGET srsp_sidecar)
  add_test(NAME integration.cli_demo_trust_sidecar
    COMMAND srsp_cli demo --transport sidecar
            --plugin $<TARGET_FILE:srsp_hello_plugin>
            --sidecar-exe $<TARGET_FILE:srsp_sidecar>
            --trust isolated)
  set_tests_properties(integration.cli_demo_trust_sidecar PROPERTIES
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "\"ok\":true")
endif()
# B1: the trust level comes from the plugin manifest (trust_level), not only --trust.
add_test(NAME integration.cli_demo_manifest_trust_inproc
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin>
          --manifest "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/plugin_trust_isolated.json")
set_tests_properties(integration.cli_demo_manifest_trust_inproc PROPERTIES
  TIMEOUT 30
  WILL_FAIL TRUE)

add_test(NAME integration.cli_demo_manifest_trust_managed
  COMMAND srsp_cli demo --transport inproc
          --plugin $<TARGET_FILE:srsp_hello_plugin>
          --manifest "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/plugin_trust_managed.json")
set_tests_properties(integration.cli_demo_manifest_trust_managed PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "\"ok\":true")

if(TARGET srsp_sidecar)
  add_test(NAME integration.cli_demo_manifest_trust_sidecar
    COMMAND srsp_cli demo --transport sidecar
            --plugin $<TARGET_FILE:srsp_hello_plugin>
            --sidecar-exe $<TARGET_FILE:srsp_sidecar>
            --manifest "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/plugin_trust_isolated.json")
  set_tests_properties(integration.cli_demo_manifest_trust_sidecar PROPERTIES
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "\"ok\":true")
endif()
# B1: --heartbeat-ms pings the sidecar before the call; a dead process fails.
if(TARGET srsp_sidecar)
  add_test(NAME integration.cli_demo_sidecar_heartbeat
    COMMAND srsp_cli demo --transport sidecar
            --plugin $<TARGET_FILE:srsp_hello_plugin>
            --sidecar-exe $<TARGET_FILE:srsp_sidecar>
            --heartbeat-ms 100)
  set_tests_properties(integration.cli_demo_sidecar_heartbeat PROPERTIES
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "\"ok\":true")
endif()
# .srpkg CLI list/rollback with a fresh fixture each run (idempotent).
if(WIN32)
  add_test(NAME integration.cli_plugin_flow
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-CliPluginFlow.ps1
            -Cli $<TARGET_FILE:srsp_cli>
            -OutDir ${CMAKE_CURRENT_BINARY_DIR}/plugin-root)
  set_tests_properties(integration.cli_plugin_flow PROPERTIES
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "PASS: cli plugin list, rollback and enable")
endif()
# C++ .srpkg install: unsigned needs --allow-unsigned, signed needs --public-key.
if(WIN32 AND SRSP_CLI_PLUGIN_PACKAGE)
  add_test(NAME integration.cli_plugin_install
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-CliPluginInstall.ps1
            -Cli $<TARGET_FILE:srsp_cli>
            -PluginDir ${CMAKE_BINARY_DIR}/plugins/org.srsp.examples.hello
            -OutDir ${CMAKE_BINARY_DIR}/cli-plugin-install)
  set_tests_properties(integration.cli_plugin_install PROPERTIES
    TIMEOUT 180
    PASS_REGULAR_EXPRESSION "PASS: cli plugin install verifies and switches versions")
endif()
# E1a: health transitions are recorded on a lazily created sim.health channel.
add_test(NAME integration.cli_world_health_record
  COMMAND srsp_cli world --steps 3 --dt 0.1
          --celestial "${CMAKE_SOURCE_DIR}/examples/components/earth.component.json"
          --wheel-torque 1.0 --wheel-max-momentum 0.05
          --record "${CMAKE_CURRENT_BINARY_DIR}/world-health.mcap")
set_tests_properties(integration.cli_world_health_record PROPERTIES
  TIMEOUT 30
  PASS_REGULAR_EXPRESSION "health=3")

add_test(NAME integration.cli_world_health_inspect
  COMMAND srsp_cli inspect "${CMAKE_CURRENT_BINARY_DIR}/world-health.mcap")
set_tests_properties(integration.cli_world_health_inspect PROPERTIES
  TIMEOUT 30
  DEPENDS integration.cli_world_health_record
  PASS_REGULAR_EXPRESSION "health_messages=3")
# E3: explicit rollback switch keeps the legacy absolute-translation adapter.
add_test(NAME integration.cli_world_assembly_absolute
  COMMAND srsp_cli world --model "${CMAKE_SOURCE_DIR}/examples/models/arm6.srm.json"
          --steps 50 --law pid --target 0.2 --absolute-translation)
set_tests_properties(integration.cli_world_assembly_absolute PROPERTIES
  TIMEOUT 60
  PASS_REGULAR_EXPRESSION "assembly nq=13 nv=12 law=pid")
# E4: resident supervisor restarts a killed sidecar and recovers checks.
if(TARGET srsp_sidecar)
  add_test(NAME integration.cli_supervise_restart
    COMMAND srsp_cli supervise --plugin $<TARGET_FILE:srsp_hello_plugin>
            --sidecar-exe $<TARGET_FILE:srsp_sidecar>
            --checks 6 --interval-ms 20 --kill-once-after-checks 2
            --backoff-ms 50 --max-restarts 2)
  set_tests_properties(integration.cli_supervise_restart PROPERTIES
    TIMEOUT 60
    PASS_REGULAR_EXPRESSION "supervise checks=6 restarts=1 result=OK")
endif()