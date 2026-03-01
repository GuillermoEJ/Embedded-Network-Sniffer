#ifndef CIRCULAR_BUFFER_H
#define CIRCULAR_BUFFER_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "FreeRTOS.h"
#include "semphr.h"

/*
 * Zero-Copy Circular Buffer for Network Packet DMA
 * - Task A (Capture) writes to write_idx
 * - Task B (Parser) reads from read_idx
 * - Synchronization via Mutex + EventGroup
 */

#define RING_BUFFER_SIZE        64      // Number of frames in ring
#define MAX_FRAME_SIZE          2048    // Max payload per frame (Ethernet 1500 + headers)

typedef struct {
    uint8_t     *buffer;                // Pointer to raw frame data (from DMA)
    uint16_t    length;                 // Frame length in bytes
    uint32_t    timestamp_ms;           // Capture timestamp (FreeRTOS tick)
    uint8_t     interface_id;           // 0=Ethernet, 1=WiFi, etc.
    uint8_t     flags;                  // Reserved for future use
} frame_descriptor_t;

typedef struct {
    // Ring buffer of frame descriptors
    frame_descriptor_t  frames[RING_BUFFER_SIZE];
    
    // Raw frame storage (pre-allocated)
    uint8_t     frame_data[RING_BUFFER_SIZE][MAX_FRAME_SIZE];
    
    // Ring indices
    volatile uint32_t   write_idx;      // Task A writes here (ISR context safe)
    volatile uint32_t   read_idx;       // Task B reads here
    
    // Statistics
    volatile uint64_t   total_frames;   // Total frames captured (since init)
    volatile uint32_t   dropped_frames; // Frames lost due to overflow
    volatile uint32_t   total_bytes;    // Total bytes captured
    
    // Synchronization primitives
    SemaphoreHandle_t   mutex;          // Protects metadata access
    EventGroupHandle_t  event_group;    // Frame ready, overflow events
    
    // Flags
    uint8_t     initialized;
    uint8_t     overflow_occurred;      // Sticky flag for diagnostics
} circular_buffer_t;

// Event bits for EventGroup
#define EVENT_FRAME_READY       (1 << 0)    // New frame available
#define EVENT_BUFFER_OVERFLOW   (1 << 1)    // Buffer overflow detected
#define EVENT_SHUTDOWN          (1 << 2)    // Signal to stop processing

/* ============================================================================
 * Public API
 * ============================================================================ */

/**
 * Initialize circular buffer and synchronization primitives
 * 
 * @param[in,out] cb  Pointer to circular_buffer_t structure
 * @return         0 on success, -1 on error
 */
int circular_buffer_init(circular_buffer_t *cb);

/**
 * Deinitialization (cleanup synchronization primitives)
 * 
 * @param[in] cb  Pointer to circular_buffer_t structure
 */
void circular_buffer_deinit(circular_buffer_t *cb);

/**
 * Write (append) a frame to the circular buffer
 * Called by TASK_A (Capture) at ISR or task level
 * 
 * @param[in,out] cb        Circular buffer
 * @param[in] data          Raw frame data
 * @param[in] length        Frame length in bytes
 * @param[in] timestamp_ms  Capture timestamp
 * @return                  0 success, -1 if buffer full (overflow)
 */
int circular_buffer_write(circular_buffer_t *cb, 
                          const uint8_t *data, 
                          uint16_t length, 
                          uint32_t timestamp_ms);

/**
 * Read (consume) a frame from the circular buffer
 * Called by TASK_B (Parser) - blocking until frame available
 * 
 * @param[in,out] cb        Circular buffer
 * @param[out] frame        Output frame descriptor (points to internal storage)
 * @param[in] timeout_ms    Max time to wait for frame (0 = no wait, portMAX_DELAY = infinite)
 * @return                  0 success, -1 if no frame available within timeout
 */
int circular_buffer_read(circular_buffer_t *cb, 
                         frame_descriptor_t *frame, 
                         uint32_t timeout_ms);

/**
 * Peek at next frame without consuming it
 * 
 * @param[in] cb            Circular buffer
 * @param[out] frame        Output frame descriptor
 * @return                  0 success, -1 if buffer empty
 */
int circular_buffer_peek(circular_buffer_t *cb, 
                         frame_descriptor_t *frame);

/**
 * Get current fill level (diagnostic)
 * 
 * @param[in] cb  Circular buffer
 * @return        Number of frames currently in buffer
 */
uint32_t circular_buffer_count(circular_buffer_t *cb);

/**
 * Get buffer utilization percentage
 * 
 * @param[in] cb  Circular buffer
 * @return        0-100 percentage
 */
uint8_t circular_buffer_utilization(circular_buffer_t *cb);

/**
 * Clear all frames (reset indices)
 * WARNING: Not thread-safe, call during init only
 * 
 * @param[in,out] cb  Circular buffer
 */
void circular_buffer_clear(circular_buffer_t *cb);

/**
 * Get statistics snapshot
 * 
 * @param[in] cb              Circular buffer
 * @param[out] total_frames   Total frames ever captured
 * @param[out] dropped_frames Dropped frames due to overflow
 * @param[out] total_bytes    Total bytes captured
 */
void circular_buffer_get_stats(circular_buffer_t *cb,
                               uint64_t *total_frames,
                               uint32_t *dropped_frames,
                               uint32_t *total_bytes);

/**
 * Block until buffer has at least one frame or timeout occurs
 * Low-level: used by TASK_B for efficient waiting
 * 
 * @param[in] cb            Circular buffer
 * @param[in] timeout_ticks FreeRTOS ticks to wait (0 = no wait)
 * @return                  pdTRUE if frame ready, pdFALSE on timeout
 */
BaseType_t circular_buffer_wait_for_frame(circular_buffer_t *cb, 
                                           TickType_t timeout_ticks);

/* ============================================================================
 * Internal Helper Functions (called by driver/ISR)
 * ============================================================================ */

/**
 * Mark overflow condition (called from IRQ when write wraps around read)
 * 
 * @param[in,out] cb  Circular buffer
 */
void circular_buffer_mark_overflow(circular_buffer_t *cb);

/**
 * Signal that frame is ready for reading (TASK_A calls this after write)
 * 
 * @param[in] cb  Circular buffer
 */
void circular_buffer_signal_frame_ready(circular_buffer_t *cb);

#endif // CIRCULAR_BUFFER_H
