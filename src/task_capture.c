/*
 * task_capture.c - TASK_A: Packet Capture from MAC Hardware
 * 
 * High-priority task that polls/receives MAC frames and writes them
 * to the circular buffer for processing by TASK_B
 * 
 * Priority: 5 (MAXIMUM)
 * Stack: 2048 bytes
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/event_groups.h>
#include <esp_log.h>
#include <sys/time.h>

#include "../include/circular_buffer.h"
#include "../include/rtos_config.h"

static const char *TAG = "TASK_CAPTURE";

// External references (from main.c)
extern rtos_context_t g_rtos;
extern circular_buffer_t g_packet_buffer;

/* ============================================================================
 * Hardware Abstraction Layer (Driver Interface)
 * ============================================================================ */

/**
 * Platform-specific function to get next available frame from MAC
 * This would be implemented by the hardware driver layer
 * 
 * Returns:
 *  1 if frame received
 *  0 if no frame available
 * -1 if error
 */
extern int hw_get_next_frame(uint8_t *buffer, uint16_t *length, uint32_t timeout_us);

/* ============================================================================
 * Capture Statistics (Performance Monitoring)
 * ============================================================================ */

typedef struct {
    uint32_t frames_captured;
    uint32_t bytes_captured;
    uint32_t frames_dropped;
    uint32_t poll_iterations;
    uint32_t max_latency_us;
    uint32_t total_latency_us;
    uint32_t last_update_ms;
} capture_stats_t;

static capture_stats_t capture_stats = {0};

/* ============================================================================
 * Main Capture Loop
 * ============================================================================ */

/**
 * TASK_A: Packet Capture
 * 
 * Flow:
 * 1. Wait for interrupt or poll hardware buffer
 * 2. Read frame from MAC DMA
 * 3. Write to circular buffer
 * 4. Update statistics
 * 5. Signal TASK_B if buffer has frames
 */
