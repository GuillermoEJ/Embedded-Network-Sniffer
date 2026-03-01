/*
 * main.c - System Initialization and RTOS Startup
 * 
 * Sets up:
 * - FreeRTOS kernel and tasks
 * - Circular buffer for packet storage
 * - Ethernet hardware driver
 * - Synchronization primitives
 */

#include <stdio.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/event_groups.h>
#include <esp_system.h>
#include <esp_log.h>
#include <nvs_flash.h>
#include <esp_wifi.h>

#include "include/circular_buffer.h"
#include "include/rtos_config.h"
#include "include/packet_structs.h"

static const char *TAG = "MAIN";

/* ============================================================================
 * Global RTOS Context (accessible from all tasks)
 * ============================================================================ */

rtos_context_t g_rtos = {0};

// Circular buffer for packet storage
circular_buffer_t g_packet_buffer = {0};

/* ============================================================================
 * FreeRTOS Kernel Configuration Verification
 * ============================================================================ */

static void verify_freertos_config(void)
{
    ESP_LOGI(TAG, "FreeRTOS Configuration:");
    ESP_LOGI(TAG, "  Tick Rate: %d Hz", configTICK_RATE_HZ);
    ESP_LOGI(TAG, "  Max Priorities: %d", configMAX_PRIORITIES);
    ESP_LOGI(TAG, "  Min Stack: %d words", configMINIMAL_STACK_SIZE);
    ESP_LOGI(TAG, "  Total Heap: ~%d bytes", configTOTAL_HEAP_SIZE);
    
    #if configUSE_MUTEXES
    ESP_LOGI(TAG, "  Mutexes: ENABLED");
    #endif
    
    #if configUSE_COUNTING_SEMAPHORES
    ESP_LOGI(TAG, "  Counting Semaphores: ENABLED");
    #endif
    
    #if configUSE_EVENT_GROUPS
    ESP_LOGI(TAG, "  Event Groups: ENABLED");
    #endif
}

/* ============================================================================
 * RTOS Initialization
 * ============================================================================ */

static int rtos_init_synchronization(void)
{
    // Create queue for frame passing (TASK_A → TASK_B)
    g_rtos.queue_frames = xQueueCreate(QUEUE_FRAMES_SIZE, sizeof(frame_descriptor_t));
    if (g_rtos.queue_frames == NULL) {
        ESP_LOGE(TAG, "Failed to create frame queue");
        return -1;
    }
    ESP_LOGI(TAG, "Frame queue created (size: %d)", QUEUE_FRAMES_SIZE);
    
    // Create semaphore for frame ready notification
    g_rtos.sem_frame_ready = xSemaphoreCreateCounting(QUEUE_FRAMES_SIZE, 0);
    if (g_rtos.sem_frame_ready == NULL) {
        ESP_LOGE(TAG, "Failed to create frame ready semaphore");
        return -1;
    }
    ESP_LOGI(TAG, "Frame ready semaphore created");
    
    // Create mutex for statistics protection
    g_rtos.mutex_stats = xSemaphoreCreateMutex();
    if (g_rtos.mutex_stats == NULL) {
        ESP_LOGE(TAG, "Failed to create statistics mutex");
        return -1;
    }
    ESP_LOGI(TAG, "Statistics mutex created");
    
    // Create event group for broadcast events
    g_rtos.event_group = xEventGroupCreate();
    if (g_rtos.event_group == NULL) {
        ESP_LOGE(TAG, "Failed to create event group");
        return -1;
    }
    ESP_LOGI(TAG, "Event group created");
    
    return 0;
}

static int rtos_init_tasks(void)
{
    // External task functions (defined in respective .c files)
    extern void task_capture(void *pvParameters);
    extern void task_parser(void *pvParameters);
    extern void task_ui(void *pvParameters);
    
    // Create TASK_A: Capture (Highest priority)
    BaseType_t ret = xTaskCreatePinnedToCore(
        task_capture,
        "task_capture",
        TASK_CAPTURE_STACK,
        NULL,
        TASK_CAPTURE_PRIORITY,
        &g_rtos.handle_capture,
        PRO_CPU_NUM  // Pin to core 0
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create capture task");
        return -1;
    }
    ESP_LOGI(TAG, "Task A (Capture) created - Priority: %d, Stack: %d",
             TASK_CAPTURE_PRIORITY, TASK_CAPTURE_STACK);
    
    // Create TASK_B: Parser
    ret = xTaskCreatePinnedToCore(
        task_parser,
        "task_parser",
        TASK_PARSER_STACK,
        NULL,
        TASK_PARSER_PRIORITY,
        &g_rtos.handle_parser,
        PRO_CPU_NUM  // Pin to core 0
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create parser task");
        return -1;
    }
    ESP_LOGI(TAG, "Task B (Parser) created - Priority: %d, Stack: %d",
             TASK_PARSER_PRIORITY, TASK_PARSER_STACK);
    
    // Create TASK_C: UI
    ret = xTaskCreatePinnedToCore(
        task_ui,
        "task_ui",
        TASK_UI_STACK,
        NULL,
        TASK_UI_PRIORITY,
        &g_rtos.handle_ui,
        APP_CPU_NUM  // Pin to core 1 (leave core 0 for capture/parser)
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create UI task");
        return -1;
    }
    ESP_LOGI(TAG, "Task C (UI) created - Priority: %d, Stack: %d",
             TASK_UI_PRIORITY, TASK_UI_STACK);
    
    return 0;
}

