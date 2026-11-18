add_executable(test_rigid_body test_rigid_body.cpp)
target_link_libraries(test_rigid_body PRIVATE srsp_dynamics Catch2::Catch2WithMain)

add_test(NAME unit.dynamics COMMAND test_rigid_body)
set_tests_properties(unit.dynamics PROPERTIES
  TIMEOUT 120
  ENVIRONMENT "SRSP_TEST_MODELS=${CMAKE_SOURCE_DIR}/examples/models")

add_executable(test_force_models test_force_models.cpp)
target_link_libraries(test_force_models PRIVATE srsp_dynamics Catch2::Catch2WithMain)

add_test(NAME unit.force_models COMMAND test_force_models)
set_tests_properties(unit.force_models PROPERTIES TIMEOUT 30)

if(MSVC)
  target_compile_options(test_rigid_body PRIVATE /W4)
  target_compile_options(test_force_models PRIVATE /W4)
else()
  target_compile_options(test_rigid_body PRIVATE -Wall -Wextra -Wpedantic)
  target_compile_options(test_force_models PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_executable(test_golden_reference test_golden_reference.cpp)
target_link_libraries(test_golden_reference PRIVATE srsp_dynamics srsp_model Catch2::Catch2WithMain)
add_test(NAME unit.dynamics_golden COMMAND test_golden_reference)
set_tests_properties(unit.dynamics_golden PROPERTIES TIMEOUT 60)

if(MSVC)
  target_compile_options(test_golden_reference PRIVATE /W4)
else()
  target_compile_options(test_golden_reference PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_executable(test_spatial test_spatial.cpp)
target_link_libraries(test_spatial PRIVATE srsp_dynamics Catch2::Catch2WithMain)
target_include_directories(test_spatial PRIVATE "${PROJECT_SOURCE_DIR}/src/dynamics/src")
add_test(NAME unit.dynamics_spatial COMMAND test_spatial)
set_tests_properties(unit.dynamics_spatial PROPERTIES TIMEOUT 60)

if(MSVC)
  target_compile_options(test_spatial PRIVATE /W4)
else()
  target_compile_options(test_spatial PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_executable(test_assembly_dynamics test_assembly_dynamics.cpp)
target_link_libraries(test_assembly_dynamics PRIVATE srsp_dynamics Catch2::Catch2WithMain)
add_test(NAME unit.assembly_dynamics COMMAND test_assembly_dynamics)
set_tests_properties(unit.assembly_dynamics PROPERTIES
  TIMEOUT 120
  ENVIRONMENT "SRSP_TEST_MODELS=${CMAKE_SOURCE_DIR}/examples/models")

if(MSVC)
  target_compile_options(test_assembly_dynamics PRIVATE /W4)
else()
  target_compile_options(test_assembly_dynamics PRIVATE -Wall -Wextra -Wpedantic)
endif()