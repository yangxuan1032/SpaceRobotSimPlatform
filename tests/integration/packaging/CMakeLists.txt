# D1: the package must be relocatable and hash-verified. The script stages the
# applications, plugins, examples and docs, then checks every manifest hash.
find_program(SRSP_POWERSHELL NAMES powershell pwsh)
if(NOT WIN32 OR NOT SRSP_POWERSHELL)
  message(STATUS "integration.package_layout is skipped (Windows with PowerShell required)")
  return()
endif()

# Use the toolchain prefix that actually built the project; do not guess from
# PATH (CI runners may have a preinstalled C:\msys64 with an older Qt/toolchain).
get_filename_component(SRSP_PACKAGE_MSYS_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)

add_test(NAME integration.package_layout
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Pack-Srsp.ps1
          -BuildDir ${CMAKE_BINARY_DIR}
          -OutDir ${CMAKE_BINARY_DIR}/package-test
          -Version 0.0.0-test
          -MsysBin "${SRSP_PACKAGE_MSYS_BIN}"
          -Check)
set_tests_properties(integration.package_layout PROPERTIES TIMEOUT 300)
# D1 clean-machine approximation: run the staged package with PATH limited to
# System32, so a dependency on the build host fails immediately.
add_test(NAME integration.package_runtime
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-Package.ps1
          -StageDir ${CMAKE_BINARY_DIR}/package-test/stage
          -OutDir ${CMAKE_BINARY_DIR}/package-test/runtime)
set_tests_properties(integration.package_runtime PROPERTIES
  TIMEOUT 300
  DEPENDS integration.package_layout
  PASS_REGULAR_EXPRESSION "runtime checks passed")
# W9: .srpkg packaging, checksum verification and install (unsigned path).
add_test(NAME integration.plugin_package_build
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/New-PluginPackage.ps1
          -PluginDir ${CMAKE_BINARY_DIR}/plugins/org.srsp.examples.hello
          -OutDir ${CMAKE_BINARY_DIR}/plugin-pkg)
set_tests_properties(integration.plugin_package_build PROPERTIES
  TIMEOUT 120
  PASS_REGULAR_EXPRESSION "org.srsp.examples.hello-0.1.0.srpkg")

add_test(NAME integration.plugin_package_verify
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-PluginPackage.ps1
          -Package ${CMAKE_BINARY_DIR}/plugin-pkg/org.srsp.examples.hello-0.1.0.srpkg
          -AllowUnsigned
          -InstallRoot ${CMAKE_BINARY_DIR}/plugin-install)
set_tests_properties(integration.plugin_package_verify PROPERTIES
  TIMEOUT 120
  DEPENDS integration.plugin_package_build
  PASS_REGULAR_EXPRESSION "PASS: plugin package")

add_test(NAME integration.plugin_package_unsigned_rejected
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-PluginPackage.ps1
          -Package ${CMAKE_BINARY_DIR}/plugin-pkg/org.srsp.examples.hello-0.1.0.srpkg)
set_tests_properties(integration.plugin_package_unsigned_rejected PROPERTIES
  TIMEOUT 120
  DEPENDS integration.plugin_package_build
  WILL_FAIL TRUE)
add_test(NAME integration.plugin_package_rollback
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-PluginRollback.ps1
          -PluginDir ${CMAKE_BINARY_DIR}/plugins/org.srsp.examples.hello
          -OutDir ${CMAKE_BINARY_DIR}/plugin-rollback)
set_tests_properties(integration.plugin_package_rollback PROPERTIES
  TIMEOUT 120
  PASS_REGULAR_EXPRESSION "PASS: plugin rollback keeps two versions")
add_test(NAME integration.plugin_signature
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Test-PluginSignature.ps1
          -PluginDir ${CMAKE_BINARY_DIR}/plugins/org.srsp.examples.hello
          -OutDir ${CMAKE_BINARY_DIR}/plugin-signature)
set_tests_properties(integration.plugin_signature PROPERTIES
  TIMEOUT 180
  PASS_REGULAR_EXPRESSION "PASS: plugin signature verified")