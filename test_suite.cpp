#include "udp_gateway.hpp"
#include "udp_sender.hpp"
#include "udp_receiver.hpp"
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>
#include <arpa/inet.h>

using namespace hft::network;

// ============================================================================
// Test Utilities
// ============================================================================

#define TEST(name) \
    void test_##name(); \
    struct TestRegistrar_##name { \
        TestRegistrar_##name() { \
            std::cout << "Running test: " << #name << "... "; \
            test_##name(); \
            std::cout << "PASSED\n"; \
        } \
    } registrar_##name; \
    void test_##name()

// ============================================================================
// Unit Tests
// ============================================================================

TEST(crc32_basic) {
    CRC32 crc;
    
    std::string data = "Hello, World!";
    std::span<const uint8_t> span(
        reinterpret_cast<const uint8_t*>(data.data()), 
        data.size()
    );
    
    uint32_t checksum1 = crc.calculate(span);
    uint32_t checksum2 = crc.calculate(span);
    
    // Same data should produce same checksum
    assert(checksum1 == checksum2);
    
    // Different data should produce different checksum
    std::string different = "Hello, World?";
    std::span<const uint8_t> different_span(
        reinterpret_cast<const uint8_t*>(different.data()),
        different.size()
    );
    
    uint32_t checksum3 = crc.calculate(different_span);
    assert(checksum1 != checksum3);
}

TEST(circular_buffer_store_retrieve) {
    CircularSequencedBuffer buffer;
    
    // Store some packets
    for (uint64_t seq = 0; seq < 100; ++seq) {
        std::vector<uint8_t> data(100, static_cast<uint8_t>(seq & 0xFF));
        buffer.store(seq, std::span(data), std::chrono::nanoseconds(seq * 1000));
    }
    
    // Retrieve them
    for (uint64_t seq = 0; seq < 100; ++seq) {
        auto retrieved = buffer.retrieve(seq);
        assert(retrieved.has_value());
        assert(retrieved->size() == 100);
        assert((*retrieved)[0] == static_cast<uint8_t>(seq & 0xFF));
    }
    
    // Non-existent sequence
    auto missing = buffer.retrieve(10000);
    assert(!missing.has_value());
}

TEST(circular_buffer_wraparound) {
    CircularSequencedBuffer buffer;
    
    // Fill beyond ring buffer size to test wraparound
    for (uint64_t seq = 0; seq < RING_BUFFER_SIZE + 1000; ++seq) {
        std::vector<uint8_t> data(50, static_cast<uint8_t>(seq & 0xFF));
        buffer.store(seq, std::span(data), std::chrono::nanoseconds(seq));
    }
    
    // Old sequences should be overwritten
    auto old = buffer.retrieve(0);
    assert(!old.has_value() || old->size() != 50);
    
    // Recent sequences should still be available
    uint64_t recent_seq = RING_BUFFER_SIZE + 999;
    auto recent = buffer.retrieve(recent_seq);
    assert(recent.has_value());
    assert(recent->size() == 50);
}

TEST(gap_detector_perfect_sequence) {
    GapDetector detector;
    
    // Perfect sequence: 0, 1, 2, 3, ...
    for (uint64_t seq = 0; seq < 100; ++seq) {
        auto info = detector.process_sequence(seq);
        assert(!info.has_gap);
        assert(info.gaps.empty());
    }
    
    assert(detector.expected() == 100);
}

TEST(gap_detector_single_gap) {
    GapDetector detector;
    
    // Sequence: 0, 1, 2, 5 (gap at 3-4)
    detector.process_sequence(0);
    detector.process_sequence(1);
    detector.process_sequence(2);
    
    auto info = detector.process_sequence(5);
    
    assert(info.has_gap);
    assert(info.gaps.size() == 1);
    assert(info.gaps[0].first == 3);
    assert(info.gaps[0].second == 4);
    
    assert(detector.expected() == 6);
}

TEST(gap_detector_out_of_order) {
    GapDetector detector;
    
    // Sequence: 0, 1, 5, 2 (5 creates gap, 2 is late arrival)
    detector.process_sequence(0);
    detector.process_sequence(1);
    
    auto info1 = detector.process_sequence(5);
    assert(info1.has_gap);
    assert(info1.gaps[0].first == 2);
    assert(info1.gaps[0].second == 4);
    
    // Late arrival of 2 - no new gap
    auto info2 = detector.process_sequence(2);
    assert(!info2.has_gap);
}

TEST(packet_header_size_alignment) {
    // Verify header is properly aligned and sized
    assert(sizeof(PacketHeader) == 32);
    assert(alignof(PacketHeader) <= 8);
    
    PacketHeader hdr{};
    hdr.magic = PacketHeader::MAGIC;
    hdr.type = PacketType::DATA;
    hdr.version = PacketHeader::VERSION;
    hdr.payload_length = 100;
    hdr.sequence = 42;
    hdr.timestamp_ns = get_timestamp_ns();
    
    assert(hdr.magic == 0x48465444);
    assert(hdr.sequence == 42);
}

TEST(timestamp_monotonic) {
    uint64_t ts1 = get_timestamp_ns();
    std::this_thread::sleep_for(std::chrono::microseconds(10));
    uint64_t ts2 = get_timestamp_ns();
    
    assert(ts2 > ts1);
    assert((ts2 - ts1) >= 10000); // At least 10 microseconds
}

