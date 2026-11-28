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