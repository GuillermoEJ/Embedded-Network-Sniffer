/*
 * task_ui.c - TASK_C: User Interface and Serial Output
 * 
 * Low-priority task that outputs statistics and metrics
 * Sends formatted data over UART (Serial) at 921600 baud
 * Optional: Updates OLED display
 * 
 * Priority: 2
 * Stack: 2048 bytes
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <esp_log.h>

#include "../include/circular_buffer.h"
#include "../include/rtos_config.h"
#include "../include/traffic_stats.h"

static const char *TAG = "TASK_UI";

// External references
extern rtos_context_t g_rtos;
extern circular_buffer_t g_packet_buffer;

/* ============================================================================
 * Serial Output Formatting
 * ============================================================================ */

/**
 * Print header banner
 */
static void print_header(void)
{
    printf("\n");
    printf("╔════════════════════════════════════════════════════════════════╗\n");
    printf("║        Network Sniffer - Real-time Traffic Analysis           ║\n");
    printf("║              Embedded System with FreeRTOS                    ║\n");
    printf("╚════════════════════════════════════════════════════════════════╝\n");
    printf("\n");
}

/**
 * Print formatted statistics
 */
static void print_statistics(void)
{
    printf("┌─ Network Statistics ─────────────────────────────────────────┐\n");
    printf("│ Capture Status:                                              │\n");
    printf("│   Buffer Utilization: %u frames (%.1f%%)                      │\n",
           circular_buffer_count(&g_packet_buffer),
           (float)circular_buffer_utilization(&g_packet_buffer));
    
    uint64_t total_frames;
    uint32_t dropped_frames, total_bytes;
    circular_buffer_get_stats(&g_packet_buffer, &total_frames, &dropped_frames, &total_bytes);
    
    printf("│   Total Frames Captured: %llu                           │\n", total_frames);
    printf("│   Dropped Frames: %u                                    │\n", dropped_frames);
    printf("│   Total Bytes: %u KB (%.2f MB)                         │\n",
           total_bytes / 1024, (float)total_bytes / (1024 * 1024));
    
    if (total_frames > 0) {
        float loss_percent = ((float)dropped_frames / (total_frames + dropped_frames)) * 100.0f;
        printf("│   Loss Rate: %.2f%%                                         │\n", loss_percent);
    }
    
    printf("└──────────────────────────────────────────────────────────────┘\n");
}

/**
 * Print simple text format (human readable)
 */
static void print_simple_text(void)
{
    print_header();
    print_statistics();
    
    printf("\n");
    printf("═══════════════════════════════════════════════════════════════\n");
    printf("Timestamp: %u ms\n", xTaskGetTickCount());
    printf("═══════════════════════════════════════════════════════════════\n");
    printf("\n");
}

/**
 * Print JSON format (for data logging)
 */
static void print_json_format(void)
{
    uint64_t total_frames;
    uint32_t dropped_frames, total_bytes;
    circular_buffer_get_stats(&g_packet_buffer, &total_frames, &dropped_frames, &total_bytes);
    
    printf("{\n");
    printf("  \"timestamp_ms\": %u,\n", xTaskGetTickCount());
    printf("  \"buffer\": {\n");
    printf("    \"utilization_percent\": %.1f,\n", 
           (float)circular_buffer_utilization(&g_packet_buffer));
    printf("    \"current_frames\": %u,\n", circular_buffer_count(&g_packet_buffer));
    printf("    \"max_frames\": %d\n", RING_BUFFER_SIZE);
    printf("  },\n");
    printf("  \"statistics\": {\n");
    printf("    \"total_frames_captured\": %llu,\n", total_frames);
    printf("    \"dropped_frames\": %u,\n", dropped_frames);
    printf("    \"total_bytes_captured\": %u,\n", total_bytes);
    printf("    \"loss_rate_percent\": %.2f\n",
           total_frames > 0 ? ((float)dropped_frames / (total_frames + dropped_frames)) * 100.0f : 0.0f);
    printf("  }\n");
    printf("}\n");
}

/**
 * Print CSV format (for external analysis)
 */
static void print_csv_format(void)
{
    static uint32_t csv_sequence = 0;
    uint64_t total_frames;
    uint32_t dropped_frames, total_bytes;
    circular_buffer_get_stats(&g_packet_buffer, &total_frames, &dropped_frames, &total_bytes);
    
    // Print header once
    if (csv_sequence == 0) {
        printf("sequence,timestamp_ms,buffer_util_pct,buffer_frames,total_frames,dropped_frames,total_bytes\n");
    }
    
    printf("%u,%u,%.1f,%u,%llu,%u,%u\n",
           csv_sequence++,
           xTaskGetTickCount(),
           (float)circular_buffer_utilization(&g_packet_buffer),
           circular_buffer_count(&g_packet_buffer),
           total_frames,
           dropped_frames,
           total_bytes);
}

/* ============================================================================
 * OLED Display Support (Optional)
 * ============================================================================ */

#ifdef CONFIG_ENABLE_OLED_DISPLAY

// Placeholder for OLED functions
void oled_init(void) {
    // TODO: Initialize OLED driver (SSD1306 I2C)
}

void oled_clear(void) {
    // TODO: Clear display
}

void oled_write_line(uint8_t line, const char *text) {
    // TODO: Write text to line
}

