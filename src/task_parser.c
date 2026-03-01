/*
 * task_parser.c - TASK_B: Protocol Parsing and Analysis
 * 
 * Medium-priority task that:
 * - Reads frames from circular buffer
 * - Parses L2/L3/L4 headers
 * - Applies filters
 * - Detects anomalies
 * - Updates statistics
 * 
 * Priority: 4
 * Stack: 4096 bytes
 */

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <esp_log.h>

#include "../include/packet_structs.h"
#include "../include/circular_buffer.h"
#include "../include/rtos_config.h"
#include "../include/traffic_stats.h"

static const char *TAG = "TASK_PARSER";

// External references
extern rtos_context_t g_rtos;
extern circular_buffer_t g_packet_buffer;

/* ============================================================================
 * Protocol Parsing Functions
 * ============================================================================ */

/**
 * Parse Ethernet (L2) header from raw packet data
 * 
 * @param[in]  data      Raw packet data
 * @param[in]  len       Total packet length
 * @param[out] frame     Parsed frame structure
 * @return                0 on success, -1 on error
 */
static int parse_ethernet(const uint8_t *data, uint16_t len, parsed_frame_t *frame)
{
    if (len < ETH_HEADER_SIZE) {
        return -1;  // Packet too small
    }
    
    eth_header_t *eth = (eth_header_t *)data;
    
    // Extract ethernet header fields
    memcpy(frame->l2_eth.dest_mac, eth->dest_mac, 6);
    memcpy(frame->l2_eth.src_mac, eth->src_mac, 6);
    frame->l2_eth.eth_type = NTOHS(eth->eth_type);
    
    frame->raw_eth_header = data;
    frame->metadata.total_frame_length = len;
    
    return 0;
}

/**
 * Parse IPv4 (L3) header
 * 
 * @param[in]  data      Raw packet data (pointing to IP header)
 * @param[in]  len       Remaining length from IP header
 * @param[out] frame     Parsed frame structure
 * @return                0 on success, -1 on error
 */
static int parse_ipv4(const uint8_t *data, uint16_t len, parsed_frame_t *frame)
{
    if (len < IPV4_HEADER_MIN_SIZE) {
        return -1;  // Packet too small
    }
    
    ipv4_header_t *ip = (ipv4_header_t *)data;
    
    // Validate version
    uint8_t version = IPV4_VERSION(*ip);
    if (version != 4) {
        return -1;  // Not IPv4
    }
    
    // Get IHL and validate header size
    uint16_t ihl_bytes = IPV4_IHL(*ip);
    if (ihl_bytes < IPV4_HEADER_MIN_SIZE || ihl_bytes > len) {
        return -1;  // Invalid header length
    }
    
    // Extract fields
    frame->ipv4.src = NTOHL(ip->src_ip);
    frame->ipv4.dst = NTOHL(ip->dest_ip);
    frame->ipv4.protocol = ip->protocol;
    frame->ipv4.ttl = ip->ttl;
    frame->ipv4.id = NTOHS(ip->identification);
    frame->ipv4.flags_frag = NTOHS(ip->flags_fragment);
    frame->ipv4.total_len = NTOHS(ip->total_length);
    
    frame->metadata.is_ipv4 = 1;
    frame->metadata.is_fragmented = IPV4_MORE_FRAG(frame->ipv4.flags_frag) ? 1 : 0;
    frame->raw_ip_header = data;
    
    // Calculate payload start and length
    uint16_t ip_payload_len = frame->ipv4.total_len - ihl_bytes;
    frame->metadata.payload_length = ip_payload_len;
    
    return 0;
}

/**
 * Parse TCP (L4) header
 * 
 * @param[in]  data      Raw packet data (pointing to TCP header)
 * @param[in]  len       Remaining length from TCP header
 * @param[out] frame     Parsed frame structure
 * @return                0 on success, -1 on error
 */
static int parse_tcp(const uint8_t *data, uint16_t len, parsed_frame_t *frame)
{
    if (len < TCP_HEADER_MIN_SIZE) {
        return -1;
    }
    
    tcp_header_t *tcp = (tcp_header_t *)data;
    
    // Extract fields
    frame->tcp.src_port = NTOHS(tcp->src_port);
    frame->tcp.dst_port = NTOHS(tcp->dest_port);
    frame->tcp.seq_num = NTOHL(tcp->seq_num);
    frame->tcp.ack_num = NTOHL(tcp->ack_num);
    frame->tcp.flags = tcp->flags;
    frame->tcp.window = NTOHS(tcp->window_size);
    
    uint16_t tcp_data_offset = TCP_DATA_OFFSET(*tcp);
    if (tcp_data_offset < TCP_HEADER_MIN_SIZE || tcp_data_offset > len) {
        return -1;  // Invalid offset
    }
    
    frame->metadata.has_tcp = 1;
    frame->raw_l4_header = data;
    frame->payload = data + tcp_data_offset;
    frame->metadata.payload_length = len - tcp_data_offset;
    
    return 0;
}

/**
 * Parse UDP (L4) header
 */
