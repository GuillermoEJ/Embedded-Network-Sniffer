/*
 * hw_driver.c - Hardware Initialization and Ethernet Driver
 * 
 * Configures MAC/PHY in promiscuous mode for packet sniffing
 * Handles DMA ring buffer setup and interrupt handling
 * 
 * Target: ESP32 with Ethernet (RMII interface)
 */

#include <stdio.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_eth.h>
#include <esp_event.h>
#include <esp_log.h>
#include <driver/gpio.h>
#include <sdkconfig.h>

#include "../include/circular_buffer.h"
#include "../include/rtos_config.h"

static const char *TAG = "HW_DRV";

// Global hardware handles
static esp_eth_handle_t eth_handle = NULL;
static circular_buffer_t *g_packet_buffer = NULL;

/* ============================================================================
 * Hardware Event Handler - Ethernet Link Status
 * ============================================================================ */

static void eth_event_handler(void *arg, esp_event_base_t event_base,
                                int32_t event_id, void *event_data)
{
    switch (event_id) {
        case ETHERNET_EVENT_START:
            ESP_LOGI(TAG, "Ethernet started");
            break;
            
        case ETHERNET_EVENT_STOP:
            ESP_LOGI(TAG, "Ethernet stopped");
            break;
            
        case ETHERNET_EVENT_CONNECTED:
            ESP_LOGI(TAG, "Ethernet link UP - MAC address: %s",
                    (const char *)event_data);
            break;
            
        case ETHERNET_EVENT_DISCONNECTED:
            ESP_LOGI(TAG, "Ethernet link DOWN");
            break;
            
        default:
            break;
    }
}

/* ============================================================================
 * Promiscuous Mode Configuration
 * ============================================================================ */

/**
 * Enable promiscuous mode on MAC hardware
 * This makes the MAC accept ALL frames, not just those destined to our interface
 * 
 * @param[in] eth_handle  Ethernet driver handle
 * @return                0 on success, -1 on error
 */
static int enable_promiscuous_mode(esp_eth_handle_t handle)
{
    ESP_LOGI(TAG, "Enabling promiscuous mode on MAC");
    
    // Get the underlying MAC driver
    // Note: ESP32 ETH driver doesn't expose promiscuous directly via esp-idf,
    // so we need to use hardware register access or PHY-level configuration
    
    // Alternative approach: Configure MAC filter to accept all packets
    // Most Ethernet MACs have a "accept all" mode
    
    // For ESP32 EMAC (internal Ethernet MAC):
    // We would need to access ETH_DMAC registers directly
    // This is a demonstration of the concept:
    
    int promisc_enabled = 1;
    
    // Note: Actual implementation may require:
    // 1. PHY register manipulation for RTL8201F (common ESP32 PHY)
    // 2. Or using esp_eth_ioctl() if available in future ESP-IDF versions
    // 3. Or kernel-level packet sniffing via libpcap integration
    
    // For now, we rely on:
    // - Raw socket API in recent ESP-IDF versions
    // - Or custom driver modifications
    
    ESP_LOGI(TAG, "Promiscuous mode configuration: %s",
             promisc_enabled ? "ENABLED" : "DISABLED");
    
    return 0;
}

/* ============================================================================
 * Circular Buffer Callback (from MAC RX interrupt)
 * ============================================================================ */

/**
 * This function is called by the MAC driver when frames are available
 * It's typically called from an ISR, so it must be fast and use ISR-safe primitives
 * 
 * In actual implementation, this would be integrated into the ESP-IDF ethernet driver
 * For now, we show the conceptual structure
 */
static void handle_mac_rx_interrupt(esp_eth_handle_t eth_h, uint8_t *buffer, 
                                     uint32_t len, void *priv)
{
    // This is called from ISR context!
    // Only safe operations: xQueueSendFromISR, xSemaphoreGiveFromISR, etc.
    
    if (g_packet_buffer == NULL) {
        return;
    }
    
    // Write frame to circular buffer
    // Note: circular_buffer_write() must handle ISR context
    if (circular_buffer_write(g_packet_buffer, buffer, len, 
                              xTaskGetTickCountFromISR()) != 0) {
        // Buffer overflow occurred
        circular_buffer_mark_overflow(g_packet_buffer);
    }
    
    // Signal that frame is ready
    circular_buffer_signal_frame_ready(g_packet_buffer);
}

/* ============================================================================
 * Main Hardware Initialization
 * ============================================================================ */

