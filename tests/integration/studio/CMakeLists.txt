# Qt DLLs live in the same MSYS2 prefix as the imported Qt6 target; derive its
# bin directory from Qt6_DIR so runners with a different prefix (CI) work.
if(WIN32)
  if(Qt6_DIR)
    get_filename_component(SRSP_QT6_BIN_DIR "${Qt6_DIR}/../../../bin" ABSOLUTE)
  else()
    set(SRSP_QT6_BIN_DIR "C:/msys64/ucrt64/bin")
  endif()
endif()
# Headless renderer self-test; Qt DLLs come from the UCRT64 prefix on Windows.
add_test(NAME integration.studio_selftest
  COMMAND srsp_studio --selftest)
set_tests_properties(integration.studio_selftest PROPERTIES
  TIMEOUT 60
  PASS_REGULAR_EXPRESSION "PASS: renderer contract ok")

if(WIN32)
  set_tests_properties(integration.studio_selftest PROPERTIES
    ENVIRONMENT "PATH=${SRSP_QT6_BIN_DIR}")
endif()
# Four-panel UI wiring, offscreen Qt platform.
add_test(NAME integration.studio_ui
  COMMAND srsp_studio --selftest-ui "${CMAKE_SOURCE_DIR}/examples/models/arm6.srm.json")
set_tests_properties(integration.studio_ui PROPERTIES
  TIMEOUT 60
  PASS_REGULAR_EXPRESSION "PASS: studio panels wired")

if(WIN32)
  set_tests_properties(integration.studio_ui PROPERTIES
    ENVIRONMENT "PATH=C:/msys64/ucrt64/bin;$ENV{PATH}")
endif()
# Same panels, but the viewport is rendered through the RHI (D3D11) backend.
if(TARGET srsp_render_rhi)
  add_test(NAME integration.studio_ui_rhi
    COMMAND srsp_studio --selftest-ui "${CMAKE_SOURCE_DIR}/examples/models/arm6.srm.json" --renderer rhi)
  set_tests_properties(integration.studio_ui_rhi PROPERTIES
    TIMEOUT 120
    PASS_REGULAR_EXPRESSION "PASS: studio panels wired")
  if(WIN32)
    set_tests_properties(integration.studio_ui_rhi PROPERTIES
      ENVIRONMENT "PATH=${SRSP_QT6_BIN_DIR}")
  endif()
endif()