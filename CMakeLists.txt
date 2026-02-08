cmake_minimum_required(VERSION 3.20)
project(ReliableUDPGateway VERSION 1.0 LANGUAGES CXX)

# ============================================================================
# C++20 Standard
# ============================================================================
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ============================================================================
# Compiler Flags - Ultra Low Latency Optimizations
# ============================================================================
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wpedantic")
    
    # Release build optimizations
    set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG -march=native -mtune=native")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -flto") # Link-time optimization
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -ffast-math") # Aggressive math opts
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -funroll-loops") # Loop unrolling
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -fno-exceptions") # Disable exceptions
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -fno-rtti") # Disable RTTI
    
    # AVX2 support for SIMD
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -mavx2 -mfma")
    
    # Debug build
    set(CMAKE_CXX_FLAGS_DEBUG "-g -O0 -DDEBUG")
endif()

# ============================================================================
# Find Threads (required for pthread)
# ============================================================================
find_package(Threads REQUIRED)

# ============================================================================
# Source Files
# ============================================================================
set(GATEWAY_SOURCES
    udp_gateway_utils.cpp
)

set(GATEWAY_HEADERS
    udp_gateway.hpp
    udp_sender.hpp
    udp_receiver.hpp
)

# ============================================================================
# Library Target
# ============================================================================
add_library(udp_gateway STATIC ${GATEWAY_SOURCES})

target_include_directories(udp_gateway PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(udp_gateway PUBLIC
    Threads::Threads
)

# ============================================================================
# Example Executable
# ============================================================================
add_executable(udp_gateway_example example_usage.cpp)

target_link_libraries(udp_gateway_example PRIVATE
    udp_gateway
)

# ============================================================================
# Test Executable
# ============================================================================
add_executable(udp_gateway_test test_suite.cpp)

target_link_libraries(udp_gateway_test PRIVATE
    udp_gateway
)

# ============================================================================
# Installation
# ============================================================================
install(TARGETS udp_gateway udp_gateway_example
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
)

install(FILES ${GATEWAY_HEADERS}
    DESTINATION include/hft/network
)

# ============================================================================
# Performance Benchmarking Target
# ============================================================================
add_executable(udp_gateway_benchmark benchmark.cpp)
target_link_libraries(udp_gateway_benchmark PRIVATE udp_gateway)
target_compile_definitions(udp_gateway_benchmark PRIVATE BENCHMARK_MODE)

# ============================================================================
# Print Configuration
# ============================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS "Reliable UDP Gateway Configuration")
message(STATUS "========================================")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "CXX Flags (Release): ${CMAKE_CXX_FLAGS_RELEASE}")
message(STATUS "CXX Flags (Debug): ${CMAKE_CXX_FLAGS_DEBUG}")
message(STATUS "========================================")
message(STATUS "")
