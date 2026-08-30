cmake_minimum_required(VERSION 3.10)
cmake_policy(SET CMP0135 NEW)

project(matching-engine)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(${CMAKE_SOURCE_DIR}/include)

option(ENABLE_TSAN "Build with ThreadSanitizer" OFF)
option(ENABLE_ASAN "Build with AddressSanitizer + UBSan" OFF)
option(ENABLE_LTO "Enable link-time optimization" OFF)
option(ENABLE_NATIVE "Add -march=native" OFF)
option(BUILD_TESTS "Build test suite" ON)
option(BUILD_BENCHMARKS "Build benchmarks" ON)

if(ENABLE_TSAN AND ENABLE_ASAN)
    message(FATAL_ERROR "ENABLE_TSAN and ENABLE_ASAN are mutually exclusive")
endif()

if(ENABLE_TSAN)
    add_compile_options(
        -fsanitize=thread
        -g
        -O1
        -fno-omit-frame-pointer
    )
    add_link_options(-fsanitize=thread)
endif()

if(ENABLE_ASAN)
    add_compile_options(
        -fsanitize=address,undefined
        -g
        -O1
        -fno-omit-frame-pointer
    )
    add_link_options(-fsanitize=address,undefined)
endif()

if(ENABLE_LTO)
    include(CheckIPOSupported)

    check_ipo_supported(
        RESULT lto_supported
        OUTPUT lto_error
    )

    if(lto_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
    else()
        message(
            WARNING
            "LTO requested but not supported: ${lto_error}"
        )
    endif()
endif()

if(ENABLE_NATIVE)
    add_compile_options(-march=native)
endif()

set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")


# ==============================================================================
# Core library
# ==============================================================================

set(CORE_SOURCES
    src/MatchingEngine.cpp
    src/OrderProcessor.cpp
    src/OrderBook.cpp
    src/TradeBook.cpp
    src/UserBook.cpp
    src/Utils.cpp
    src/Server.cpp
)

add_library(
    matching-engine-core
    STATIC
    ${CORE_SOURCES}
)

target_include_directories(
    matching-engine-core
    PUBLIC
    ${CMAKE_SOURCE_DIR}/include
)

target_link_libraries(
    matching-engine-core
    pthread
)


# ==============================================================================
# Main executable
# ==============================================================================

add_executable(
    matching-engine
    main.cpp
)

target_link_libraries(
    matching-engine
    matching-engine-core
    pthread
)


# ==============================================================================
# Dependencies
# ==============================================================================

if(BUILD_TESTS OR BUILD_BENCHMARKS)
    include(FetchContent)
endif()

if(BUILD_TESTS)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
    )

    FetchContent_MakeAvailable(googletest)

    enable_testing()
    include(GoogleTest)

    add_subdirectory(tests)
endif()

if(BUILD_BENCHMARKS)
    FetchContent_Declare(
        googlebenchmark
        URL https://github.com/google/benchmark/archive/refs/tags/v1.8.3.zip
    )

    set(
        BENCHMARK_ENABLE_TESTING
        OFF
        CACHE BOOL ""
        FORCE
    )

    FetchContent_MakeAvailable(googlebenchmark)

    # GCC 16 can emit false-positive maybe-uninitialized warnings
    # inside Google Benchmark itself.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(
            benchmark
            PRIVATE
            -Wno-maybe-uninitialized
        )

        target_compile_options(
            benchmark_main
            PRIVATE
            -Wno-maybe-uninitialized
        )
    endif()

    add_subdirectory(benchmarks)
endif()