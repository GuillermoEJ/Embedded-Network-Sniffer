#ifndef RTOS_CONFIG_H
#define RTOS_CONFIG_H

#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"

/*
 * FreeRTOS Task Configuration and Global Structures
 * Defines task priorities, stack sizes, and synchronization primitives
 */

/* ============================================================================
 * TASK PRIORITIES (0=lowest, configMAX_PRIORITIES-1=highest)
 * ============================================================================ */

#define TASK_CAPTURE_PRIORITY       5   // CRITICAL: ISR deferred processing
#define TASK_PARSER_PRIORITY        4   // HIGH: Protocol analysis
#define TASK_UI_PRIORITY            2   // LOW: Serial output / OLED display
#define TASK_MONITOR_PRIORITY       1   // VERY LOW: Diagnostics

/* ============================================================================
 * TASK STACK SIZES (in words, architecture dependent)
 * ESP32: 32-bit word = 4 bytes, typical stack 2048-4096 for simple tasks
 * ============================================================================ */

#define TASK_CAPTURE_STACK          2048    // Frame capture + DMA handling
#define TASK_PARSER_STACK           4096    // Protocol parsing, filtering, anomaly detection
#define TASK_UI_STACK               2048    // UART/Serial output, formatting
#define TASK_MONITOR_STACK          1024    // Stats aggregation, minimal

/* ============================================================================
 * TIMING PARAMETERS (milliseconds and microseconds)
 * ============================================================================ */

#define TICK_RATE_MS                1       // FreeRTOS tick = 1ms (configTICK_RATE_HZ = 1000)
#define CAPTURE_POLL_PERIOD_US      50      // Poll hardware buffer every 50μs
#define PARSER_TIMEOUT_MS           5       // Parser must complete within 5ms
#define UI_UPDATE_INTERVAL_MS       1000    // Update UI every 1 second
#define STATS_SAMPLE_INTERVAL_MS    100     // Bandwidth sample every 100ms
#define ANOMALY_CHECK_INTERVAL_MS   1000    // Anomaly detection window check

/* ============================================================================
 * QUEUE SIZES
 * ============================================================================ */

#define QUEUE_FRAMES_SIZE           64      // Max frames in A→B queue (must match ring buffer)
#define QUEUE_LOG_SIZE              32      // Internal logging queue (optional)

/* ============================================================================
 * Global Task Handles and Synchronization Primitives
 * ============================================================================ */

typedef struct {
    // Task handles
    TaskHandle_t        handle_capture;     // TASK_A: Frame capture
    TaskHandle_t        handle_parser;      // TASK_B: Protocol parsing
    TaskHandle_t        handle_ui;          // TASK_C: User interface
    TaskHandle_t        handle_monitor;     // TASK_D: Monitoring/diagnostics
    
    // Synchronization
    QueueHandle_t       queue_frames;       // TASK_A → TASK_B: parsed frames
    SemaphoreHandle_t   sem_frame_ready;    // ISR → TASK_B: frame notification
    SemaphoreHandle_t   mutex_stats;        // TASK_B ↔ TASK_C: stats protection
    EventGroupHandle_t  event_group;        // Broadcast events (frame ready, overflow, shutdown)
    
    // Diagnostic flags
    volatile uint32_t   flag_shutdown;      // Request graceful shutdown
    volatile uint32_t   flag_debug_mode;    // Enable verbose logging
    volatile uint32_t   flag_filter_enabled;// Enable packet filtering
    
} rtos_context_t;

extern rtos_context_t g_rtos;  // Global RTOS context (defined in main.c)

/* ============================================================================
 * Task Function Declarations (implemented by respective modules)
 * ============================================================================ */

/**
 * TASK_A: Packet Capture from Hardware Buffer
 * - Polls MAC hardware or listens to RX interrupt
 * - Copies frames to circular buffer
 * - Signals TASK_B when frames available
 * 
 * Priority: MAX (5)
 * Stack: 2048 bytes
 * Trigger: Hardware interrupt or polling
 */
void task_capture(void *pvParameters);

/**
 * TASK_B: Protocol Parsing and Anomaly Detection
 * - Consumes frames from circular buffer
 * - Parses L2/L3/L4 headers
 * - Applies filters
 * - Detects anomalies (SYN flood, port scan)
 * - Updates statistics
 * 
 * Priority: HIGH (4)
 * Stack: 4096 bytes
 * Trigger: Frame ready event + queue notify
 */
void task_parser(void *pvParameters);

/**
 * TASK_C: User Interface and Logging
 * - Outputs statistics to UART/Serial at 921600 baud
 * - Optional: Updates OLED display
 * - Formats metrics (JSON, CSV, or plain text)
 * 
 * Priority: LOW (2)
 * Stack: 2048 bytes
 * Trigger: Timer (every 1000ms)
 */
void task_ui(void *pvParameters);

/**
 * TASK_D: System Monitoring (optional)
 * - FreeRTOS heap usage
 * - Task CPU load estimation
 * - Buffer statistics
 * 
 * Priority: IDLE (1)
 * Stack: 1024 bytes
 * Trigger: Timer (every 5000ms)
 */
void task_monitor(void *pvParameters);

/* ============================================================================
 * RTOS Initialization Function
 * ============================================================================ */

/**
 * Initialize all FreeRTOS structures, tasks, and synchronization primitives
 * Call from main() before vTaskStartScheduler()
 * 
 * @return 0 on success, -1 on failure
 */
int rtos_initialize(void);

/**
 * Cleanup RTOS structures on shutdown
 * Stop all tasks, delete semaphores, etc.
 */
void rtos_cleanup(void);

/**
 * Signal shutdown to all tasks
 * Clear all events and queues to allow tasks to exit gracefully
 */
void rtos_request_shutdown(void);

#endif // RTOS_CONFIG_H
