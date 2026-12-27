cmake_minimum_required(VERSION 3.20)

project(buckshot_radar VERSION 1.1.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
    message(FATAL_ERROR "Buckshot Radar is a Windows-only Win32 application.")
endif()

add_library(radar_core STATIC
    src/log.cpp
    src/process_memory.cpp
    src/sequence.cpp
)
target_include_directories(radar_core PUBLIC src)
target_compile_definitions(radar_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(radar_core PRIVATE -Wall -Wextra -Wpedantic)

# Win32 GUI subsystem: double-clicking the exe must not create a console over the game.
add_executable(BuckshotRadar WIN32
    src/main.cpp
    src/radar_engine.cpp
    src/overlay.cpp
)
target_link_libraries(BuckshotRadar PRIVATE radar_core gdiplus)
target_compile_options(BuckshotRadar PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(BuckshotRadar PRIVATE -mwindows -municode)
set_target_properties(BuckshotRadar PROPERTIES
    OUTPUT_NAME "BuckshotRadar"
    LINK_FLAGS "-static -static-libgcc -static-libstdc++"
)

# Console diagnostic companion: no overlay, prints live observations. Useful for
# validating a new game build without changing the production program.
add_executable(radar_probe
    tools/radar_probe.cpp
    src/radar_engine.cpp
)
target_link_libraries(radar_probe PRIVATE radar_core)
target_compile_options(radar_probe PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(radar_probe PROPERTIES LINK_FLAGS "-static -static-libgcc -static-libstdc++")

enable_testing()
add_executable(sequence_tests tests/sequence_tests.cpp)
target_link_libraries(sequence_tests PRIVATE radar_core)
target_compile_options(sequence_tests PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME sequence_tests COMMAND sequence_tests)

install(TARGETS BuckshotRadar DESTINATION .)
