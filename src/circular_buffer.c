/*
 * circular_buffer.c - Ring Buffer Implementation for Zero-Copy Packet Storage
 * 
 * Fast, thread-safe circular buffer using FreeRTOS synchronization primitives
 * Designed for maximum throughput with minimal latency
 */

#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "FreeRTOS.h"
#include "semphr.h"
#include "event_groups.h"
#include "task.h"

#include "../include/circular_buffer.h"

/* ============================================================================
 * Initialization
 * ============================================================================ */

int circular_buffer_init(circular_buffer_t *cb)
{
    if (!cb) {
        return -1;
    }
    
    // Initialize indices
    cb->write_idx = 0;
    cb->read_idx = 0;
    cb->total_frames = 0;
    cb->dropped_frames = 0;
    cb->total_bytes = 0;
    cb->overflow_occurred = 0;
    
    // Create synchronization primitives
    cb->mutex = xSemaphoreCreateMutex();
    if (cb->mutex == NULL) {
        return -1;
    }
    
    cb->event_group = xEventGroupCreate();
    if (cb->event_group == NULL) {
        vSemaphoreDelete(cb->mutex);
        return -1;
    }
    
    cb->initialized = 1;
    return 0;
}

void circular_buffer_deinit(circular_buffer_t *cb)
{
    if (!cb || !cb->initialized) {
        return;
    }
    
    if (cb->mutex) {
        vSemaphoreDelete(cb->mutex);
        cb->mutex = NULL;
    }
    
    if (cb->event_group) {
        vEventGroupDelete(cb->event_group);
        cb->event_group = NULL;
    }
    
    cb->initialized = 0;
}

/* ============================================================================
 * Core Write / Read Operations
 * ============================================================================ */

/**
 * Internal helper: Calculate next ring index
 */
static inline uint32_t next_index(uint32_t current)
{
    return (current + 1) % RING_BUFFER_SIZE;
}

/**
 * Internal helper: Check if buffer is full
 */
static inline bool is_buffer_full(circular_buffer_t *cb)
{
    return next_index(cb->write_idx) == cb->read_idx;
}

/**
 * Internal helper: Check if buffer is empty
 */
static inline bool is_buffer_empty(circular_buffer_t *cb)
{
    return cb->write_idx == cb->read_idx;
}

int circular_buffer_write(circular_buffer_t *cb,
                          const uint8_t *data,
                          uint16_t length,
                          uint32_t timestamp_ms)
{
    if (!cb || !cb->initialized || !data || length == 0) {
        return -1;
    }
    
    if (length > MAX_FRAME_SIZE) {
        // Frame too large - truncate or reject
        return -1;
    }
    
    // Check for overflow
    if (is_buffer_full(cb)) {
        cb->dropped_frames++;
        cb->overflow_occurred = 1;
        xEventGroupSetBitsFromISR(cb->event_group, EVENT_BUFFER_OVERFLOW, NULL);
        return -1;  // Buffer full, packet dropped
    }
    
    // Get current write frame descriptor
    uint32_t idx = cb->write_idx;
    frame_descriptor_t *frame = &cb->frames[idx];
    
    // Copy frame data to pre-allocated storage
    memcpy(cb->frame_data[idx], data, length);
    
    // Fill descriptor
    frame->buffer = cb->frame_data[idx];
    frame->length = length;
    frame->timestamp_ms = timestamp_ms;
    frame->interface_id = 0;  // Ethernet
    frame->flags = 0;
    
    // Update statistics (volatile, ISR-safe)
    cb->total_frames++;
    cb->total_bytes += length;
    
    // Advance write pointer
    cb->write_idx = next_index(idx);
    
    return 0;
}

int circular_buffer_read(circular_buffer_t *cb,
                         frame_descriptor_t *frame,
                         uint32_t timeout_ms)
{
    if (!cb || !cb->initialized || !frame) {
        return -1;
    }
    
    TickType_t timeout_ticks = (timeout_ms == 0) ? 0 :
                                (timeout_ms / portTICK_PERIOD_MS);
    
    // Wait for frame to be available
    EventBits_t bits = xEventGroupWaitBits(
        cb->event_group,
        EVENT_FRAME_READY | EVENT_SHUTDOWN,
        pdTRUE,          // Clear bits after wait
        pdFALSE,         // OR logic (not AND)
        timeout_ticks
    );
    
    // Check for shutdown signal
    if (bits & EVENT_SHUTDOWN) {
        return -1;
    }
    
    // Check if buffer is empty
    if (is_buffer_empty(cb)) {
        return -1;  // Timeout or shutdown
    }
    
    // Get current read frame
    uint32_t idx = cb->read_idx;
    frame_descriptor_t *src = &cb->frames[idx];
    
    // Copy descriptor
    memcpy(frame, src, sizeof(frame_descriptor_t));
    
    // Advance read pointer
    cb->read_idx = next_index(idx);
    
    return 0;
}

