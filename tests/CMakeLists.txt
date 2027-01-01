# Copyright (C) 2026 the copyright holder named in README.md
# SPDX-License-Identifier: GPL-3.0-only

# The sample driver of the ASIO SDK, unchanged, as a real driver in a DLL. The COM helpers
# that the SDK has beside it are not used: some of them carry no licence. sampledriver/ has
# small ones of its own. The DLL is loaded by its path and never registered.
add_library(sampledriver MODULE
    ${PROJECT_SOURCE_DIR}/asio/driver/asiosample/asiosmpl.cpp
    ${PROJECT_SOURCE_DIR}/asio/driver/asiosample/asiosmpl.h
    ${PROJECT_SOURCE_DIR}/asio/driver/asiosample/wintimer.cpp
    sampledriver/com.cpp
    sampledriver/common/combase.h
    sampledriver/exports.def)
set_target_properties(sampledriver PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS ON PREFIX "")
target_include_directories(sampledriver PRIVATE ${PROJECT_SOURCE_DIR}/asio sampledriver)
target_compile_definitions(sampledriver PRIVATE WIN32 _WINDOWS _CRT_SECURE_NO_DEPRECATE)
target_link_libraries(sampledriver PRIVATE winmm ole32 uuid)
if(MSVC)
    target_compile_options(sampledriver PRIVATE /W0)
else()
    target_compile_options(sampledriver PRIVATE -w -fpermissive)
    target_link_options(sampledriver PRIVATE -static)
endif()

add_executable(core_tests
    check.h
    bench.h
    dll_driver.cpp
    dll_driver.h
    fake_driver.cpp
    fake_driver.h
    main.cpp
    pipe_reader.cpp
    pipe_reader.h
    test_convert.cpp
    test_crash.cpp
    test_drivers.cpp
    test_holes.cpp
    test_json.cpp
    test_load.cpp
    test_log.cpp
    test_message.cpp
    test_outbox.cpp
    test_outputs.cpp
    test_play.cpp
    test_sample_driver.cpp
    test_server.cpp
    test_wav.cpp)
target_link_libraries(core_tests PRIVATE core shell32)
target_compile_definitions(core_tests PRIVATE "SAMPLE_DRIVER=L\"$<TARGET_FILE_NAME:sampledriver>\"")
add_dependencies(core_tests sampledriver)
# Side by side, so that the test finds the driver beside itself.
set_target_properties(core_tests sampledriver PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/run>"
    LIBRARY_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/run>")
add_test(NAME core COMMAND core_tests)
set_tests_properties(core PROPERTIES TIMEOUT 300)

# A minute each, two of them with every processor busy. Leave them out with ctest -E load.
add_test(NAME load COMMAND core_tests long_sound)
add_test(NAME load_play COMMAND core_tests long_play)
set_tests_properties(load load_play PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)

# For trying a reader by hand: sample_server NAME, and then example_reader NAME "ASIO Sample".
add_executable(sample_server dll_driver.cpp dll_driver.h sample_server.cpp)
target_link_libraries(sample_server PRIVATE core shell32)
target_compile_definitions(sample_server PRIVATE "SAMPLE_DRIVER=L\"$<TARGET_FILE_NAME:sampledriver>\"")
add_dependencies(sample_server sampledriver)
set_target_properties(sample_server PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/run>")

# The finished program, started as other programs start it. Takes about two minutes, because
# it waits for the program to end by itself. When the program runs already, each test waits
# until it has ended; a build with another APP_SHORT_NAME need not wait.
add_executable(program_tests
    bench.h check.h fake_driver.cpp fake_driver.h pipe_reader.cpp pipe_reader.h program.cpp)
target_link_libraries(program_tests PRIVATE core shell32)
target_include_directories(program_tests PRIVATE ${PROJECT_BINARY_DIR}/generated)
add_dependencies(program_tests app)
if(APP_EXAMPLES)
    add_dependencies(program_tests example_player)
    add_test(NAME program COMMAND program_tests "$<TARGET_FILE:app>" "$<TARGET_FILE:example_player>")
else()
    add_test(NAME program COMMAND program_tests "$<TARGET_FILE:app>")
endif()
set_tests_properties(program PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77)

# What the window says. It is not shown.
add_executable(window_tests
    bench.h check.h fake_driver.cpp fake_driver.h pipe_reader.cpp pipe_reader.h window.cpp
    ${PROJECT_SOURCE_DIR}/src/app/autostart.cpp
    ${PROJECT_SOURCE_DIR}/src/app/level_view.cpp
    ${PROJECT_SOURCE_DIR}/src/app/logo.cpp
    ${PROJECT_SOURCE_DIR}/src/app/window.cpp
    ${PROJECT_BINARY_DIR}/generated/program.rc)
target_link_libraries(window_tests PRIVATE core comctl32 gdi32 shell32)
target_include_directories(window_tests PRIVATE ${PROJECT_BINARY_DIR}/generated)
if(MSVC)
    target_link_options(window_tests PRIVATE /MANIFEST:NO)
endif()
add_test(NAME window COMMAND window_tests)
set_tests_properties(window PROPERTIES TIMEOUT 60)
