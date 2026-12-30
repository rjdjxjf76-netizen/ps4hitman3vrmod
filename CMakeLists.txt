cmake_minimum_required(VERSION 3.20)
project(hitman3_move LANGUAGES CXX)

# Host build of the SDK-free core and its tests. The PS4 plugin is built separately (see README.md and the Makefile).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HM_SANITIZE "Build the tests with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(hm_core STATIC
    src/core/activation.cpp
    src/core/aim.cpp
    src/core/fusion.cpp
    src/core/game_patch.cpp
    src/core/log.cpp
    src/core/math3d.cpp
    src/core/move_keeper.cpp
    src/core/move_pad_map.cpp
    src/core/pad_apply.cpp
    src/core/runtime.cpp
    src/core/tracker.cpp)
target_include_directories(hm_core PUBLIC src/core)

add_executable(hm_tests
    tests/test_main.cpp
    tests/test_activation.cpp
    tests/test_aim.cpp
    tests/test_fusion.cpp
    tests/test_game_patch.cpp
    tests/test_keeper.cpp
    tests/test_map.cpp
    tests/test_math.cpp
    tests/test_move_abi.cpp
    tests/test_pad_apply.cpp
    tests/test_runtime.cpp
    tests/test_tracker.cpp)
target_link_libraries(hm_tests PRIVATE hm_core)
target_include_directories(hm_tests PRIVATE tests src/orbis)

if(MSVC)
    target_compile_options(hm_core PRIVATE /W4)
    target_compile_options(hm_tests PRIVATE /W4)
else()
    target_compile_options(hm_core PRIVATE -Wall -Wextra -Wshadow)
    target_compile_options(hm_tests PRIVATE -Wall -Wextra -Wshadow)
    if(HM_SANITIZE)
        target_compile_options(hm_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_compile_options(hm_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(hm_tests PRIVATE -fsanitize=address,undefined)
    endif()
endif()

# Optional: test the PS4 hook planner against the real HDE64 disassembler from GoldHEN_Plugins_SDK.
#   cmake -S . -B build -DHM_GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
set(HM_GOLDHEN_SDK "" CACHE PATH "Checkout of GoldHEN_Plugins_SDK (enables the prologue planner tests)")
if(HM_GOLDHEN_SDK)
    enable_language(C)
    add_library(hm_hde64 STATIC ${HM_GOLDHEN_SDK}/source/HDE64.c)
    target_include_directories(hm_hde64 PUBLIC ${HM_GOLDHEN_SDK}/include)
    add_library(hm_prologue STATIC src/orbis/prologue_plan.cpp)
    target_include_directories(hm_prologue PUBLIC src/orbis)
    target_link_libraries(hm_prologue PUBLIC hm_hde64)
    target_sources(hm_tests PRIVATE tests/test_prologue.cpp)
    target_link_libraries(hm_tests PRIVATE hm_prologue)
    if(NOT MSVC)
        target_compile_options(hm_prologue PRIVATE -Wall -Wextra -Wshadow)
    endif()
endif()

enable_testing()
add_test(NAME hm_tests COMMAND hm_tests)
