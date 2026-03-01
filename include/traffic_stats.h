#ifndef TRAFFIC_STATS_H
#define TRAFFIC_STATS_H

#include <stdint.h>
#include <stdbool.h>
#include "FreeRTOS.h"
#include "semphr.h"

/*
 * Traffic Statistics and Real-time Metrics
 * Protected by mutex for thread-safe access
 * Fixed-point arithmetic to avoid FPU usage
 */

/* ============================================================================
 * Fixed-Point Arithmetic (Q16 format)
 * Range: [-32768.0, +32767.999...] with precision of 1/65536
 * ============================================================================ */

typedef int32_t fixed_q16_t;

#define FLOAT_TO_Q16(f)     ((fixed_q16_t)((f) * 65536.0f))
#define Q16_TO_FLOAT(q)     ((float)(q) / 65536.0f)
#define Q16_ADD(a, b)       ((a) + (b))
#define Q16_SUB(a, b)       ((a) - (b))
#define Q16_MUL(a, b)       (((int64_t)(a) * (b)) >> 16)
#define Q16_DIV(a, b)       (((int64_t)(a) << 16) / (b))

/* ============================================================================
 * Traffic Statistics Structure
 * ============================================================================ */

typedef struct {
    // === PACKET-LEVEL STATISTICS ===
    
    uint64_t total_packets;         // Total packets captured (all protocols)
    uint64_t total_bytes;           // Total bytes captured
    uint32_t packets_per_second;    // Current PPS (updated every 1s)
    uint32_t current_bandwidth_kbps;// Current bandwidth in Kbps
    
    // === PROTOCOL DISTRIBUTION ===
    
    uint32_t eth_frames;            // Ethernet frames (L2)
    uint32_t ipv4_packets;          // IPv4 packets
    uint32_t ipv6_packets;          // IPv6 packets
    uint32_t arp_packets;           // ARP packets
    
    uint32_t tcp_packets;           // TCP segments
    uint32_t udp_packets;           // UDP datagrams
    uint32_t icmp_packets;          // ICMP messages
    uint32_t igmp_packets;          // IGMP packets
    uint32_t other_packets;         // Other protocols
    
    // === TCP FLAGS DISTRIBUTION ===
    
    uint32_t tcp_syn_count;         // TCP SYN packets
    uint32_t tcp_ack_count;         // TCP ACK packets
    uint32_t tcp_fin_count;         // TCP FIN packets
    uint32_t tcp_rst_count;         // TCP RST packets
    uint32_t tcp_psh_count;         // TCP PSH packets
    
    // === MAC / IP STATISTICS ===
    
    uint32_t unique_src_macs;       // Number of unique source MACs
    uint32_t unique_dst_macs;       // Number of unique destination MACs
    uint32_t unique_src_ips;        // Number of unique source IPs
    uint32_t unique_dst_ips;        // Number of unique destination IPs
    
    // === ERROR AND ANOMALY STATISTICS ===
    
    uint32_t malformed_packets;     // Corrupted or invalid packets
    uint32_t fragmented_packets;    // IP fragmentation detected
    uint32_t tcp_retransmissions;   // Estimate of TCP retransmissions
    
    uint32_t syn_floods_detected;   // SYN flood attacks detected
    uint32_t port_scans_detected;   // Port scan attacks detected
    uint32_t anomalies_total;       // Total anomalies flagged
    
    // === PERFORMANCE METRICS ===
    
    uint32_t max_latency_us;        // Max frame processing latency
    fixed_q16_t avg_latency_us_q16; // Average latency (Q16 format)
    uint32_t buffer_peak_usage;     // Peak circular buffer usage (frames)
    uint32_t dropped_hw_frames;     // Frames dropped by hardware (DMA overflow)
    uint32_t dropped_sw_frames;     // Frames dropped by software (ring overflow)
    uint32_t packets_lost_percent;  // Percentage of packets lost
    
    // === TIMESTAMP AND CONTROL ===
    
    uint32_t last_update_ms;        // When stats were last updated
    uint32_t uptime_seconds;        // Sniffer uptime
    uint8_t  stats_valid;           // Flag: stats have been populated
    
} traffic_stats_t;

/* ============================================================================
 * Bandwidth Monitor (Sliding Window)
 * ============================================================================ */

#define BW_SAMPLES              10  // 10 samples = 1 second (100ms window)
#define BW_SAMPLE_INTERVAL_MS   100 // Sample every 100ms