void task_capture(void *pvParameters)
{
    ESP_LOGI(TAG, "Capture task started (Priority: %d, Stack: %d bytes)",
             uxTaskPriorityGet(NULL), TASK_CAPTURE_STACK);
    
    uint8_t frame_buffer[2048];  // Temporary frame storage
    uint16_t frame_length;
    uint32_t loop_count = 0;
    uint32_t last_stats_update = xTaskGetTickCount();
    
    // Startup delay to allow hardware to stabilize
    vTaskDelay(pdMS_TO_TICKS(100));
    
    /* ========== MAIN CAPTURE LOOP ========== */
    while (!g_rtos.flag_shutdown) {
        
        // --- Option 1: Interrupt-driven capture (preferred) ---
        // In real implementation, we would wait on a notification from ISR
        // For now, we use polling:
        
        // --- Option 2: Polling capture (universal) ---
        int ret = hw_get_next_frame(frame_buffer, &frame_length,
                                     CAPTURE_POLL_PERIOD_US);
        loop_count++;
        
        if (ret > 0) {  // Frame received
            
            // Get current timestamp (for latency measurement)
            uint32_t timestamp_ms = xTaskGetTickCount();
            
            // Write to circular buffer
            if (circular_buffer_write(&g_packet_buffer, frame_buffer,
                                      frame_length, timestamp_ms) == 0) {
                
                // Statistics update
                capture_stats.frames_captured++;
                capture_stats.bytes_captured += frame_length;
                
                // Signal frame ready to TASK_B
                circular_buffer_signal_frame_ready(&g_packet_buffer);
                
            } else {
                // Buffer overflow -- frame dropped
                capture_stats.frames_dropped++;
                circular_buffer_mark_overflow(&g_packet_buffer);
                
                ESP_LOGW(TAG, "Frame dropped due to buffer overflow");
            }
            
        } else if (ret < 0) {
            // Hardware error
            ESP_LOGE(TAG, "Hardware error reading frame");
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        
        // --- Periodic Statistics Log ---
        uint32_t now = xTaskGetTickCount();
        if ((now - last_stats_update) > 5000) {  // Every 5 seconds
            
            ESP_LOGI(TAG, "[CAPTURE STATS (5s)]");
            ESP_LOGI(TAG, "  Frames captured: %u", capture_stats.frames_captured);
            ESP_LOGI(TAG, "  Bytes captured: %u", capture_stats.bytes_captured);
            ESP_LOGI(TAG, "  Frames dropped: %u", capture_stats.frames_dropped);
            ESP_LOGI(TAG, "  Poll iterations: %u", capture_stats.poll_iterations);
            ESP_LOGI(TAG, "  Buffer utilization: %d%%",
                     circular_buffer_utilization(&g_packet_buffer));
            
            // Reset counters
            capture_stats.poll_iterations = 0;
            capture_stats.frames_captured = 0;
            capture_stats.frames_dropped = 0;
            last_stats_update = now;
        }
        
        // --- Yield if we've done a lot of work ---
        // This prevents task starvation but keeps capture priority high
        if ((loop_count % 1000) == 0) {
            taskYIELD();
        }
    }
    
    ESP_LOGI(TAG, "Capture task shutting down...");
    vTaskDelete(NULL);
}

/* ============================================================================
 * Alternative: Interrupt-Driven Capture (for future implementation)
 * ============================================================================ */

/**
 * ISR-context function called by MAC driver when frame is available
 * This is an alternative to polling
 */
void capture_isr_frame_ready(const uint8_t *frame_data, uint16_t frame_len)
{
    // CRITICAL: Must be very fast, ISR-safe operations only
    
    // Write to circular buffer (ISR-safe version)
    if (circular_buffer_write(&g_packet_buffer, frame_data, frame_len,
                              xTaskGetTickCountFromISR()) == 0) {
        // Notify TASK_B
        circular_buffer_signal_frame_ready(&g_packet_buffer);
    } else {
        // Mark overflow
        circular_buffer_mark_overflow(&g_packet_buffer);
    }
}

/* ============================================================================
 * Diagnostic / Configuration Functions
 * ============================================================================ */

/**
 * Get capture statistics
 */
void capture_get_stats(uint32_t *frames, uint32_t *bytes, uint32_t *dropped)
{
    if (frames) *frames = capture_stats.frames_captured;
    if (bytes) *bytes = capture_stats.bytes_captured;
    if (dropped) *dropped = capture_stats.frames_dropped;
}

/**
 * Reset capture statistics
 */
void capture_reset_stats(void)
{
    memset(&capture_stats, 0, sizeof(capture_stats_t));
}

/* ============================================================================
 * Hardware Driver Stub (for testing without real hardware)
 * ============================================================================ */

#ifdef CONFIG_TEST_MODE

// Simple test frame generator for development
static uint8_t test_frame_counter = 0;

int hw_get_next_frame(uint8_t *buffer, uint16_t *length, uint32_t timeout_us)
{
    // Generate synthetic frames for testing
    // Return 0 most of the time, 1 occasionally with test data
    
    static uint32_t counter = 0;
    counter++;
    
    if ((counter % 100) == 0) {
        // Generate test Ethernet frame (64 bytes minimum)
        // Destination MAC: FF:FF:FF:FF:FF:FF (broadcast)
        // Source MAC: AA:BB:CC:DD:EE:FF
        // EtherType: 0x0800 (IPv4)
        
        uint8_t test_frame[] = {
            // Ethernet header
            0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,  // Dest MAC (broadcast)
            0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,  // Src MAC
            0x08, 0x00,                          // EtherType (IPv4)
            
            // IPv4 header
            0x45,                                // Version (4) | IHL (5)
            0x00,                                // DSCP | ECN
            0x00, 0x54,                          // Total Length (84 bytes)
            0x12, 0x34,                          // Identification
            0x40, 0x00,                          // Flags (DF) | Fragment Offset
            0x40,                                // TTL
            0x06,                                // Protocol (TCP)
            0x00, 0x00,                          // Header Checksum
            0xC0, 0xA8, 0x01, 0x64,              // Src IP: 192.168.1.100
            0xC0, 0xA8, 0x01, 0x01,              // Dst IP: 192.168.1.1
            
            // TCP header
            0x00, 0x50,                          // Src Port (80)
            0x12, 0x34,                          // Dst Port (4660)
            0x00, 0x00, 0x00, 0x01,              // Seq Num
            0x00, 0x00, 0x00, 0x00,              // Ack Num
            0x50, 0x02,                          // Data Offset (5) | Flags (SYN)
            0x20, 0x00,                          // Window Size
            0x00, 0x00,                          // Checksum
            0x00, 0x00,                          // Urgent Pointer
            
            // Payload (minimum to reach 64 bytes total)
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00
        };
        
        memcpy(buffer, test_frame, sizeof(test_frame));
        *length = sizeof(test_frame);
        return 1;  // Frame available
    }
    
    return 0;  // No frame
}

#else
// Placeholder for real hardware
int hw_get_next_frame(uint8_t *buffer, uint16_t *length, uint32_t timeout_us)
{
    // TODO: Implement real hardware frame read
    // This would interface with the Ethernet MAC driver
    
    // For now, return no frame
    return 0;
}
#endif  // CONFIG_TEST_MODE
