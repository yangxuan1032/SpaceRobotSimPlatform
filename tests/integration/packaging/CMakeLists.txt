# D1: the package must be relocatable and hash-verified. The script stages the
# applications, plugins, examples and docs, then checks every manifest hash.
find_program(SRSP_POWERSHELL NAMES powershell pwsh)
if(NOT WIN32 OR NOT SRSP_POWERSHELL)
  message(STATUS "integration.package_layout is skipped (Windows with PowerShell required)")
  return()
endif()

add_test(NAME integration.package_layout
  COMMAND ${SRSP_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
          -File ${CMAKE_SOURCE_DIR}/tools/packaging/Pack-Srsp.ps1
          -BuildDir ${CMAKE_BINARY_DIR}
          -OutDir ${CMAKE_BINARY_DIR}/package-test
          -Version 0.0.0-test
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