TEST(packet_type_enum) {
    assert(static_cast<uint8_t>(PacketType::DATA) == 0x01);
    assert(static_cast<uint8_t>(PacketType::HEARTBEAT) == 0x02);
    assert(static_cast<uint8_t>(PacketType::NACK) == 0x03);
}

// ============================================================================
// Integration Tests
// ============================================================================

TEST(sender_receiver_loopback) {
    // Create sender
    int send_sock = socket(AF_INET, SOCK_DGRAM, 0);
    assert(send_sock >= 0);
    
    sockaddr_in dest_addr{};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(54321);
    inet_pton(AF_INET, "127.0.0.1", &dest_addr.sin_addr);
    
    UDPSender sender(send_sock, dest_addr);
    
    // Create receiver
    int recv_sock = create_udp_socket(54321, false);
    assert(recv_sock >= 0);
    
    std::atomic<int> received_count{0};
    std::string received_data;
    
    UDPReceiver receiver(recv_sock);
    receiver.set_message_callback(
        [&](std::span<const uint8_t> payload, const PacketHeader&) {
            received_data.assign(
                reinterpret_cast<const char*>(payload.data()),
                payload.size()
            );
            received_count.fetch_add(1, std::memory_order_relaxed);
        }
    );
    
    receiver.start(false); // Use blocking mode for test
    
    // Send a message
    std::string test_msg = "Test message 123";
    std::span<const uint8_t> payload(
        reinterpret_cast<const uint8_t*>(test_msg.data()),
        test_msg.size()
    );
    
    bool sent = sender.send_message(payload);
    assert(sent);
    
    // Wait for receipt
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    assert(received_count.load() == 1);
    assert(received_data == test_msg);
    
    close(send_sock);
    close(recv_sock);
}

TEST(batch_send_receive) {
    // Setup
    int send_sock = socket(AF_INET, SOCK_DGRAM, 0);
    assert(send_sock >= 0);
    
    sockaddr_in dest_addr{};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(54322);
    inet_pton(AF_INET, "127.0.0.1", &dest_addr.sin_addr);
    
    UDPSender sender(send_sock, dest_addr);
    
    int recv_sock = create_udp_socket(54322, false);
    assert(recv_sock >= 0);
    
    std::atomic<int> received_count{0};
    
    UDPReceiver receiver(recv_sock);
    receiver.set_message_callback(
        [&](std::span<const uint8_t>, const PacketHeader&) {
            received_count.fetch_add(1, std::memory_order_relaxed);
        }
    );
    
    receiver.start(false);
    
    // Send batch
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<std::span<const uint8_t>> payloads;
    
    for (int i = 0; i < 10; ++i) {
        std::string msg = "Batch message " + std::to_string(i);
        buffers.emplace_back(msg.begin(), msg.end());
        payloads.emplace_back(buffers.back());
    }
    
    size_t sent = sender.send_batch(std::span(payloads));
    assert(sent == 10);
    
    // Wait for all messages
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    
    assert(received_count.load() == 10);
    
    close(send_sock);
    close(recv_sock);
}

TEST(retransmission_buffer_functionality) {
    CircularSequencedBuffer buffer;
    
    // Store packets
    for (uint64_t seq = 0; seq < 50; ++seq) {
        std::string data = "Packet " + std::to_string(seq);
        std::vector<uint8_t> vec(data.begin(), data.end());
        buffer.store(seq, std::span(vec), std::chrono::nanoseconds(seq * 1000));
    }
    
    // Retrieve for retransmission
    for (uint64_t seq = 0; seq < 50; ++seq) {
        auto packet = buffer.retrieve(seq);
        assert(packet.has_value());
        
        std::string reconstructed(
            reinterpret_cast<const char*>(packet->data()),
            packet->size()
        );
        
        assert(reconstructed == "Packet " + std::to_string(seq));
    }
}

// ============================================================================
// Performance Tests
// ============================================================================

TEST(checksum_performance) {
    CRC32 crc;
    
    // Create 1MB of data
    std::vector<uint8_t> large_data(1024 * 1024);
    for (size_t i = 0; i < large_data.size(); ++i) {
        large_data[i] = static_cast<uint8_t>(i & 0xFF);
    }
    
    auto start = std::chrono::high_resolution_clock::now();
    
    for (int i = 0; i < 1000; ++i) {
        crc.calculate(std::span(large_data));
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
        end - start
    ).count();
    
    // Should be reasonably fast (this is not a strict requirement)
    std::cout << "\nChecksum perf: " << duration << " µs for 1000 iterations\n";
}

TEST(sequence_processing_performance) {
    GapDetector detector;
    
    auto start = std::chrono::high_resolution_clock::now();
    
    for (uint64_t seq = 0; seq < 1000000; ++seq) {
        detector.process_sequence(seq);
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(
        end - start
    ).count();
    
    std::cout << "Sequence processing: " << duration 
              << " µs for 1M sequences ("
              << (1000000.0 / duration) << " M/sec)\n";
}

// ============================================================================
// Main Test Runner
// ============================================================================

int main() {
    std::cout << "\n=== Running UDP Gateway Test Suite ===\n\n";
    
    // Tests run automatically via static initialization
    
    std::cout << "\n=== All Tests Passed ===\n\n";
    
    return 0;
}
