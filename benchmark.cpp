#include "udp_gateway.hpp"
#include "udp_sender.hpp"
#include "udp_receiver.hpp"
#include <iostream>
#include <iomanip>
#include <vector>
#include <numeric>
#include <algorithm>
#include <arpa/inet.h>

using namespace hft::network;

// ============================================================================
// Latency Measurement
// ============================================================================

struct LatencyStats {
    std::vector<uint64_t> latencies_ns;
    
    void add(uint64_t latency_ns) {
        latencies_ns.push_back(latency_ns);
    }
    
    void print() const {
        if (latencies_ns.empty()) {
            std::cout << "No latency data\n";
            return;
        }
        
        auto sorted = latencies_ns;
        std::sort(sorted.begin(), sorted.end());
        
        uint64_t min = sorted.front();
        uint64_t max = sorted.back();
        uint64_t sum = std::accumulate(sorted.begin(), sorted.end(), 0ULL);
        double avg = sum / static_cast<double>(sorted.size());
        
        size_t p50_idx = sorted.size() * 50 / 100;
        size_t p95_idx = sorted.size() * 95 / 100;
        size_t p99_idx = sorted.size() * 99 / 100;
        size_t p999_idx = sorted.size() * 999 / 1000;
        
        uint64_t p50 = sorted[p50_idx];
        uint64_t p95 = sorted[p95_idx];
        uint64_t p99 = sorted[p99_idx];
        uint64_t p999 = sorted[p999_idx];
        
        std::cout << "\n=== Latency Statistics (microseconds) ===\n";
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "Min:    " << (min / 1000.0) << " µs\n";
        std::cout << "Avg:    " << (avg / 1000.0) << " µs\n";
        std::cout << "p50:    " << (p50 / 1000.0) << " µs\n";
        std::cout << "p95:    " << (p95 / 1000.0) << " µs\n";
        std::cout << "p99:    " << (p99 / 1000.0) << " µs\n";
        std::cout << "p99.9:  " << (p999 / 1000.0) << " µs\n";
        std::cout << "Max:    " << (max / 1000.0) << " µs\n";
        std::cout << "Count:  " << sorted.size() << "\n";
        std::cout << "========================================\n\n";
    }
};

// ============================================================================
// Throughput Benchmark
// ============================================================================

