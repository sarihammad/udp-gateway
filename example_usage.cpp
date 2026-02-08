#include "udp_gateway.hpp"
#include "udp_sender.hpp"
#include "udp_receiver.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <csignal>
#include <atomic>
#include <arpa/inet.h>

using namespace hft::network;

// Global flag for graceful shutdown
std::atomic<bool> g_running{true};

void signal_handler(int signal) {
    if (signal == SIGINT || signal == SIGTERM) {
        std::cout << "\nShutdown signal received...\n";
        g_running.store(false, std::memory_order_release);
    }
}

// ============================================================================
// Market Data Sender Example (Simulating Exchange Feed)
// ============================================================================

class MarketDataSender {
public:
    MarketDataSender(const std::string& dest_ip, uint16_t dest_port) {
        // Create UDP socket
        sockfd_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (sockfd_ < 0) {
            std::cerr << "Failed to create socket\n";
            std::exit(1);
        }
        
        // Configure for low latency
        configure_socket_lowlatency(sockfd_);
        set_socket_buffer_sizes(sockfd_, 2 * 1024 * 1024, 2 * 1024 * 1024);
        
        // Setup destination
        dest_addr_.sin_family = AF_INET;
        dest_addr_.sin_port = htons(dest_port);
        inet_pton(AF_INET, dest_ip.c_str(), &dest_addr_.sin_addr);
        
        sender_ = std::make_unique<UDPSender>(sockfd_, dest_addr_);
    }
    
    ~MarketDataSender() {
        if (sockfd_ >= 0) {
            close(sockfd_);
        }
    }
    
    void start() {
        // Pin heartbeat thread to CPU 1
        sender_->start(1);
        
        std::cout << "Market data sender started\n";
    }
    
    void send_market_update(const std::string& symbol, double price, uint64_t volume) {
        // Simple market data format: SYMBOL,PRICE,VOLUME
        std::string msg = symbol + "," + 
                         std::to_string(price) + "," + 
                         std::to_string(volume);
        
        std::span<const uint8_t> payload(
            reinterpret_cast<const uint8_t*>(msg.data()), 
            msg.size()
        );
        
        sender_->send_message(payload);
    }
    
    // Batch send multiple updates
    void send_batch_updates(const std::vector<std::string>& messages) {
        std::vector<std::vector<uint8_t>> buffers;
        std::vector<std::span<const uint8_t>> payloads;
        
        for (const auto& msg : messages) {
            buffers.emplace_back(msg.begin(), msg.end());
            payloads.emplace_back(buffers.back());
        }
        
        sender_->send_batch(std::span(payloads));
    }
    
    void print_stats() const {
        sender_->get_stats().print();
    }
    
private:
    int sockfd_;
    sockaddr_in dest_addr_;
    std::unique_ptr<UDPSender> sender_;
};

// ============================================================================
// Market Data Receiver Example (Trading Application)
// ============================================================================

class MarketDataReceiver {
public:
    explicit MarketDataReceiver(uint16_t listen_port, uint16_t retrans_port) 
        : retrans_port_(retrans_port)
    {
        // Create and bind UDP socket
        sockfd_ = create_udp_socket(listen_port, true);
        if (sockfd_ < 0) {
            std::cerr << "Failed to create socket\n";
            std::exit(1);
        }
        
        configure_socket_lowlatency(sockfd_);
        set_socket_buffer_sizes(sockfd_, 4 * 1024 * 1024, 2 * 1024 * 1024);
        
        receiver_ = std::make_unique<UDPReceiver>(sockfd_);
        
        // Setup callbacks
        receiver_->set_message_callback(
            [this](std::span<const uint8_t> payload, const PacketHeader& header) {
                this->on_message(payload, header);
            }
        );
        
        receiver_->set_gap_callback(
            [this](uint64_t seq_start, uint64_t seq_end) {
                this->on_gap_detected(seq_start, seq_end);
            }
        );
    }
    
    ~MarketDataReceiver() {
        if (sockfd_ >= 0) {
            close(sockfd_);
        }
    }
    
    void start(bool busy_poll = true) {
        // Pin receiver thread to CPU 2
        receiver_->start(busy_poll, 2);
        
        std::cout << "Market data receiver started (busy_poll=" 
                  << (busy_poll ? "true" : "false") << ")\n";
    }
    