static int rtos_initialize(void)
{
    ESP_LOGI(TAG, "Initializing RTOS structures...");
    
    // Initialize synchronization primitives
    if (rtos_init_synchronization() != 0) {
        ESP_LOGE(TAG, "Failed to initialize synchronization");
        return -1;
    }
    
    // Initialize circular buffer
    if (circular_buffer_init(&g_packet_buffer) != 0) {
        ESP_LOGE(TAG, "Failed to initialize circular buffer");
        return -1;
    }
    ESP_LOGI(TAG, "Circular buffer initialized (size: %d frames, %d bytes each)",
             RING_BUFFER_SIZE, MAX_FRAME_SIZE);
    
    // Initialize tasks
    if (rtos_init_tasks() != 0) {
        ESP_LOGE(TAG, "Failed to create tasks");
        return -1;
    }
    
    // Initialize event flags
    g_rtos.flag_shutdown = 0;
    g_rtos.flag_debug_mode = 0;
    g_rtos.flag_filter_enabled = 0;
    
    ESP_LOGI(TAG, "RTOS initialization complete");
    return 0;
}

/* ============================================================================
 * Hardware Initialization
 * ============================================================================ */

static int hardware_init(void)
{
    ESP_LOGI(TAG, "Initializing hardware...");
    
    // Initialize NVS (Non-Volatile Storage) for WiFi config (optional)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    
    // TODO: Initialize Ethernet hardware driver
    // extern int hw_driver_init(circular_buffer_t *packet_buffer);
    // if (hw_driver_init(&g_packet_buffer) != 0) {
    //     ESP_LOGE(TAG, "Failed to initialize hardware driver");
    //     return -1;
    // }
    // ESP_LOGI(TAG, "Hardware driver initialized");
    
    return 0;
}

/* ============================================================================
 * System Status Reporting
 * ============================================================================ */

static void print_system_info(void)
{
    printf("\n");
    printf("╔════════════════════════════════════════════════════════════════╗\n");
    printf("║                  NETWORK SNIFFER - EMBEDDED                   ║\n");
    printf("║                       System Information                      ║\n");
    printf("╚════════════════════════════════════════════════════════════════╝\n");
    printf("\n");
    
    // Chip info
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);
    
    printf("Chip Information:\n");
    printf("  Model: ESP32\n");
    printf("  Cores: %d\n", chip_info.cores);
    printf("  Revision: %d\n", chip_info.revision);
    printf("  Features: %s %s %s %s\n",
        (chip_info.features & CHIP_FEATURE_WIFI_BGN) ? "WiFi" : "",
        (chip_info.features & CHIP_FEATURE_BT) ? "BT" : "",
        (chip_info.features & CHIP_FEATURE_BLE) ? "BLE" : "",
        (chip_info.features & CHIP_FEATURE_CRYPTO) ? "Crypto" : "");
    
    printf("\nBuild Information:\n");
    printf("  IDF Version: %s\n", esp_get_idf_version());
    printf("  Compile Time: %s %s\n", __DATE__, __TIME__);
    
    printf("\nMemory Information:\n");
    printf("  Free Heap: %u bytes\n", esp_get_free_heap_size());
    printf("  Minimum Free Heap: %u bytes\n", esp_get_minimum_free_heap_size());
    
    // FreeRTOS info
    printf("\nFreeRTOS Configuration:\n");
    printf("  Scheduler: %s\n", "Preemptive");
    printf("  Tick Rate: %d Hz\n", configTICK_RATE_HZ);
    printf("  Max Priority: %d\n", configMAX_PRIORITIES - 1);
    
    printf("\n");
    printf("════════════════════════════════════════════════════════════════\n");
    printf("\n");
}

/* ============================================================================
 * Idle Hook (Optional Performance Monitoring)
 * ============================================================================ */

void vApplicationIdleHook(void)
{
    // Low-power idle operations
    // In production, could enable light sleep here
}

void vApplicationTickHook(void)
{
    // Called from tick interrupt
    // Keep this VERY short
}

/* ============================================================================
 * Main Entry Point
 * ============================================================================ */

void app_main(void)
{
    // Print system information
    print_system_info();
    verify_freertos_config();
    
    // Initialize hardware (Ethernet, NVS, etc.)
    if (hardware_init() != 0) {
        ESP_LOGE(TAG, "Hardware initialization failed");
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    
    // Initialize RTOS structures and tasks
    if (rtos_initialize() != 0) {
        ESP_LOGE(TAG, "RTOS initialization failed");
        while (1) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    
    ESP_LOGI(TAG, "System startup complete. Scheduler starting...\n");
    
    // The scheduler takes over from here
    // Note: vTaskStartScheduler() never returns
    
    // In ESP-IDF, the scheduler is started automatically
    // We stay here to prevent task stack overflow
    
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));  // Idle loop
        
        // Optional: Print periodic health check
        if ((xTaskGetTickCount() % 60000) == 0) {  // Every 60 seconds
            ESP_LOGI(TAG, "[HEALTH] Heap: %u bytes, Buffer: %u/%d frames",
                     esp_get_free_heap_size(),
                     circular_buffer_count(&g_packet_buffer),
                     RING_BUFFER_SIZE);
        }
    }
}

/* ============================================================================
 * Assertion and Panic Handlers
 * ============================================================================ */

void vAssertCalled(uint32_t ulLine, const char *pcFile)
{
    ESP_LOGE(TAG, "[ASSERT] %s:%lu", pcFile, ulLine);
    // Halt
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ============================================================================
 * Stack Overflow Hook
 * ============================================================================ */

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    ESP_LOGE(TAG, "[STACK OVERFLOW] Task: %s", pcTaskName);
    // Halt
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* ============================================================================
 * Memory Allocation Failure Hook (if using heap_trace)
 * ============================================================================ */

void vApplicationMallocFailedHook(void)
{
    ESP_LOGE(TAG, "[MALLOC FAILED] Out of heap memory");
    // Halt
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