int circular_buffer_peek(circular_buffer_t *cb,
                         frame_descriptor_t *frame)
{
    if (!cb || !cb->initialized || !frame) {
        return -1;
    }
    
    if (is_buffer_empty(cb)) {
        return -1;
    }
    
    // Copy without advancing read_idx
    memcpy(frame, &cb->frames[cb->read_idx], sizeof(frame_descriptor_t));
    
    return 0;
}

/* ============================================================================
 * Utility Functions
 * ============================================================================ */

uint32_t circular_buffer_count(circular_buffer_t *cb)
{
    if (!cb || !cb->initialized) {
        return 0;
    }
    
    int32_t diff = (int32_t)cb->write_idx - (int32_t)cb->read_idx;
    if (diff < 0) {
        diff += RING_BUFFER_SIZE;
    }
    
    return (uint32_t)diff;
}

uint8_t circular_buffer_utilization(circular_buffer_t *cb)
{
    uint32_t count = circular_buffer_count(cb);
    return (count * 100) / RING_BUFFER_SIZE;
}

void circular_buffer_clear(circular_buffer_t *cb)
{
    if (!cb || !cb->initialized) {
        return;
    }
    
    cb->write_idx = 0;
    cb->read_idx = 0;
    cb->total_frames = 0;
    cb->total_bytes = 0;
    cb->dropped_frames = 0;
    cb->overflow_occurred = 0;
}

void circular_buffer_get_stats(circular_buffer_t *cb,
                               uint64_t *total_frames,
                               uint32_t *dropped_frames,
                               uint32_t *total_bytes)
{
    if (!cb) {
        return;
    }
    
    // These are volatile reads - safe from ISR
    if (total_frames) {
        *total_frames = cb->total_frames;
    }
    if (dropped_frames) {
        *dropped_frames = cb->dropped_frames;
    }
    if (total_bytes) {
        *total_bytes = cb->total_bytes;
    }
}

BaseType_t circular_buffer_wait_for_frame(circular_buffer_t *cb,
                                           TickType_t timeout_ticks)
{
    if (!cb || !cb->initialized) {
        return pdFALSE;
    }
    
    EventBits_t bits = xEventGroupWaitBits(
        cb->event_group,
        EVENT_FRAME_READY,
        pdFALSE,  // Don't clear bits
        pdFALSE,  // OR logic
        timeout_ticks
    );
    
    return (bits & EVENT_FRAME_READY) ? pdTRUE : pdFALSE;
}

void circular_buffer_mark_overflow(circular_buffer_t *cb)
{
    if (!cb || !cb->initialized) {
        return;
    }
    
    cb->overflow_occurred = 1;
    cb->dropped_frames++;
    
    // Signal overflow event (ISR-safe)
    BaseType_t higher_prio_woken = pdFALSE;
    xEventGroupSetBitsFromISR(cb->event_group, EVENT_BUFFER_OVERFLOW,
                               &higher_prio_woken);
    
    if (higher_prio_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void circular_buffer_signal_frame_ready(circular_buffer_t *cb)
{
    if (!cb || !cb->initialized) {
        return;
    }
    
    // Signal frame ready (ISR-safe)
    BaseType_t higher_prio_woken = pdFALSE;
    xEventGroupSetBitsFromISR(cb->event_group, EVENT_FRAME_READY,
                               &higher_prio_woken);
    
    if (higher_prio_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

/* ============================================================================
 * Diagnostic / Debug Functions
 * ============================================================================ */

void circular_buffer_print_stats(circular_buffer_t *cb)
{
    if (!cb) {
        return;
    }
    
    uint32_t count = circular_buffer_count(cb);
    uint8_t util = circular_buffer_utilization(cb);
    
    printf("=== Circular Buffer Stats ===\n");
    printf("Total frames: %llu\n", cb->total_frames);
    printf("Dropped frames: %u\n", cb->dropped_frames);
    printf("Total bytes: %u\n", cb->total_bytes);
    printf("Current items: %u / %d (%.1f%%)\n",
           count, RING_BUFFER_SIZE, (float)util);
    printf("Overflow occurred: %s\n",
           cb->overflow_occurred ? "YES" : "NO");
    printf("Write index: %u, Read index: %u\n",
           cb->write_idx, cb->read_idx);
}