typedef struct {
    uint32_t bytes_samples[BW_SAMPLES];     // Ring buffer of byte counts
    uint8_t  current_idx;                   // Index for next sample
    uint32_t last_sample_ms;                // Time of last sample
    uint32_t bytes_current_sample;          // Accumulator for current sample
    uint32_t calculated_kbps;               // Latest BW calculation
} bandwidth_monitor_t;

/* ============================================================================
 * Top Talkers / Network Summary (Optional but useful)
 * ============================================================================ */

#define MAX_TOP_TALKERS         10

typedef struct {
    uint32_t ip_address;        // Source IP
    uint32_t packet_count;      // Packets from this IP
    uint64_t byte_count;        // Bytes from this IP
    uint32_t last_seen_ms;      // Last packet timestamp
} top_talker_t;

typedef struct {
    top_talker_t talkers[MAX_TOP_TALKERS];
    uint8_t count;  // Actual number of entries
} top_talkers_t;

/* ============================================================================
 * Public Statistics API
 * ============================================================================ */

/**
 * Initialize statistics structures
 * 
 * @param[out] stats  Statistics structure to initialize
 * @return            0 on success
 */
int stats_init(traffic_stats_t *stats);

/**
 * Lock statistics for safe access (must call stats_unlock after)
 * Call before reading stats from TASK_C
 * 
 * @return  0 on success, -1 on error
 */
int stats_lock(void);

/**
 * Unlock statistics
 * Must call after each stats_lock()
 */
void stats_unlock(void);

/**
 * Update packet statistics (called by TASK_B after parsing each frame)
 * 
 * @param[in,out] stats      Statistics structure
 * @param[in]  parsed        Parsed frame data
 * @param[in]  frame_size    Raw frame size in bytes
 * @return                   0 on success
 */
int stats_update_packet(traffic_stats_t *stats, void *parsed, uint16_t frame_size);

/**
 * Update bandwidth statistics (call every BW_SAMPLE_INTERVAL_MS)
 * 
 * @param[in,out] bw        Bandwidth monitor
 * @param[in]     bytes     Bytes to add to current sample
 */
void stats_update_bandwidth(bandwidth_monitor_t *bw, uint32_t bytes);

/**
 * Calculate current bandwidth from sliding window
 * 
 * @param[in] bw  Bandwidth monitor
 * @return        Calculated bandwidth in Kbps (bits per second / 1000)
 */
uint32_t stats_calculate_bandwidth_kbps(bandwidth_monitor_t *bw);

/**
 * Get statistics snapshot (thread-safe copy)
 * Caller is responsible for allocating stats_out
 * 
 * @param[in,out] stats_out  Output statistics structure
 * @return                   0 on success
 */
int stats_get_snapshot(traffic_stats_t *stats_out);

/**
 * Format statistics as human-readable string
 * 
 * @param[in]  stats         Statistics to format
 * @param[out] buffer        Output buffer
 * @param[in]  buffer_len    Maximum buffer length
 * @return                   Number of characters written (or -1 on error)
 */
int stats_format_text(const traffic_stats_t *stats, char *buffer, uint32_t buffer_len);

/**
 * Format statistics as JSON string
 * 
 * @param[in]  stats         Statistics to format
 * @param[out] buffer        Output buffer
 * @param[in]  buffer_len    Maximum buffer length
 * @return                   Number of characters written
 */
int stats_format_json(const traffic_stats_t *stats, char *buffer, uint32_t buffer_len);

/**
 * Reset all statistics (called at init or diagnostic command)
 * 
 * @param[in,out] stats  Statistics to reset
 */
void stats_reset(traffic_stats_t *stats);

/**
 * Update top talkers table
 * Called periodically by TASK_B to maintain list of most active IPs
 * 
 * @param[in,out]  talkers     Top talkers table
 * @param[in]      src_ip      Source IP of current packet
 * @param[in]      pkt_size    Packet size in bytes
 */
void stats_update_top_talkers(top_talkers_t *talkers, uint32_t src_ip, uint16_t pkt_size);

/**
 * Report latency measurement (called by TASK_B)
 * Used to calculate average and max latency
 * 
 * @param[in,out] stats        Statistics structure
 * @param[in]     latency_us   Frame processing latency in microseconds
 */
void stats_record_latency(traffic_stats_t *stats, uint32_t latency_us);

/**
 * Report buffer overflow event
 * 
 * @param[in,out] stats  Statistics structure
 * @param[in]     count  Number of frames dropped
 */
void stats_record_dropped_frames(traffic_stats_t *stats, uint32_t count);

#endif // TRAFFIC_STATS_H
