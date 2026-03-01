#ifndef PACKET_STRUCTS_H
#define PACKET_STRUCTS_H

#include <stdint.h>
#include <stdbool.h>

/*
 * Ethernet/IP/TCP/UDP/ICMP Protocol Headers
 * Network byte order (Big Endian) - Critical for parsing raw frames
 */

/* ============================================================================
 * LAYER 2: Ethernet Frame
 * ============================================================================ */

typedef struct __attribute__((packed)) {
    uint8_t  dest_mac[6];       // Destination MAC address
    uint8_t  src_mac[6];        // Source MAC address
    uint16_t eth_type;          // EtherType (0x0800=IPv4, 0x86DD=IPv6, 0x0806=ARP)
} eth_header_t;

#define ETH_HEADER_SIZE         14
#define ETH_TYPE_IPV4           0x0800
#define ETH_TYPE_IPV6           0x86DD
#define ETH_TYPE_ARP            0x0806
#define ETH_MIN_PAYLOAD         46      // Minimum Ethernet payload (without FCS)
#define ETH_MAX_PAYLOAD         1500    // Maximum Ethernet payload (MTU)
#define ETH_FRAME_MAX           (ETH_HEADER_SIZE + ETH_MAX_PAYLOAD + 4) // +4 for FCS

/* ============================================================================
 * LAYER 3: IPv4 Header (20 bytes minimum, up to 60 with options)
 * ============================================================================ */

typedef struct __attribute__((packed)) {
    uint8_t  version_ihl;       // Version (4 bits) | IHL (4 bits)
    uint8_t  dscp_ecn;          // DSCP (6 bits) | ECN (2 bits)
    uint16_t total_length;      // Total length (header + payload) in bytes
    uint16_t identification;    // Packet ID
    uint16_t flags_fragment;    // Flags (3 bits) | Fragment offset (13 bits)
    uint8_t  ttl;               // Time To Live
    uint8_t  protocol;          // Protocol (6=TCP, 17=UDP, 1=ICMP, etc.)
    uint16_t header_checksum;   // Checksum
    uint32_t src_ip;            // Source IP address (network byte order)
    uint32_t dest_ip;           // Destination IP address
    // Options (if IHL > 5): 0-40 bytes
} ipv4_header_t;

#define IPV4_HEADER_MIN_SIZE    20
#define IPV4_VERSION(h)         ((h.version_ihl >> 4) & 0x0F)
#define IPV4_IHL(h)             ((h.version_ihl & 0x0F) * 4)  // Convert to bytes
#define IPV4_MORE_FRAG(flags)   ((flags >> 13) & 0x01)
#define IPV4_DONT_FRAG(flags)   ((flags >> 14) & 0x01)

// IPv4 Protocols (IANA)
#define IPPROTO_ICMP            1
#define IPPROTO_TCP             6
#define IPPROTO_UDP             17
#define IPPROTO_GRE             47
#define IPPROTO_IGMP            2

/* ============================================================================
 * LAYER 4: TCP Header (20 bytes minimum, up to 60 with options)
 * ============================================================================ */

typedef struct __attribute__((packed)) {
    uint16_t src_port;          // Source port
    uint16_t dest_port;         // Destination port
    uint32_t seq_num;           // Sequence number
    uint32_t ack_num;           // Acknowledgment number
    uint8_t  data_offset;       // Data offset (4 bits) | Reserved (3 bits) | NS flag (1 bit)
    uint8_t  flags;             // TCP flags (6 bits) + 2 reserved bits
    uint16_t window_size;       // Window size (for flow control)
    uint16_t checksum;          // Checksum
    uint16_t urgent_ptr;        // Urgent pointer (if URG flag set)
    // Options (if offset > 5): 0-40 bytes
} tcp_header_t;

#define TCP_HEADER_MIN_SIZE     20
#define TCP_DATA_OFFSET(h)      ((h.data_offset >> 4) * 4)  // Convert to bytes

// TCP Flags (bit positions)
#define TCP_FLAG_FIN            0x01    // Finish
#define TCP_FLAG_SYN            0x02    // Synchronize
#define TCP_FLAG_RST            0x04    // Reset
#define TCP_FLAG_PSH            0x08    // Push
#define TCP_FLAG_ACK            0x10    // Acknowledgment
#define TCP_FLAG_URG            0x20    // Urgent

