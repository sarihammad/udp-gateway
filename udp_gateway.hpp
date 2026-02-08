#pragma once

#include <cstdint>
#include <cstring>
#include <atomic>
#include <array>
#include <span>
#include <string_view>
#include <chrono>
#include <optional>
#include <memory>
#include <vector>
#include <thread>
#include <sys/socket.h>
#include <netinet/in.h>

namespace hft::network {

// ============================================================================
// Configuration Constants
// ============================================================================

constexpr size_t MAX_PACKET_SIZE = 1500;        // MTU for Ethernet
constexpr size_t RING_BUFFER_SIZE = 65536;      // Must be power of 2
constexpr size_t BATCH_SIZE = 32;               // For sendmmsg/recvmmsg
constexpr uint64_t HEARTBEAT_INTERVAL_US = 100; // 100 microseconds
constexpr uint64_t MAX_COALESCE_US = 5;         // Max batching delay
constexpr size_t MAX_COALESCE_MSGS = 8;         // Max messages per batch

// ============================================================================
// Packet Header Format (Wire Protocol)
// ============================================================================

enum class PacketType : uint8_t {
    DATA = 0x01,
    HEARTBEAT = 0x02,
    NACK = 0x03,
    RETRANSMIT_REQUEST = 0x04,
    RETRANSMIT_RESPONSE = 0x05,
    ACK = 0x06
};

#pragma pack(push, 1)
struct PacketHeader {
    uint32_t magic;           // Protocol identifier: 0x48465444 ('HFTD')
    PacketType type;
    uint8_t version;          // Protocol version
    uint16_t payload_length;
    uint64_t sequence;        // Monotonic sequence number
    uint64_t timestamp_ns;    // Nanosecond timestamp
    uint32_t checksum;        // CRC32 or custom checksum
    uint8_t reserved[4];      // Future use / alignment
    
    static constexpr uint32_t MAGIC = 0x48465444;
    static constexpr uint8_t VERSION = 1;
};

struct NackHeader {
    uint64_t missing_seq_start;
    uint64_t missing_seq_end;   // Inclusive range
};

struct RetransmitRequest {
    uint64_t seq_start;
    uint64_t seq_end;
};
#pragma pack(pop)

static_assert(sizeof(PacketHeader) == 32, "PacketHeader must be 32 bytes");

// ============================================================================
// Circular Sequenced Buffer (Ring Buffer for Retransmission)
// ============================================================================

struct StoredPacket {
    std::array<uint8_t, MAX_PACKET_SIZE> data;
    size_t length;
    uint64_t sequence;
    std::chrono::nanoseconds timestamp;
    bool valid;
    
    StoredPacket() : length(0), sequence(0), valid(false) {}
};

class CircularSequencedBuffer {
public:
    CircularSequencedBuffer() {
        buffer_.resize(RING_BUFFER_SIZE);
        for (auto& pkt : buffer_) {
            pkt.valid = false;
        }
    }
    
    // Store a packet for potential retransmission
    void store(uint64_t seq, std::span<const uint8_t> data, 
               std::chrono::nanoseconds timestamp) {
        size_t idx = seq & (RING_BUFFER_SIZE - 1);
        auto& slot = buffer_[idx];
        
        slot.sequence = seq;
        slot.length = data.size();
        slot.timestamp = timestamp;
        std::memcpy(slot.data.data(), data.data(), data.size());
        
        // Memory fence to ensure all writes complete before marking valid
        std::atomic_thread_fence(std::memory_order_release);
        slot.valid = true;
    }
    
    // Retrieve a packet for retransmission
    std::optional<std::span<const uint8_t>> retrieve(uint64_t seq) {
        size_t idx = seq & (RING_BUFFER_SIZE - 1);
        const auto& slot = buffer_[idx];
        
        // Memory fence
        std::atomic_thread_fence(std::memory_order_acquire);
        
        if (slot.valid && slot.sequence == seq) {
            return std::span<const uint8_t>(slot.data.data(), slot.length);
        }
        return std::nullopt;
    }
    
    // Check if sequence is still available
    bool has_sequence(uint64_t seq) const {
        size_t idx = seq & (RING_BUFFER_SIZE - 1);
        const auto& slot = buffer_[idx];
        return slot.valid && slot.sequence == seq;
    }
    
private:
    std::vector<StoredPacket> buffer_;
};

// ============================================================================
// Gap Detector (Sequence Number Management)
// ============================================================================

class GapDetector {
public:
    GapDetector() : expected_seq_(0) {}
    
    struct GapInfo {
        std::vector<std::pair<uint64_t, uint64_t>> gaps; // (start, end) pairs
        bool has_gap;
    };
    
    // Check if incoming sequence creates a gap
    GapInfo process_sequence(uint64_t received_seq) {
        GapInfo info;
        info.has_gap = false;
        
        uint64_t expected = expected_seq_.load(std::memory_order_acquire);
        
        if (received_seq == expected) {
            // Perfect sequence, advance expected
            expected_seq_.fetch_add(1, std::memory_order_release);
        } else if (received_seq > expected) {
            // Gap detected!
            info.has_gap = true;
            info.gaps.emplace_back(expected, received_seq - 1);
            
            // Update expected to one past received
            expected_seq_.store(received_seq + 1, std::memory_order_release);
        } else {
            // Out-of-order or duplicate (received_seq < expected)
            // This could be a retransmission - no action needed
        }
        
        return info;
    }
    
    void reset(uint64_t initial_seq = 0) {
        expected_seq_.store(initial_seq, std::memory_order_release);
    }
    
    uint64_t expected() const {
        return expected_seq_.load(std::memory_order_acquire);
    }
    
private:
    std::atomic<uint64_t> expected_seq_;
};

// ============================================================================
// Statistics & Monitoring
// ============================================================================

struct GatewayStats {
    std::atomic<uint64_t> packets_sent{0};
    std::atomic<uint64_t> packets_received{0};
    std::atomic<uint64_t> bytes_sent{0};
    std::atomic<uint64_t> bytes_received{0};
    std::atomic<uint64_t> gaps_detected{0};
    std::atomic<uint64_t> retransmit_requests{0};
    std::atomic<uint64_t> retransmits_sent{0};
    std::atomic<uint64_t> heartbeats_sent{0};
    std::atomic<uint64_t> checksum_errors{0};
    std::atomic<uint64_t> invalid_packets{0};
    
    void print() const;
};

// ============================================================================
// Utility Functions
// ============================================================================

// CRC32 implementation using lookup table
class CRC32 {
public:
    CRC32();
    uint32_t calculate(std::span<const uint8_t> data) const;
    
private:
    std::array<uint32_t, 256> table_;
};

#ifdef __AVX2__
// SIMD-optimized checksum using AVX2
uint32_t calculate_checksum_simd(std::span<const uint8_t> data);
#endif

// Get high-resolution timestamp
inline uint64_t get_timestamp_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(
        steady_clock::now().time_since_epoch()
    ).count();
}

// CPU affinity setting
bool set_thread_affinity(std::thread& t, int cpu_id);
bool set_current_thread_affinity(int cpu_id);

// Socket configuration
int create_udp_socket(uint16_t port, bool enable_timestamp = true);
bool configure_socket_lowlatency(int sockfd);
bool set_socket_buffer_sizes(int sockfd, size_t rcv_size, size_t snd_size);

} // namespace hft::network