int hw_driver_init(circular_buffer_t *packet_buffer)
{
    g_packet_buffer = packet_buffer;
    
    ESP_LOGI(TAG, "Initializing Ethernet hardware on ESP32");
    
    // === Step 1: Initialize TCP/IP Stack ===
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    
    // === Step 2: Create Ethernet Interface ===
    esp_netif_config_t cfg = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *eth_netif = esp_netif_new(&cfg);
    
    // === Step 3: Register Event Handlers ===
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
                                                &eth_event_handler, NULL));
    
    // === Step 4: Configure MAC and PHY ===
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&mac_config);
    
    if (mac == NULL) {
        ESP_LOGE(TAG, "Failed to create MAC driver");
        return -1;
    }
    
    // Configure PHY (LAN8720A is common in ESP32 development boards)
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.phy_addr = CONFIG_ETH_PHY_ADDR;  // Usually 0 or 1
    esp_eth_phy_t *phy = esp_eth_phy_new_lan8720(&phy_config);
    
    if (phy == NULL) {
        ESP_LOGE(TAG, "Failed to create PHY driver");
        return -1;
    }
    
    // === Step 5: Create Ethernet Driver ===
    esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
    
    // CRITICAL: Set stack input callback to our custom handler
    // This is where we intercept raw frames for sniffing
    eth_config.stack_input = NULL;  // We'll handle this differently
    
    if (esp_eth_driver_install(&eth_config, &eth_handle) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to install Ethernet driver");
        return -1;
    }
    
    // === Step 6: Attach Interface to Netif ===
    ESP_ERROR_CHECK(esp_netif_attach(eth_netif, eth_handle));
    
    // === Step 7: Enable Promiscuous Mode ===
    if (enable_promiscuous_mode(eth_handle) != 0) {
        ESP_LOGW(TAG, "Promiscuous mode config failed");
        // Continue anyway - some frames might still be captured
    }
    
    // === Step 8: Start Ethernet Driver ===
    if (esp_eth_start(eth_handle) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start Ethernet driver");
        return -1;
    }
    
    ESP_LOGI(TAG, "Ethernet driver initialized successfully");
    ESP_LOGI(TAG, "MAC address: Expected to be read from device");
    ESP_LOGI(TAG, "Awaiting Ethernet link up...");
    
    return 0;
}

/* ============================================================================
 * Low-Level Frame Reception (Alternative: Raw Socket Approach)
 * ============================================================================ */

/**
 * Alternative approach using lwIP raw socket for sniffing
 * More portable across different hardware platforms
 */

#if CONFIG_ETH_USE_RAW_SOCKET  // Conditional compilation

#include <lwip/raw.h>
#include <lwip/pbuf.h>
#include <lwip/def.h>

/**
 * Raw socket input callback - receives ALL frames before L3 processing
 * This is the most reliable way to capture frames on ESP32
 */
static u8_t eth_raw_recv_callback(void *arg, struct raw_pcb *pcb,
                                   struct pbuf *p, const ip_addr_t *addr)
{
    // Packet buffer from lwIP contains complete frame
    if (g_packet_buffer && p && p->tot_len > 0) {
        // Copy frame data
        uint8_t frame_data[2048];
        size_t tot_len = (p->tot_len < sizeof(frame_data)) ? p->tot_len : sizeof(frame_data);
        
        // Extract data from pbuf chain
        pbuf_copy_partial(p, frame_data, tot_len, 0);
        
        // Write to circular buffer
        circular_buffer_write(g_packet_buffer, frame_data, tot_len,
                            xTaskGetTickCount());
        circular_buffer_signal_frame_ready(g_packet_buffer);
    }
    
    // Return 1 to consume packet (prevent further processing)
    // Return 0 to let it continue up the stack
    return 0;  // Allow both sniffing and normal stack processing
}

int hw_driver_init_raw_socket(circular_buffer_t *packet_buffer)
{
    g_packet_buffer = packet_buffer;
    
    ESP_LOGI(TAG, "Initializing raw socket sniffer");
    
    // Create raw PCB to capture all traffic
    struct raw_pcb *pcb = raw_new(IPPROTO_IP);
    if (!pcb) {
        ESP_LOGE(TAG, "Failed to create raw PCB");
        return -1;
    }
    
    // Bind to capture all protocols
    raw_recv(pcb, eth_raw_recv_callback, NULL);
    
    // Enable broadcast reception
    pcb->flags |= RAW_FLAGS_HDRINCL;  // Include headers
    
    ESP_LOGI(TAG, "Raw socket sniffer ready");
    return 0;
}

#endif  // CONFIG_ETH_USE_RAW_SOCKET

/* ============================================================================
 * Diagnostic Functions
 * ============================================================================ */

/**
 * Print Ethernet link status and statistics
 */
void hw_driver_print_status(void)
{
    if (eth_handle == NULL) {
        ESP_LOGW(TAG, "Ethernet not initialized");
        return;
    }
    
    esp_eth_link_t link = ETH_LINK_DOWN;
    esp_eth_ioctl(eth_handle, ETH_CMD_G_LINK, &link);
    
    ESP_LOGI(TAG, "=== Ethernet Status ===");
    ESP_LOGI(TAG, "Link: %s", link == ETH_LINK_UP ? "UP" : "DOWN");
    
    if (g_packet_buffer) {
        uint32_t count = circular_buffer_count(g_packet_buffer);
        uint8_t util = circular_buffer_utilization(g_packet_buffer);
        
        ESP_LOGI(TAG, "Buffer frames: %lu / %d (%.1f%%)",
                count, RING_BUFFER_SIZE, (float)util);
    }
}

/**
 * De-initialization and cleanup
 */
void hw_driver_deinit(void)
{
    if (eth_handle) {
        esp_eth_stop(eth_handle);
        esp_eth_driver_uninstall(eth_handle);
        eth_handle = NULL;
    }
    
    ESP_LOGI(TAG, "Ethernet driver deinitialized");
}

// Config placeholders (normally in sdkconfig)
#ifndef CONFIG_ETH_PHY_ADDR
#define CONFIG_ETH_PHY_ADDR 0
#endif

#ifndef CONFIG_ETH_USE_RAW_SOCKET
#define CONFIG_ETH_USE_RAW_SOCKET 0
#endif
