# Optional B-1 SPICE environment plugin (org.srsp.env.spice).
#
# CSPICE is NOT vendored: configure with
#   -DSRSP_ENABLE_SPICE_PLUGIN=ON
#   -DSRSP_CSPICE_SOURCE_DIR=<extracted official NAIF N0067 tree>
# The static CSPICE library is built in this build tree from src/cspice/*.c.
# Default builds (option OFF) do not include this directory at all.

if(NOT SRSP_CSPICE_SOURCE_DIR)
  message(FATAL_ERROR "SRSP_ENABLE_SPICE_PLUGIN=ON requires SRSP_CSPICE_SOURCE_DIR")
endif()
if(NOT EXISTS "${SRSP_CSPICE_SOURCE_DIR}/include/SpiceUsr.h" OR
   NOT EXISTS "${SRSP_CSPICE_SOURCE_DIR}/src/cspice/zzsecprt.c")
  message(FATAL_ERROR "SRSP_CSPICE_SOURCE_DIR must contain include/SpiceUsr.h and src/cspice/*.c (official N0067 source tree)")
endif()
if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  message(FATAL_ERROR "The B-1 CSPICE source build is verified with GCC/Clang only (MSVC cspice.lib cannot be linked by UCRT64 g++)")
endif()

file(GLOB SRSP_CSPICE_SOURCES CONFIGURE_DEPENDS "${SRSP_CSPICE_SOURCE_DIR}/src/cspice/*.c")
add_library(srsp_cspice_static STATIC ${SRSP_CSPICE_SOURCES})
target_include_directories(srsp_cspice_static PUBLIC "${SRSP_CSPICE_SOURCE_DIR}/include"
                                                      PRIVATE "${SRSP_CSPICE_SOURCE_DIR}/src/cspice")
# Official mkprodct.bat flags; -std=gnu90 is required by the legacy implicit-int C.
target_compile_definitions(srsp_cspice_static PRIVATE _COMPLEX_DEFINED MSDOS OMIT_BLANK_CC NON_ANSI_STDIO)
target_compile_options(srsp_cspice_static PRIVATE -w -std=gnu90)
set_source_files_properties("${SRSP_CSPICE_SOURCE_DIR}/src/cspice/zzsecprt.c" PROPERTIES COMPILE_OPTIONS "-O0")

add_library(srsp_env_spice MODULE plugin.cpp)
target_link_libraries(srsp_env_spice PRIVATE SRSP::api srsp_cspice_static)
find_package(nlohmann_json CONFIG QUIET)
if(TARGET nlohmann_json::nlohmann_json)
  target_link_libraries(srsp_env_spice PRIVATE nlohmann_json::nlohmann_json)
endif()
if(MINGW)
  target_link_options(srsp_env_spice PRIVATE -static-libgcc -static-libstdc++)
elseif(MSVC)
  set_property(TARGET srsp_env_spice PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
set_target_properties(srsp_env_spice PROPERTIES
  PREFIX ""
  OUTPUT_NAME "srsp_env_spice"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/org.srsp.env.spice/bin"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/org.srsp.env.spice/bin")
add_custom_command(TARGET srsp_env_spice POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json"
          "${CMAKE_BINARY_DIR}/plugins/org.srsp.env.spice/plugin.json"
  COMMENT "Copying SPICE plugin manifest")

add_executable(srsp_env_spice_host host_test.cpp)
target_link_libraries(srsp_env_spice_host PRIVATE srsp_kernel)
if(TARGET nlohmann_json::nlohmann_json)
  target_link_libraries(srsp_env_spice_host PRIVATE nlohmann_json::nlohmann_json)
endif()
add_dependencies(srsp_env_spice_host srsp_env_spice)

if(MSVC)
  target_compile_options(srsp_env_spice PRIVATE /W4)
  target_compile_options(srsp_env_spice_host PRIVATE /W4)
else()
  target_compile_options(srsp_env_spice PRIVATE -Wall -Wextra -Wpedantic)
  target_compile_options(srsp_env_spice_host PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(SRSP_WARNINGS_AS_ERRORS)
  target_compile_options(srsp_env_spice PRIVATE -Werror)
  target_compile_options(srsp_env_spice_host PRIVATE -Werror)
endif()

message(STATUS "SPICE env plugin enabled; CSPICE source: ${SRSP_CSPICE_SOURCE_DIR}")