// Well-known TCP Ports
#define TCP_PORT_HTTP           80
#define TCP_PORT_HTTPS          443
#define TCP_PORT_SSH            22
#define TCP_PORT_TELNET         23
#define TCP_PORT_SMTP           25
#define TCP_PORT_DNS            53
#define TCP_PORT_DHCP           67

/* ============================================================================
 * LAYER 4: UDP Header (8 bytes fixed size)
 * ============================================================================ */

typedef struct __attribute__((packed)) {
    uint16_t src_port;          // Source port
    uint16_t dest_port;         // Destination port
    uint16_t length;            // UDP length (header + payload)
    uint16_t checksum;          // Checksum (0 = no checksum)
} udp_header_t;

#define UDP_HEADER_SIZE         8
#define UDP_PORT_DNS            53
#define UDP_PORT_DHCP           67
#define UDP_PORT_NTP            123
#define UDP_PORT_SNMP           161

/* ============================================================================
 * LAYER 4: ICMP Header
 * ============================================================================ */

typedef struct __attribute__((packed)) {
    uint8_t  type;              // ICMP type (8=Echo request, 0=Echo reply, 3=Dest unreachable)
    uint8_t  code;              // ICMP code
    uint16_t checksum;          // Checksum
    uint16_t rest_of_header;    // Varies by type (ID, Sequence for Echo)
} icmp_header_t;

#define ICMP_HEADER_SIZE        8
#define ICMP_TYPE_ECHO_REPLY    0
#define ICMP_TYPE_ECHO_REQ      8
#define ICMP_TYPE_DEST_UNREACHABLE  3
#define ICMP_TYPE_TIME_EXCEEDED      11

/* ============================================================================
 * Parsed Packet Structure (Software representation)
 * ============================================================================ */

typedef struct {
    // Layer 2: Ethernet
    struct {
        uint8_t  dest_mac[6];
        uint8_t  src_mac[6];
        uint16_t eth_type;
    } l2_eth;
    
    // Layer 3: IPv4
    struct {
        uint32_t src;           // Source IP
        uint32_t dst;           // Destination IP
        uint8_t  protocol;      // Protocol number
        uint8_t  ttl;
        uint16_t id;            // Packet ID
        uint16_t flags_frag;    // Flags and fragment offset
        uint16_t total_len;
    } ipv4;
    
    // Layer 4: TCP
    struct {
        uint16_t src_port;
        uint16_t dst_port;
        uint32_t seq_num;
        uint32_t ack_num;
        uint8_t  flags;
        uint16_t window;
    } tcp;
    
    // Layer 4: UDP
    struct {
        uint16_t src_port;
        uint16_t dst_port;
        uint16_t length;
    } udp;
    
    // Layer 4: ICMP
    struct {
        uint8_t  type;
        uint8_t  code;
    } icmp;
    
    // Metadata
    struct {
        uint16_t total_frame_length;    // Including Ethernet header
        uint16_t payload_length;        // Payload data past L4 header
        uint8_t  is_fragmented;
        uint8_t  is_ipv4;
        uint8_t  has_tcp;
        uint8_t  has_udp;
        uint8_t  has_icmp;
        uint32_t capture_timestamp_ms;  // FreeRTOS tick count
    } metadata;
    
    // Raw pointers (for zero-copy access to payload)
    const uint8_t *raw_eth_header;
    const uint8_t *raw_ip_header;
    const uint8_t *raw_l4_header;
    const uint8_t *payload;
    
} parsed_frame_t;

/* ============================================================================
 * Utility Macros for Byte Order Conversion
 * ============================================================================ */

// Network byte order (Big Endian) conversion
#define NTOHS(x)        ((((x) & 0xFF) << 8) | (((x) >> 8) & 0xFF))
#define NTOHL(x)        ((((x) & 0xFF) << 24) | ((((x) >> 8) & 0xFF) << 16) | \
                         ((((x) >> 16) & 0xFF) << 8) | (((x) >> 24) & 0xFF))
#define HTONS(x)        NTOHS(x)
#define HTONL(x)        NTOHL(x)

// IP Address formatting (debug)
#define IP_ADDR_STR(ip) \
    (uint8_t)((ip) & 0xFF), \
    (uint8_t)(((ip) >> 8) & 0xFF), \
    (uint8_t)(((ip) >> 16) & 0xFF), \
    (uint8_t)(((ip) >> 24) & 0xFF)

#define MAC_ADDR_STR(mac) \
    (mac)[0], (mac)[1], (mac)[2], (mac)[3], (mac)[4], (mac)[5]

#endif // PACKET_STRUCTS_H
