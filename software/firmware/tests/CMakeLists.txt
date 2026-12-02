cmake_minimum_required(VERSION 3.23)
project(peep_tests C)

enable_testing()

add_executable(peep_tests
  test_main.c
  ../src/app.c
  ../src/hid_ascii.c
  ../src/macro.c
  ../src/trigger_gate.c
)
target_include_directories(peep_tests PRIVATE ../include)
target_compile_features(peep_tests PRIVATE c_std_11)
target_compile_options(peep_tests PRIVATE -Wall -Wextra -Werror)

add_test(NAME peep_tests COMMAND peep_tests)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(ota_tests test_ota.c ../ota/ota.c ../ota/blake2s.c)
target_include_directories(ota_tests PRIVATE ../ota)
target_compile_features(ota_tests PRIVATE c_std_11)
target_compile_options(ota_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME ota_tests COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/test_ota.py $<TARGET_FILE:ota_tests>)

add_executable(peep_ir_wire_tests
  test_ir_wire.c
  ../ota/ir_wire.c
)
target_include_directories(peep_ir_wire_tests PRIVATE ../ota)
target_compile_features(peep_ir_wire_tests PRIVATE c_std_11)
target_compile_options(peep_ir_wire_tests PRIVATE -Wall -Wextra -Werror)

add_test(NAME peep_ir_wire_tests COMMAND peep_ir_wire_tests)