static int parse_udp(const uint8_t *data, uint16_t len, parsed_frame_t *frame)
{
    if (len < UDP_HEADER_SIZE) {
        return -1;
    }
    
    udp_header_t *udp = (udp_header_t *)data;
    
    frame->udp.src_port = NTOHS(udp->src_port);
    frame->udp.dst_port = NTOHS(udp->dest_port);
    frame->udp.length = NTOHS(udp->length);
    
    if (frame->udp.length < UDP_HEADER_SIZE || frame->udp.length > len) {
        return -1;  // Invalid length
    }
    
    frame->metadata.has_udp = 1;
    frame->raw_l4_header = data;
    frame->payload = data + UDP_HEADER_SIZE;
    frame->metadata.payload_length = frame->udp.length - UDP_HEADER_SIZE;
    
    return 0;
}

/**
 * Parse ICMP (L4) header
 */
static int parse_icmp(const uint8_t *data, uint16_t len, parsed_frame_t *frame)
{
    if (len < ICMP_HEADER_SIZE) {
        return -1;
    }
    
    icmp_header_t *icmp = (icmp_header_t *)data;
    
    frame->icmp.type = icmp->type;
    frame->icmp.code = icmp->code;
    
    frame->metadata.has_icmp = 1;
    frame->raw_l4_header = data;
    frame->payload = data + ICMP_HEADER_SIZE;
    frame->metadata.payload_length = len - ICMP_HEADER_SIZE;
    
    return 0;
}

/**
 * Main parsing function: Parse complete frame
 */
static int parse_frame(const uint8_t *raw_data, uint16_t len, parsed_frame_t *frame)
{
    if (!raw_data || len < ETH_HEADER_SIZE) {
        return -1;
    }
    
    // Initialize
    memset(frame, 0, sizeof(parsed_frame_t));
    frame->metadata.total_frame_length = len;
    
    // --- Parse Ethernet (L2) ---
    if (parse_ethernet(raw_data, len, frame) != 0) {
        return -1;
    }
    
    uint16_t offset = ETH_HEADER_SIZE;
    const uint8_t *payload = raw_data + offset;
    uint16_t payload_len = len - offset;
    
    // --- Route by EtherType ---
    switch (frame->l2_eth.eth_type) {
        
        case ETH_TYPE_IPV4:
            // Parse IP header
            if (parse_ipv4(payload, payload_len, frame) != 0) {
                return -1;  // Invalid IP header
            }
            
            // Get IP header length
            ipv4_header_t *ip_hdr = (ipv4_header_t *)payload;
            uint16_t ihl_bytes = IPV4_IHL(*ip_hdr);
            
            // Parse L4 based on protocol
            const uint8_t *l4_data = payload + ihl_bytes;
            uint16_t l4_len = payload_len - ihl_bytes;
            
            if (l4_len > 0) {
                switch (frame->ipv4.protocol) {
                    case IPPROTO_TCP:
                        parse_tcp(l4_data, l4_len, frame);
                        break;
                    case IPPROTO_UDP:
                        parse_udp(l4_data, l4_len, frame);
                        break;
                    case IPPROTO_ICMP:
                        parse_icmp(l4_data, l4_len, frame);
                        break;
                    default:
                        // Unknown L4 protocol
                        frame->raw_l4_header = l4_data;
                        break;
                }
            }
            break;
            
        case ETH_TYPE_ARP:
            // ARP packet
            break;
            
        case ETH_TYPE_IPV6:
            // IPv6 - skip for now (future implementation)
            break;
            
        default:
            // Unknown EtherType
            break;
    }
    
    return 0;
}

/* ============================================================================
 * Anomaly Detection
 * ============================================================================ */

// SYN Flood Detection State
typedef struct {
    uint32_t syn_count;
    uint32_t window_start_ms;
} syn_detector_t;

static syn_detector_t syn_detector = {
    .syn_count = 0,
    .window_start_ms = 0
};

/**
 * Check for SYN Flood attack
 */
static void detect_syn_flood(parsed_frame_t *frame)
{
    if (!frame->metadata.has_tcp) {
        return;
    }
    
    uint32_t now_ms = xTaskGetTickCount();
    
    // Initialize window on first SYN
    if (syn_detector.window_start_ms == 0) {
        syn_detector.window_start_ms = now_ms;
    }
    
    // Check if SYN flag is set
    if (frame->tcp.flags & TCP_FLAG_SYN) {
        syn_detector.syn_count++;
        
        // Check window expiration
        uint32_t elapsed = now_ms - syn_detector.window_start_ms;
        if (elapsed >= 10000) {  // 10 second window
            
            // Evaluate threshold (1000 SYN packets per 10 seconds = 100 pps)
            if (syn_detector.syn_count > 1000) {
                ESP_LOGW(TAG, "[ANOMALY] SYN Flood detected: %u SYN packets in 10s",
                        syn_detector.syn_count);
            }
            
            // Reset window
            syn_detector.syn_count = 0;
            syn_detector.window_start_ms = now_ms;
        }
    }
}

/**
 * Check for Port Scan attack (multiple destination ports from same source)
 * Simplified heuristic: >20 different destination ports in <5 seconds
 */
