# Copyright (C) 2026 the copyright holder named in README.md
# SPDX-License-Identifier: GPL-3.0-only

cmake_minimum_required(VERSION 3.20)

# The name of the program, its publisher and the holder of the copyright stand here and
# nowhere else in the code. APP_NAME is what people read. APP_SHORT_NAME is the name of
# the exe and of the pipe. A build with other names (-DAPP_SHORT_NAME=...) can be tried
# beside a program that runs already: the two know nothing of each other.
set(APP_NAME "Audio Bridge" CACHE STRING "The name people read, also of the folder of the log")
set(APP_SHORT_NAME "AudioBridge" CACHE STRING "The name of the exe and of the pipe")
set(APP_STAGE "Beta")
set(APP_PUBLISHER "AwanCerah")
set(APP_COPYRIGHT_HOLDER "CV. Atha Media Prima")
set(APP_COPYRIGHT_YEAR "2026")

project(${APP_SHORT_NAME} VERSION 0.10.0 LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "This program is for Windows.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "This program is built for 64 bit only.")
endif()

option(APP_TESTS "Build the tests" ON)
option(APP_EXAMPLES "Build the C++ examples" ON)

get_property(APP_MANY_CONFIGS GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT APP_MANY_CONFIGS AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug or Release" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# One exe that needs no other file.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(settings INTERFACE)
target_compile_definitions(settings INTERFACE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    WINVER=0x0A00 _WIN32_WINNT=0x0A00)
# Only for C++: the resource compiler knows none of these.
if(MSVC)
    target_compile_options(settings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/utf-8;/permissive->")
    target_compile_definitions(settings INTERFACE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(settings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>")
    target_link_options(settings INTERFACE -static)
endif()

# The core: drivers, conversion, the pipe. It has no window.
add_library(core STATIC
    src/core/asio_sdk.h
    src/core/clock.h
    src/core/convert.cpp
    src/core/convert.h
    src/core/crash.cpp
    src/core/crash.h
    src/core/drivers.cpp
    src/core/drivers.h
    src/core/front.cpp
    src/core/front.h
    src/core/holes.cpp
    src/core/holes.h
    src/core/json.cpp
    src/core/json.h
    src/core/log.cpp
    src/core/log.h
    src/core/message.cpp
    src/core/message.h
    src/core/outbox.cpp
    src/core/outbox.h
    src/core/outputs.cpp
    src/core/outputs.h
    src/core/pipe_end.cpp
    src/core/pipe_end.h
    src/core/priority.cpp
    src/core/priority.h
    src/core/ring.h
    src/core/security.cpp
    src/core/security.h
    src/core/server.cpp
    src/core/server.h
    src/core/session.cpp
    src/core/session.h
    src/core/text.cpp
    src/core/text.h
    src/core/wav.cpp
    src/core/wav.h)
target_include_directories(core PUBLIC src)
target_include_directories(core SYSTEM PUBLIC asio)
target_link_libraries(core PUBLIC settings ole32 uuid advapi32 user32)

# The program: the window and the command line.
configure_file(src/app/about.h.in generated/about.h @ONLY)
configure_file(src/app/program.rc.in generated/program.rc @ONLY)
add_executable(app WIN32
    src/app/autostart.cpp
    src/app/autostart.h
    src/app/client.cpp
    src/app/client.h
    src/app/command_line.cpp
    src/app/command_line.h
    src/app/console.cpp
    src/app/console.h
    src/app/level_view.cpp
    src/app/level_view.h
    src/app/logo.cpp
    src/app/logo.h
    src/app/main.cpp
    src/app/window.cpp
    src/app/window.h
    ${CMAKE_CURRENT_BINARY_DIR}/generated/program.rc)
set_target_properties(app PROPERTIES OUTPUT_NAME "${APP_SHORT_NAME}")
set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/generated/program.rc APPEND PROPERTY OBJECT_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/app/program.manifest;${PROJECT_SOURCE_DIR}/src/app/program.ico;${PROJECT_SOURCE_DIR}/trademark/asio-compatible.png;${PROJECT_SOURCE_DIR}/LICENSE")
target_include_directories(app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(app PRIVATE core comctl32 gdi32 shell32)
if(MSVC)
    # The manifest comes from program.rc.
    target_link_options(app PRIVATE /MANIFEST:NO)
else()
    target_link_options(app PRIVATE $<$<CONFIG:Release>:-s>)
endif()

# The zip that is given to people: cmake --build build --target zip
set(APP_ZIP "${CMAKE_CURRENT_BINARY_DIR}/${APP_SHORT_NAME}-${PROJECT_VERSION}.zip")
set(APP_ZIP_FOLDER "${CMAKE_CURRENT_BINARY_DIR}/zip/${APP_SHORT_NAME}")
add_custom_target(zip
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CMAKE_CURRENT_BINARY_DIR}/zip" "${APP_ZIP}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${APP_ZIP_FOLDER}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:app>" "${PROJECT_SOURCE_DIR}/README.md"
            "${PROJECT_SOURCE_DIR}/FORMAT.md" "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/NOTICES.txt"
            "${APP_ZIP_FOLDER}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/trademark" "${APP_ZIP_FOLDER}/trademark"
    COMMAND ${CMAKE_COMMAND} -E chdir "${CMAKE_CURRENT_BINARY_DIR}/zip"
            ${CMAKE_COMMAND} -E tar cf "${APP_ZIP}" --format=zip "${APP_SHORT_NAME}"
    DEPENDS app
    COMMENT "Packing ${APP_ZIP}"
    VERBATIM)

if(APP_EXAMPLES)
    foreach(example reader player)
        add_executable(example_${example} examples/${example}.cpp)
        target_link_libraries(example_${example} PRIVATE shell32)
        if(MSVC)
            target_compile_options(example_${example} PRIVATE /W4 /utf-8)
        else()
            target_compile_options(example_${example} PRIVATE -Wall -Wextra)
            target_link_options(example_${example} PRIVATE -static)
        endif()
    endforeach()
endif()

if(APP_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
