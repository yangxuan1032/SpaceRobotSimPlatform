add_executable(srsp_cli main.cpp plugin_package.cpp)

# .srpkg install (zip inflate + SHA-256 + Ed25519) is optional when zlib and
# OpenSSL are present; without them the install command reports unsupported.
find_package(ZLIB QUIET)
find_package(OpenSSL QUIET)
if(ZLIB_FOUND AND OpenSSL_FOUND)
  target_link_libraries(srsp_cli PRIVATE ZLIB::ZLIB OpenSSL::Crypto)
  target_compile_definitions(srsp_cli PRIVATE SRSP_HAVE_PLUGIN_PACKAGE=1)
  set(SRSP_CLI_PLUGIN_PACKAGE ON CACHE INTERNAL "srsp-cli built with .srpkg install")
endif()
target_link_libraries(srsp_cli PRIVATE srsp_core srsp_kernel)

# The soak command can drive the real solver; keep it optional so toolchains
# without the model/dynamics dependencies still build the CLI.
if(TARGET srsp_dynamics AND TARGET srsp_model)
  target_link_libraries(srsp_cli PRIVATE srsp_dynamics srsp_model)
  target_compile_definitions(srsp_cli PRIVATE SRSP_HAVE_SOLVER=1)
endif()
set_target_properties(srsp_cli PROPERTIES OUTPUT_NAME srsp-cli)

# The sidecar transport is compiled in only when the gRPC bridge exists.
if(TARGET srsp_bridge)
  target_link_libraries(srsp_cli PRIVATE srsp_bridge)
  target_compile_definitions(srsp_cli PRIVATE SRSP_HAVE_SIDECAR=1)
endif()

if(MSVC)
  target_compile_options(srsp_cli PRIVATE /W4)
else()
  target_compile_options(srsp_cli PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Recording support for srsp-cli soak --workload record.
if(TARGET srsp_record)
  target_link_libraries(srsp_cli PRIVATE srsp_record)
  target_compile_definitions(srsp_cli PRIVATE SRSP_HAVE_RECORD=1)
endif()
# Recorded run metadata needs the toolchain identity; keep it next to the target
# so a recording can be reproduced from the same compiler and flags.
target_compile_definitions(srsp_cli PRIVATE
  "SRSP_BUILD_COMPILER=\"${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\""
  "SRSP_BUILD_FLAGS=\"${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_DEBUG} ${CMAKE_CXX_FLAGS_RELEASE}\"")
