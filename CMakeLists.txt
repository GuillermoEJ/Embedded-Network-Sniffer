# CMakeLists.txt for Network Sniffer Embedded Project
# Supports both ESP-IDF and Generic CMake builds

cmake_minimum_required(VERSION 3.16)

# ============================================================================
# Project Configuration
# ============================================================================

project(network_sniffer
    VERSION 1.0.0
    LANGUAGES C CXX
    DESCRIPTION "Real-time Network Sniffer for Embedded Systems with FreeRTOS"
)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ============================================================================
# Build Options
# ============================================================================

option(BUILD_TESTING "Enable test builds" ON)
option(ENABLE_LOGGING "Enable debug logging" ON)
option(ENABLE_OLED_DISPLAY "Enable OLED output" OFF)
option(ENABLE_PROMISCUOUS "Enable promiscuous mode" ON)

# ============================================================================
# ESP-IDF Integration (if running under ESP-IDF)
# ============================================================================

if(DEFINED IDF_PATH)
    # Running under ESP-IDF
    
    idf_component_register(
        SRCS 
            src/main.c
            src/hw_driver.c
            src/circular_buffer.c
            src/task_capture.c
            src/task_parser.c
            src/task_ui.c
        
        INCLUDE_DIRS 
            include
        
        REQUIRES 
            freertos
            hal
            esp_eth
            esp_wifi
            esp_timer
            esp_event
            nvs_flash
            esp_log
        
        LDFRAGMENTS 
            linker_fragments.ld  # If custom linker script needed
    )
    
    # ESP-IDF specific configuration
    target_compile_definitions(${COMPONENT_LIB} PUBLIC
        CONFIG_ESP32_PROMISCUOUS=1
        CONFIG_RING_BUFFER_SIZE=64
        CONFIG_MAX_FRAME_SIZE=2048
    )

else()
    # Standalone CMake build (for STM32 or other platforms)
    
    # ========================================================================
    # Source Files
    # ========================================================================
    
    set(SOURCES
        src/main.c
        src/circular_buffer.c
        src/task_capture.c
        src/task_parser.c
        src/task_ui.c
    )
    
    set(PLATFORM_SPECIFIC_SOURCES "")
    
    # ========================================================================
    # Platform Detection and Configuration
    # ========================================================================
    
    if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
        
        # STM32 Configuration
        if(DEFINED STM32_FAMILY)
            message(STATUS "Building for STM32 family: ${STM32_FAMILY}")
            
            list(APPEND SOURCES
                src/hw_driver_stm32.c
                platform/stm32h7_eth_config.c
            )
            
            target_compile_definitions(${PROJECT_NAME} PUBLIC
                STM32H745xx
                HAL_ETHERNET_MODULE_ENABLED
            )
        endif()
        
    endif()
    
    # ========================================================================
    # Executable Definition
    # ========================================================================
    
    add_executable(${PROJECT_NAME} ${SOURCES})
    
    # ========================================================================
    # Include Directories
    # ========================================================================
    
    target_include_directories(${PROJECT_NAME} PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/platform
        ${PROJECT_SOURCE_DIR}/utils
        ${FREERTOS_INCLUDE_DIR}
    )
    
    # ========================================================================
    # Compile Options
    # ========================================================================
    
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall
        -Wextra
        -Werror=conversion
        -Werror=incompatible-pointer-types
        -O2                    # Optimize for speed (not size)
        -g3                    # Debug symbols
        -ffunction-sections     # Better linker garbage collection
        -fdata-sections
    )
    
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        target_compile_options(${PROJECT_NAME} PRIVATE
            -O0                 # No optimization for debugging
            -ggdb3
        )
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            DEBUG=1
            CONFIG_ENABLE_LOGGING=1
        )
    else()
        target_compile_options(${PROJECT_NAME} PRIVATE
            -O2
        )
    endif()
    
    # ========================================================================
    # Linker Options
    # ========================================================================
    
    target_link_options(${PROJECT_NAME} PRIVATE
        -Wl,--gc-sections      # Remove unused sections
        -Wl,--print-memory-usage
        -Wl,-Map=${PROJECT_NAME}.map
    )
    
    # ========================================================================
    # Conditional Compilation
    # ========================================================================
    
    if(BUILD_TESTING)
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            CONFIG_TEST_MODE=1
        )
        message(STATUS "Test mode ENABLED - synthetic frames will be generated")
    endif()
    
    if(ENABLE_LOGGING)
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            CONFIG_ENABLE_LOGGING=1
        )
    endif()
    
    if(ENABLE_OLED_DISPLAY)
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            CONFIG_ENABLE_OLED_DISPLAY=1
        )
        message(STATUS "OLED display support ENABLED")
    endif()
    
    if(ENABLE_PROMISCUOUS)
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            CONFIG_ETH_USE_RAW_SOCKET=1
        )
    endif()
    
endif()  # End of standalone CMake

# ============================================================================
# Build Output Information
# ============================================================================

message(STATUS "Project: ${PROJECT_NAME} v${PROJECT_VERSION}")
message(STATUS "C Standard: ${CMAKE_C_STANDARD}")
message(STATUS "Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "Test Mode: ${BUILD_TESTING}")
message(STATUS "Logging: ${ENABLE_LOGGING}")

# ============================================================================
# Optional: Unit Tests
# ============================================================================

if(BUILD_TESTING AND NOT DEFINED IDF_PATH)
    enable_testing()
    
    # Add unit tests if they exist
    if(EXISTS "${PROJECT_SOURCE_DIR}/tests")
        add_subdirectory(tests)
    endif()
endif()

# ============================================================================
# Install Targets
# ============================================================================

if(NOT DEFINED IDF_PATH)
    install(
        TARGETS ${PROJECT_NAME}
        DESTINATION bin
    )
    
    install(
        FILES README.md PLAN_DESARROLLO.md LICENSE
        DESTINATION docs
    )
endif()

# ============================================================================
# Summary
# ============================================================================

if(NOT DEFINED IDF_PATH)
    message("=============================================================")
    message("Build configuration summary:")
    message("  Source directory: ${PROJECT_SOURCE_DIR}")
    message("  Build directory: ${CMAKE_BINARY_DIR}")
    message("  Output binary: ${PROJECT_NAME}")
    message("  C Compiler: ${CMAKE_C_COMPILER}")
    message("  C Flags: ${CMAKE_C_FLAGS}")
    message("")
    message("To build:")
    message("  $ mkdir build && cd build")
    message("  $ cmake ..")
    message("  $ make")
    message("")
    message("To flash (STM32):")
    message("  $ openocd -f interface/stlink.cfg ...")
    message("=============================================================")
endif()
