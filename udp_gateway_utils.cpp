#include "udp_gateway.hpp"
#include <iostream>
#include <iomanip>
#include <cstring>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <linux/net_tstamp.h>

#ifdef __AVX2__
#include <immintrin.h>
#endif

namespace hft::network {

// ============================================================================
// CRC32 Implementation
// ============================================================================

CRC32::CRC32() {
    // Generate CRC32 lookup table (polynomial 0xEDB88320)
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (int j = 0; j < 8; ++j) {
            crc = (crc >> 1) ^ (-(crc & 1) & 0xEDB88320);
        }
        table_[i] = crc;
    }
}

uint32_t CRC32::calculate(std::span<const uint8_t> data) const {
    uint32_t crc = 0xFFFFFFFF;
    
    for (uint8_t byte : data) {
        crc = table_[(crc ^ byte) & 0xFF] ^ (crc >> 8);
    }
    
    return ~crc;
}

#ifdef __AVX2__
// SIMD-optimized checksum using AVX2
uint32_t calculate_checksum_simd(std::span<const uint8_t> data) {
    const size_t simd_width = 32; // 256-bit / 8
    size_t simd_count = data.size() / simd_width;
    size_t remainder = data.size() % simd_width;
    
    __m256i sum = _mm256_setzero_si256();
    
    // Process 32 bytes at a time
    for (size_t i = 0; i < simd_count; ++i) {
        __m256i chunk = _mm256_loadu_si256(
            reinterpret_cast<const __m256i*>(data.data() + i * simd_width)
        );
        
        // Extend to 16-bit to prevent overflow
        __m256i low = _mm256_cvtepu8_epi16(_mm256_extracti128_si256(chunk, 0));
        __m256i high = _mm256_cvtepu8_epi16(_mm256_extracti128_si256(chunk, 1));
        
        sum = _mm256_add_epi16(sum, low);
        sum = _mm256_add_epi16(sum, high);
    }
    
    // Horizontal sum
    alignas(32) uint16_t temp[16];
    _mm256_store_si256(reinterpret_cast<__m256i*>(temp), sum);
    
    uint32_t total = 0;
    for (int i = 0; i < 16; ++i) {
        total += temp[i];
    }
    
    // Add remainder bytes
    for (size_t i = simd_count * simd_width; i < data.size(); ++i) {
        total += data[i];
    }
    
    return total;
}
#endif

// ============================================================================
// Statistics Output
// ============================================================================

void GatewayStats::print() const {
    std::cout << "\n=== UDP Gateway Statistics ===\n";
    std::cout << "Packets Sent:        " << packets_sent.load() << "\n";
    std::cout << "Packets Received:    " << packets_received.load() << "\n";
    std::cout << "Bytes Sent:          " << bytes_sent.load() << " bytes\n";
    std::cout << "Bytes Received:      " << bytes_received.load() << " bytes\n";
    std::cout << "Gaps Detected:       " << gaps_detected.load() << "\n";
    std::cout << "Retransmit Requests: " << retransmit_requests.load() << "\n";
    std::cout << "Retransmits Sent:    " << retransmits_sent.load() << "\n";
    std::cout << "Heartbeats Sent:     " << heartbeats_sent.load() << "\n";
    std::cout << "Checksum Errors:     " << checksum_errors.load() << "\n";
    std::cout << "Invalid Packets:     " << invalid_packets.load() << "\n";
    std::cout << "==============================\n\n";
}

// ============================================================================
// CPU Affinity
// ============================================================================

bool set_thread_affinity(std::thread& t, int cpu_id) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(cpu_id, &cpuset);
    
    int result = pthread_setaffinity_np(t.native_handle(), 
                                        sizeof(cpu_set_t), 
                                        &cpuset);
    return result == 0;
}

bool set_current_thread_affinity(int cpu_id) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(cpu_id, &cpuset);
    
    int result = pthread_setaffinity_np(pthread_self(), 
                                        sizeof(cpu_set_t), 
                                        &cpuset);
    return result == 0;
}

// ============================================================================
// Socket Configuration
// ============================================================================

int create_udp_socket(uint16_t port, bool enable_timestamp) {
    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        return -1;
    }
    
    // Enable address reuse
    int opt = 1;
    if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        close(sockfd);
        return -1;
    }
    
    // Enable port reuse (for multicast)
    if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt)) < 0) {
        close(sockfd);
        return -1;
    }
    
    // Enable hardware timestamping if requested
    if (enable_timestamp) {
        int flags = SOF_TIMESTAMPING_RX_HARDWARE | 
                   SOF_TIMESTAMPING_TX_HARDWARE |
                   SOF_TIMESTAMPING_RAW_HARDWARE;
        
        setsockopt(sockfd, SOL_SOCKET, SO_TIMESTAMPING, &flags, sizeof(flags));
        // Non-fatal if this fails
    }
    
    // Bind to port
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    
    if (bind(sockfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(sockfd);
        return -1;
    }
    
    return sockfd;
}

bool configure_socket_lowlatency(int sockfd) {
    // Set non-blocking mode
    int flags = fcntl(sockfd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    
    if (fcntl(sockfd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return false;
    }
    
    // Disable Nagle's algorithm (for TCP) - not applicable to UDP but shown for completeness
    // int nodelay = 1;
    // setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    
    // Set IP_TOS for low latency
    int tos = IPTOS_LOWDELAY;
    if (setsockopt(sockfd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos)) < 0) {
        return false;
    }
    
    // Set high priority
    int priority = 6; // 0-7, higher is better
    setsockopt(sockfd, SOL_SOCKET, SO_PRIORITY, &priority, sizeof(priority));
    
    return true;
}

bool set_socket_buffer_sizes(int sockfd, size_t rcv_size, size_t snd_size) {
    // Set receive buffer size
    int rcv_buf = static_cast<int>(rcv_size);
    if (setsockopt(sockfd, SOL_SOCKET, SO_RCVBUF, &rcv_buf, sizeof(rcv_buf)) < 0) {
        return false;
    }
    
    // Set send buffer size
    int snd_buf = static_cast<int>(snd_size);
    if (setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, &snd_buf, sizeof(snd_buf)) < 0) {
        return false;
    }
    
    return true;
}

} // namespace hft::network