void benchmark_throughput() {
    std::cout << "\n=== Throughput Benchmark ===\n\n";
    
    // Create sender
    int send_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (send_sock < 0) {
        std::cerr << "Failed to create socket\n";
        return;
    }
    
    configure_socket_lowlatency(send_sock);
    set_socket_buffer_sizes(send_sock, 4 * 1024 * 1024, 4 * 1024 * 1024);
    
    sockaddr_in dest_addr{};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(55555);
    inet_pton(AF_INET, "127.0.0.1", &dest_addr.sin_addr);
    
    UDPSender sender(send_sock, dest_addr);
    
    // Create receiver
    int recv_sock = create_udp_socket(55555, false);
    if (recv_sock < 0) {
        std::cerr << "Failed to create receive socket\n";
        close(send_sock);
        return;
    }
    
    configure_socket_lowlatency(recv_sock);
    set_socket_buffer_sizes(recv_sock, 8 * 1024 * 1024, 4 * 1024 * 1024);
    
    std::atomic<uint64_t> received_count{0};
    
    UDPReceiver receiver(recv_sock);
    receiver.set_message_callback(
        [&](std::span<const uint8_t>, const PacketHeader&) {
            received_count.fetch_add(1, std::memory_order_relaxed);
        }
    );
    
    receiver.start(true); // Busy-poll mode
    
    // Warmup
    std::cout << "Warming up...\n";
    std::string warmup_msg = "Warmup message";
    std::span<const uint8_t> warmup_payload(
        reinterpret_cast<const uint8_t*>(warmup_msg.data()),
        warmup_msg.size()
    );
    
    for (int i = 0; i < 1000; ++i) {
        sender.send_message(warmup_payload);
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    
    // Actual benchmark
    std::cout << "Running throughput test...\n";
    
    const uint64_t num_messages = 100000;
    std::string test_msg = "Benchmark message with some payload data";
    std::span<const uint8_t> payload(
        reinterpret_cast<const uint8_t*>(test_msg.data()),
        test_msg.size()
    );
    
    auto start = std::chrono::high_resolution_clock::now();
    
    for (uint64_t i = 0; i < num_messages; ++i) {
        sender.send_message(payload);
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    
    // Wait for all messages to be received
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    
    uint64_t received = received_count.load();
    
    auto duration_us = std::chrono::duration_cast<std::chrono::microseconds>(
        end - start
    ).count();
    
    double duration_sec = duration_us / 1e6;
    double msg_per_sec = num_messages / duration_sec;
    double mbps = (num_messages * test_msg.size() * 8) / (duration_sec * 1e6);
    
    std::cout << "\nResults:\n";
    std::cout << "  Messages sent: " << num_messages << "\n";
    std::cout << "  Messages received: " << received << "\n";
    std::cout << "  Duration: " << duration_sec << " seconds\n";
    std::cout << "  Throughput: " << static_cast<uint64_t>(msg_per_sec) << " msg/sec\n";
    std::cout << "  Bandwidth: " << std::fixed << std::setprecision(2) 
              << mbps << " Mbps\n";
    std::cout << "  Loss rate: " << std::fixed << std::setprecision(2)
              << ((num_messages - received) * 100.0 / num_messages) << "%\n";
    
    close(send_sock);
    close(recv_sock);
}

// ============================================================================
// Latency Benchmark
// ============================================================================

void benchmark_latency() {
    std::cout << "\n=== Latency Benchmark ===\n\n";
    
    // Create sender
    int send_sock = socket(AF_INET, SOCK_DGRAM, 0);
    configure_socket_lowlatency(send_sock);
    
    sockaddr_in dest_addr{};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(55556);
    inet_pton(AF_INET, "127.0.0.1", &dest_addr.sin_addr);
    
    UDPSender sender(send_sock, dest_addr);
    
    // Create receiver
    int recv_sock = create_udp_socket(55556, false);
    configure_socket_lowlatency(recv_sock);
    
    LatencyStats stats;
    
    UDPReceiver receiver(recv_sock);
    receiver.set_message_callback(
        [&](std::span<const uint8_t>, const PacketHeader& header) {
            uint64_t now = get_timestamp_ns();
            uint64_t latency = now - header.timestamp_ns;
            stats.add(latency);
        }
    );
    
    receiver.start(true); // Busy-poll for minimum latency
    
    std::cout << "Measuring latency (10,000 samples)...\n";
    
    std::string msg = "Latency test message";
    std::span<const uint8_t> payload(
        reinterpret_cast<const uint8_t*>(msg.data()),
        msg.size()
    );
    
    for (int i = 0; i < 10000; ++i) {
        sender.send_message(payload);
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    
    stats.print();
    
    close(send_sock);
    close(recv_sock);
}

// ============================================================================
// Batch Performance Benchmark
// ============================================================================

void benchmark_batch_performance() {
    std::cout << "\n=== Batch Performance Benchmark ===\n\n";
    
    int send_sock = socket(AF_INET, SOCK_DGRAM, 0);
    configure_socket_lowlatency(send_sock);
    
    sockaddr_in dest_addr{};
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(55557);
    inet_pton(AF_INET, "127.0.0.1", &dest_addr.sin_addr);
    
    UDPSender sender(send_sock, dest_addr);
    
    // Prepare batch
    std::vector<std::vector<uint8_t>> buffers;
    std::vector<std::span<const uint8_t>> payloads;
    
    for (size_t i = 0; i < BATCH_SIZE; ++i) {
        std::string msg = "Batch message " + std::to_string(i);
        buffers.emplace_back(msg.begin(), msg.end());
        payloads.emplace_back(buffers.back());
    }
    
    const int num_batches = 10000;
    
    std::cout << "Sending " << num_batches << " batches of " 
              << BATCH_SIZE << " messages...\n";
    
    auto start = std::chrono::high_resolution_clock::now();
    
    for (int i = 0; i < num_batches; ++i) {
        sender.send_batch(std::span(payloads));
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    
    auto duration_us = std::chrono::duration_cast<std::chrono::microseconds>(
        end - start
    ).count();
    
    uint64_t total_messages = num_batches * BATCH_SIZE;
    double msg_per_sec = total_messages / (duration_us / 1e6);
    double us_per_batch = duration_us / static_cast<double>(num_batches);
    
    std::cout << "\nResults:\n";
    std::cout << "  Total messages: " << total_messages << "\n";
    std::cout << "  Throughput: " << static_cast<uint64_t>(msg_per_sec) << " msg/sec\n";
    std::cout << "  Time per batch: " << std::fixed << std::setprecision(2)
              << us_per_batch << " µs\n";
    
    close(send_sock);
}

// ============================================================================
// CRC32 Performance
// ============================================================================

void benchmark_crc32() {
    std::cout << "\n=== CRC32 Performance Benchmark ===\n\n";
    
    CRC32 crc;
    
    std::vector<size_t> sizes = {64, 256, 1024, 4096, 16384};
    
    for (size_t size : sizes) {
        std::vector<uint8_t> data(size);
        for (size_t i = 0; i < size; ++i) {
            data[i] = static_cast<uint8_t>(i & 0xFF);
        }
        
        const int iterations = 100000;
        
        auto start = std::chrono::high_resolution_clock::now();
        
        for (int i = 0; i < iterations; ++i) {
            volatile uint32_t checksum = crc.calculate(std::span(data));
            (void)checksum;
        }
        
        auto end = std::chrono::high_resolution_clock::now();
        
        auto duration_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            end - start
        ).count();
        
        double ns_per_op = duration_ns / static_cast<double>(iterations);
        double gbps = (size * 8.0 * 1e9) / (ns_per_op * 1e9);
        
        std::cout << "Size " << std::setw(6) << size << " bytes: "
                  << std::fixed << std::setprecision(1)
                  << std::setw(6) << ns_per_op << " ns/op, "
                  << std::setw(6) << gbps << " Gbps\n";
    }
}

// ============================================================================
// Gap Detection Performance
// ============================================================================

void benchmark_gap_detection() {
    std::cout << "\n=== Gap Detection Performance ===\n\n";
    
    GapDetector detector;
    
    const uint64_t num_sequences = 10000000;
    
    auto start = std::chrono::high_resolution_clock::now();
    
    for (uint64_t seq = 0; seq < num_sequences; ++seq) {
        detector.process_sequence(seq);
    }
    
    auto end = std::chrono::high_resolution_clock::now();
    
    auto duration_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
        end - start
    ).count();
    
    double ns_per_op = duration_ns / static_cast<double>(num_sequences);
    double mops = 1e9 / ns_per_op / 1e6;
    
    std::cout << "Processed " << num_sequences << " sequences\n";
    std::cout << "Time per sequence: " << std::fixed << std::setprecision(2)
              << ns_per_op << " ns\n";
    std::cout << "Throughput: " << mops << " M ops/sec\n";
}

// ============================================================================
// Main
// ============================================================================

int main(int argc, char* argv[]) {
    std::cout << "\n";
    std::cout << "╔════════════════════════════════════════════╗\n";
    std::cout << "║  Reliable UDP Gateway Benchmark Suite     ║\n";
    std::cout << "╚════════════════════════════════════════════╝\n";
    
    if (argc > 1) {
        std::string test = argv[1];
        
        if (test == "throughput") {
            benchmark_throughput();
        } else if (test == "latency") {
            benchmark_latency();
        } else if (test == "batch") {
            benchmark_batch_performance();
        } else if (test == "crc32") {
            benchmark_crc32();
        } else if (test == "gap") {
            benchmark_gap_detection();
        } else {
            std::cout << "Unknown test: " << test << "\n";
            std::cout << "Available: throughput, latency, batch, crc32, gap\n";
        }
    } else {
        // Run all benchmarks
        benchmark_crc32();
        benchmark_gap_detection();
        benchmark_batch_performance();
        benchmark_throughput();
        benchmark_latency();
    }
    
    std::cout << "\n=== Benchmark Complete ===\n\n";
    
    return 0;
}