void update_oled_display(void) {
    oled_clear();
    
    char buffer[32];
    oled_write_line(0, "Network Sniffer");
    
    snprintf(buffer, sizeof(buffer), "Frames: %llu", 0);  // TODO: Get actual count
    oled_write_line(1, buffer);
    
    snprintf(buffer, sizeof(buffer), "Buffer: %d%%", circular_buffer_utilization(&g_packet_buffer));
    oled_write_line(2, buffer);
}

#endif  // CONFIG_ENABLE_OLED_DISPLAY

/* ============================================================================
 * Main UI Task Loop (TASK_C)
 * ============================================================================ */

/**
 * Output format enumeration
 */
typedef enum {
    FORMAT_TEXT,    // Human-readable
    FORMAT_JSON,    // JSON format
    FORMAT_CSV      // CSV format
} output_format_t;

static output_format_t current_format = FORMAT_TEXT;

void task_ui(void *pvParameters)
{
    ESP_LOGI(TAG, "UI task started (Priority: %d, Stack: %d bytes)",
             uxTaskPriorityGet(NULL), TASK_UI_STACK);
    
    // Wait for system to stabilize
    vTaskDelay(pdMS_TO_TICKS(500));
    
    // Print startup banner
    print_header();
    
    uint32_t ui_cycle = 0;
    
    while (!g_rtos.flag_shutdown) {
        
        // Wait for update interval (default 1 second)
        vTaskDelay(pdMS_TO_TICKS(UI_UPDATE_INTERVAL_MS));
        
        uint32_t now_ticks = xTaskGetTickCount();
        
        // Clear screen occasionally (every 20 cycles = 20 seconds)
        if ((ui_cycle % 20) == 0) {
            printf("\n");
            printf("═══════════════════════════════════════════════════════════════\n");
        }
        
        // --- Output in selected format ---
        switch (current_format) {
            case FORMAT_TEXT:
                print_simple_text();
                break;
                
            case FORMAT_JSON:
                print_json_format();
                printf("\n");
                break;
                
            case FORMAT_CSV:
                print_csv_format();
                break;
        }
        
        // --- Optional OLED Update ---
        #ifdef CONFIG_ENABLE_OLED_DISPLAY
        if ((ui_cycle % 5) == 0) {  // Update OLED every 5 seconds
            update_oled_display();
        }
        #endif
        
        // --- Health Check ===
        if ((ui_cycle % 10) == 0) {  // Every 10 seconds
            printf("[HEALTH CHECK] Task stack: %u bytes remaining\n",
                   uxTaskGetStackHighWaterMark(NULL) * 4);  // Convert words to bytes
        }
        
        ui_cycle++;
    }
    
    printf("\n[UI] Shutting down...\n");
    vTaskDelete(NULL);
}

/* ============================================================================
 * Control Functions (can be called from other tasks)
 * ============================================================================ */

/**
 * Change output format
 */
void ui_set_output_format(int format)
{
    if (format >= FORMAT_TEXT && format <= FORMAT_CSV) {
        current_format = (output_format_t)format;
        ESP_LOGI(TAG, "Output format changed to: %d", format);
    }
}

/**
 * Get current output format
 */
int ui_get_output_format(void)
{
    return (int)current_format;
}

/**
 * Force immediate statistics printout
 */
void ui_print_stats_now(void)
{
    print_simple_text();
}

/* ============================================================================
 * Diagnostic Commands (Emergency Console)
 * ============================================================================ */

/**
 * Simple command interpreter for UART input
 * Usage: Type commands from serial terminal
 */
void ui_process_command(char *cmd)
{
    if (!cmd || strlen(cmd) == 0) {
        return;
    }
    
    // Trim whitespace
    while (*cmd == ' ' || *cmd == '\t') cmd++;
    
    // Command parsing
    if (strncmp(cmd, "help", 4) == 0) {
        printf("Available commands:\n");
        printf("  help          - Show this help\n");
        printf("  stats         - Print statistics now\n");
        printf("  format text   - Switch to text format\n");
        printf("  format json   - Switch to JSON format\n");
        printf("  format csv    - Switch to CSV format\n");
        printf("  buffer-clear  - Clear statistics (WARNING)\n");
        
    } else if (strncmp(cmd, "stats", 5) == 0) {
        print_simple_text();
        
    } else if (strncmp(cmd, "format", 6) == 0) {
        if (strstr(cmd, "text")) {
            ui_set_output_format(FORMAT_TEXT);
        } else if (strstr(cmd, "json")) {
            ui_set_output_format(FORMAT_JSON);
        } else if (strstr(cmd, "csv")) {
            ui_set_output_format(FORMAT_CSV);
        }
        
    } else if (strncmp(cmd, "buffer-clear", 12) == 0) {
        printf("Clearing buffer statistics...\n");
        circular_buffer_clear(&g_packet_buffer);
        
    } else {
        printf("Unknown command: '%s'. Type 'help' for available commands.\n", cmd);
    }
}

/* ============================================================================
 * Serial Input Handler (Optional)
 * ============================================================================ */

/**
 * Task for reading user input from UART
 * Can be integrated into TASK_C or run separately
 */
void ui_serial_input_handler(void)
{
    char input_buffer[128];
    int idx = 0;
    
    // This would read from UART in a real implementation
    // For now, this is a placeholder
    
    // while (!g_rtos.flag_shutdown) {
    //     int byte = uart_read_byte();
    //     
    //     if (byte == '\n' || byte == '\r') {
    //         input_buffer[idx] = '\0';
    //         ui_process_command(input_buffer);
    //         idx = 0;
    //     } else if (idx < sizeof(input_buffer) - 1) {
    //         input_buffer[idx++] = (char)byte;
    //     }
    // }
}