    void print_stats() const {
        receiver_->get_stats().print();
    }
    
private:
    void on_message(std::span<const uint8_t> payload, const PacketHeader& header) {
        // Parse market data: SYMBOL,PRICE,VOLUME
        std::string msg(reinterpret_cast<const char*>(payload.data()), 
                       payload.size());
        
        // Calculate latency
        uint64_t now_ns = get_timestamp_ns();
        uint64_t latency_ns = now_ns - header.timestamp_ns;
        
        // Track min/max latency
        if (latency_ns < min_latency_ns_) {
            min_latency_ns_ = latency_ns;
        }
        if (latency_ns > max_latency_ns_) {
            max_latency_ns_ = latency_ns;
        }
        
        total_latency_ns_ += latency_ns;
        message_count_++;
        
        // Print occasional updates
        if (message_count_ % 10000 == 0) {
            double avg_latency_us = (total_latency_ns_ / message_count_) / 1000.0;
            std::cout << "Processed " << message_count_ << " messages, "
                      << "Avg latency: " << std::fixed << std::setprecision(2) 
                      << avg_latency_us << " µs, "
                      << "Min: " << (min_latency_ns_ / 1000.0) << " µs, "
                      << "Max: " << (max_latency_ns_ / 1000.0) << " µs\n";
        }
    }
    
    void on_gap_detected(uint64_t seq_start, uint64_t seq_end) {
        std::cout << "GAP DETECTED: sequences " << seq_start 
                  << " to " << seq_end << " missing\n";
        
        // In a real system, we would:
        // 1. Send NACK to sender
        // 2. Or connect to retransmission server
        // 3. Request missing sequences
    }
    
    int sockfd_;
    uint16_t retrans_port_;
    std::unique_ptr<UDPReceiver> receiver_;
    
    // Latency tracking
    uint64_t min_latency_ns_ = UINT64_MAX;
    uint64_t max_latency_ns_ = 0;
    uint64_t total_latency_ns_ = 0;
    uint64_t message_count_ = 0;
};

// ============================================================================
// Example Usage: Simulated Market Data Feed
// ============================================================================

void run_sender_example() {
    std::cout << "=== Running Sender Example ===\n\n";
    
    MarketDataSender sender("127.0.0.1", 12345);
    sender.start();
    
    // Simulate market data updates
    std::vector<std::string> symbols = {"AAPL", "GOOGL", "MSFT", "AMZN", "TSLA"};
    
    uint64_t updates_sent = 0;
    auto start_time = std::chrono::steady_clock::now();
    
    while (g_running.load(std::memory_order_acquire)) {
        // Send updates for each symbol
        for (const auto& symbol : symbols) {
            double price = 100.0 + (rand() % 10000) / 100.0;
            uint64_t volume = 1000 + (rand() % 9000);
            
            sender.send_market_update(symbol, price, volume);
            updates_sent++;
        }
        
        // Print throughput every second
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - start_time
        ).count();
        
        if (elapsed > 0 && updates_sent % 10000 == 0) {
            double msg_per_sec = updates_sent / static_cast<double>(elapsed);
            std::cout << "Sent " << updates_sent << " messages, "
                      << "Rate: " << static_cast<uint64_t>(msg_per_sec) 
                      << " msg/sec\n";
        }
        
        // Throttle to avoid overwhelming receiver (remove in production)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    
    std::cout << "\nSender shutting down...\n";
    sender.print_stats();
}

void run_receiver_example(bool busy_poll) {
    std::cout << "=== Running Receiver Example ===\n\n";
    
    MarketDataReceiver receiver(12345, 12346);
    receiver.start(busy_poll);
    
    // Just wait for messages
    while (g_running.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    
    std::cout << "\nReceiver shutting down...\n";
    receiver.print_stats();
}

// ============================================================================
// Batch Sending Example
// ============================================================================

void run_batch_sender_example() {
    std::cout << "=== Running Batch Sender Example ===\n\n";
    
    MarketDataSender sender("127.0.0.1", 12345);
    sender.start();
    
    while (g_running.load(std::memory_order_acquire)) {
        // Prepare batch of updates
        std::vector<std::string> batch;
        batch.reserve(MAX_COALESCE_MSGS);
        
        for (size_t i = 0; i < MAX_COALESCE_MSGS; ++i) {
            std::string msg = "BATCH," + std::to_string(i) + ",1000";
            batch.push_back(msg);
        }
        
        // Send entire batch in one syscall
        sender.send_batch_updates(batch);
        
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    
    sender.print_stats();
}

// ============================================================================
// Main Entry Point
// ============================================================================

int main(int argc, char* argv[]) {
    // Install signal handler
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    if (argc < 2) {
        std::cout << "Usage:\n";
        std::cout << "  " << argv[0] << " sender        - Run as sender\n";
        std::cout << "  " << argv[0] << " receiver      - Run as receiver (blocking)\n";
        std::cout << "  " << argv[0] << " receiver_poll - Run as receiver (busy-poll)\n";
        std::cout << "  " << argv[0] << " batch         - Run batch sender\n";
        return 1;
    }
    
    std::string mode = argv[1];
    
    if (mode == "sender") {
        run_sender_example();
    } else if (mode == "receiver") {
        run_receiver_example(false);
    } else if (mode == "receiver_poll") {
        run_receiver_example(true);
    } else if (mode == "batch") {
        run_batch_sender_example();
    } else {
        std::cerr << "Unknown mode: " << mode << "\n";
        return 1;
    }
    
    return 0;
}