static void detect_port_scan(parsed_frame_t *frame)
{
    if (!frame->metadata.has_tcp) {
        return;
    }
    
    // TODO: Implement port scan detection with hash table
    // For now, this is a placeholder
    
    static uint32_t last_src_ip = 0;
    static uint32_t port_count = 0;
    static uint32_t window_start_ms = 0;
    
    uint32_t now_ms = xTaskGetTickCount();
    
    if (frame->ipv4.src != last_src_ip) {
        // New source IP - reset counters
        last_src_ip = frame->ipv4.src;
        port_count = 1;
        window_start_ms = now_ms;
    } else {
        port_count++;
        
        uint32_t elapsed = now_ms - window_start_ms;
        if (elapsed >= 5000) {  // 5 second window
            if (port_count > 50) {
                ESP_LOGW(TAG, "[ANOMALY] Port scan detected from %ud.%ud.%ud.%ud",
                        IP_ADDR_STR(frame->ipv4.src));
            }
            // Reset
            port_count = 0;
            window_start_ms = now_ms;
        }
    }
}

/* ============================================================================
 * Main Parser Loop (TASK_B)
 * ============================================================================ */

void task_parser(void *pvParameters)
{
    ESP_LOGI(TAG, "Parser task started (Priority: %d, Stack: %d bytes)",
             uxTaskPriorityGet(NULL), TASK_PARSER_STACK);
    
    frame_descriptor_t frame_desc;
    parsed_frame_t parsed_frame;
    uint32_t frames_parsed = 0;
    uint32_t last_stats_ms = xTaskGetTickCount();
    
    vTaskDelay(pdMS_TO_TICKS(100));  // Wait for init
    
    while (!g_rtos.flag_shutdown) {
        
        // --- Read frame from circular buffer (blocking with timeout) ---
        if (circular_buffer_read(&g_packet_buffer, &frame_desc,
                                 pdMS_TO_TICKS(100)) != 0) {
            // No frame available within timeout - continue
            continue;
        }
        
        uint32_t parse_start_ms = xTaskGetTickCount();
        
        // --- Parse frame ---
        if (parse_frame(frame_desc.buffer, frame_desc.length, &parsed_frame) == 0) {
            
            // --- Apply filters (if enabled) ---
            if (g_rtos.flag_filter_enabled) {
                // TODO: Implement filter check
                // if (!filter_match(&parsed_frame)) {
                //     continue;  // Frame filtered out
                // }
            }
            
            // --- Anomaly detection ---
            if (parsed_frame.metadata.is_ipv4) {
                detect_syn_flood(&parsed_frame);
                detect_port_scan(&parsed_frame);
            }
            
            // --- Update statistics ---
            uint32_t parse_time_ms = xTaskGetTickCount() - parse_start_ms;
            if (parse_time_ms > PARSER_TIMEOUT_MS) {
                ESP_LOGW(TAG, "Parse latency exceeded: %u ms", parse_time_ms);
            }
            
            frames_parsed++;
            
        } else {
            // Malformed packet
            ESP_LOGD(TAG, "Malformed packet: length=%u", frame_desc.length);
        }
        
        // --- Periodic diagnostics ---
        uint32_t now_ms = xTaskGetTickCount();
        if ((now_ms - last_stats_ms) > 5000) {
            
            ESP_LOGI(TAG, "[PARSER STATS (5s)]");
            ESP_LOGI(TAG, "  Frames parsed: %u", frames_parsed);
            ESP_LOGI(TAG, "  Buffer utilization: %d%%",
                     circular_buffer_utilization(&g_packet_buffer));
            
            frames_parsed = 0;
            last_stats_ms = now_ms;
        }
    }
    
    ESP_LOGI(TAG, "Parser task shutting down...");
    vTaskDelete(NULL);
}

/* ============================================================================
 * Diagnostic Functions
 * ============================================================================ */

/**
 * Format a parsed frame for logging/debugging
 */
void parser_log_frame(parsed_frame_t *frame)
{
    printf("[PACKET] ");
    
    if (frame->metadata.is_ipv4) {
        printf("SRC=%u.%u.%u.%u ", IP_ADDR_STR(frame->ipv4.src));
        printf("DST=%u.%u.%u.%u ", IP_ADDR_STR(frame->ipv4.dst));
        
        if (frame->metadata.has_tcp) {
            printf("TCP src_port=%u dst_port=%u ", 
                   frame->tcp.src_port, frame->tcp.dst_port);
            printf("flags=");
            if (frame->tcp.flags & TCP_FLAG_SYN) printf("S");
            if (frame->tcp.flags & TCP_FLAG_ACK) printf("A");
            if (frame->tcp.flags & TCP_FLAG_FIN) printf("F");
            if (frame->tcp.flags & TCP_FLAG_RST) printf("R");
        } else if (frame->metadata.has_udp) {
            printf("UDP src_port=%u dst_port=%u ",
                   frame->udp.src_port, frame->udp.dst_port);
        }
    }
    
    printf("len=%u\n", frame->metadata.total_frame_length);
}
