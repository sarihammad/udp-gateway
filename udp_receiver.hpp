#pragma once

#include "udp_gateway.hpp"
#include <sys/socket.h>
#include <functional>

namespace hft::network {

// ============================================================================
// UDP Receiver with Busy-Polling and Gap Detection
// ============================================================================

class UDPReceiver {
public:
    using MessageCallback = std::function<void(std::span<const uint8_t> payload, 
                                              const PacketHeader& header)>;
    using GapCallback = std::function<void(uint64_t seq_start, uint64_t seq_end)>;
    
    explicit UDPReceiver(int sockfd)
        : sockfd_(sockfd)
        , running_(false)
        , busy_poll_(false)
        , stats_()
    {
        crc_ = std::make_unique<CRC32>();
    }
    
    ~UDPReceiver() {
        stop();
    }
    
    // Register callbacks
    void set_message_callback(MessageCallback callback) {
        message_callback_ = std::move(callback);
    }
    
    void set_gap_callback(GapCallback callback) {
        gap_callback_ = std::move(callback);
    }
    
    // Start receiving (busy-poll or epoll mode)
    void start(bool busy_poll = true, int cpu_affinity = -1) {
        busy_poll_ = busy_poll;
        running_.store(true, std::memory_order_release);
        
        receive_thread_ = std::thread([this]() {
            if (busy_poll_) {
                this->busy_poll_loop();
            } else {
                this->blocking_recv_loop();
            }
        });
        
        if (cpu_affinity >= 0) {
            set_thread_affinity(receive_thread_, cpu_affinity);
        }
    }
    
    void stop() {
        running_.store(false, std::memory_order_release);
        
        if (receive_thread_.joinable()) {
            receive_thread_.join();
        }
    }
    
    const GatewayStats& get_stats() const {
        return stats_;
    }
    
    const GapDetector& get_gap_detector() const {
        return gap_detector_;
    }
    
private:
    // Busy-polling loop for ultra-low latency
    void busy_poll_loop() {
        std::array<uint8_t, MAX_PACKET_SIZE> buffer;
        sockaddr_in src_addr{};
        socklen_t addr_len = sizeof(src_addr);
        
        while (running_.load(std::memory_order_acquire)) {
            // Tight loop - no sleeping, no context switches
            ssize_t received = recvfrom(sockfd_, buffer.data(), buffer.size(),
                                       MSG_DONTWAIT, // Non-blocking
                                       reinterpret_cast<sockaddr*>(&src_addr),
                                       &addr_len);
            
            if (received > 0) {
                process_packet(std::span(buffer.data(), received));
            }
            // No sleep - keep polling
        }
    }
    
    // Blocking receive loop (uses kernel wakeup)
    void blocking_recv_loop() {
        std::array<uint8_t, MAX_PACKET_SIZE> buffer;
        sockaddr_in src_addr{};
        socklen_t addr_len = sizeof(src_addr);
        
        while (running_.load(std::memory_order_acquire)) {
            ssize_t received = recvfrom(sockfd_, buffer.data(), buffer.size(), 0,
                                       reinterpret_cast<sockaddr*>(&src_addr),
                                       &addr_len);
            
            if (received > 0) {
                process_packet(std::span(buffer.data(), received));
            }
        }
    }
    
    // Batched receive using recvmmsg
    void batched_recv_loop() {
        std::array<mmsghdr, BATCH_SIZE> messages{};
        std::array<iovec, BATCH_SIZE> iovecs{};
        std::array<std::array<uint8_t, MAX_PACKET_SIZE>, BATCH_SIZE> buffers;
        std::array<sockaddr_in, BATCH_SIZE> addrs{};
        
        // Setup structures
        for (size_t i = 0; i < BATCH_SIZE; ++i) {
            iovecs[i].iov_base = buffers[i].data();
            iovecs[i].iov_len = buffers[i].size();
            
            messages[i].msg_hdr.msg_iov = &iovecs[i];
            messages[i].msg_hdr.msg_iovlen = 1;
            messages[i].msg_hdr.msg_name = &addrs[i];
            messages[i].msg_hdr.msg_namelen = sizeof(sockaddr_in);
        }
        
        while (running_.load(std::memory_order_acquire)) {
            int received = recvmmsg(sockfd_, messages.data(), BATCH_SIZE, 
                                   MSG_WAITFORONE, nullptr);
            
            if (received > 0) {
                for (int i = 0; i < received; ++i) {
                    size_t msg_len = messages[i].msg_len;
                    process_packet(std::span(buffers[i].data(), msg_len));
                }
            }
        }
    }
    
    void process_packet(std::span<const uint8_t> data) {
        stats_.packets_received.fetch_add(1, std::memory_order_relaxed);
        stats_.bytes_received.fetch_add(data.size(), std::memory_order_relaxed);
        
        // Validate minimum size
        if (data.size() < sizeof(PacketHeader)) {
            stats_.invalid_packets.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        
        // Parse header
        const auto* header = reinterpret_cast<const PacketHeader*>(data.data());
        
        // Validate magic number
        if (header->magic != PacketHeader::MAGIC) {
            stats_.invalid_packets.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        
        // Validate version
        if (header->version != PacketHeader::VERSION) {
            stats_.invalid_packets.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        
        // Validate length
        size_t expected_size = sizeof(PacketHeader) + header->payload_length;
        if (data.size() != expected_size) {
            stats_.invalid_packets.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        
        // Validate checksum
        uint32_t stored_checksum = header->checksum;
        
        // Zero out checksum field for verification
        std::vector<uint8_t> data_copy(data.begin(), data.end());
        auto* mutable_header = reinterpret_cast<PacketHeader*>(data_copy.data());
        mutable_header->checksum = 0;
        
        uint32_t calculated_checksum = crc_->calculate(std::span(data_copy));
        
        if (calculated_checksum != stored_checksum) {
            stats_.checksum_errors.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        
        // Process based on packet type
        switch (header->type) {
            case PacketType::DATA:
                process_data_packet(data, *header);
                break;
                
            case PacketType::HEARTBEAT:
                // Heartbeat received - connection alive
                break;
                
            case PacketType::NACK:
                process_nack(data);
                break;
                
            case PacketType::RETRANSMIT_REQUEST:
                // Handle in retransmission server
                break;
                
            default:
                stats_.invalid_packets.fetch_add(1, std::memory_order_relaxed);
                break;
        }
    }
    
    void process_data_packet(std::span<const uint8_t> data, 
                            const PacketHeader& header) {
        // Extract payload
        std::span<const uint8_t> payload(
            data.data() + sizeof(PacketHeader),
            header.payload_length
        );
        
        // Check for sequence gaps
        auto gap_info = gap_detector_.process_sequence(header.sequence);
        
        if (gap_info.has_gap) {
            stats_.gaps_detected.fetch_add(gap_info.gaps.size(), 
                                          std::memory_order_relaxed);
            
            // Invoke gap callback for each gap range
            if (gap_callback_) {
                for (const auto& [start, end] : gap_info.gaps) {
                    gap_callback_(start, end);
                }
            }
        }
        
        // Deliver to application
        if (message_callback_) {
            message_callback_(payload, header);
        }
    }
    
    void process_nack(std::span<const uint8_t> data) {
        if (data.size() < sizeof(PacketHeader) + sizeof(NackHeader)) {
            return;
        }
        
        const auto* nack = reinterpret_cast<const NackHeader*>(
            data.data() + sizeof(PacketHeader)
        );
        
        // NACK received - we might need to retransmit
        // (This would be handled by the sender side)
    }
    
    int sockfd_;
    std::atomic<bool> running_;
    bool busy_poll_;
    
    std::thread receive_thread_;
    
    MessageCallback message_callback_;
    GapCallback gap_callback_;
    
    GapDetector gap_detector_;
    std::unique_ptr<CRC32> crc_;
    
    GatewayStats stats_;
};

// ============================================================================
// Retransmission Server (Side-channel for gap fills)
// ============================================================================

class RetransmissionServer {
public:
    RetransmissionServer(int tcp_port, CircularSequencedBuffer& buffer)
        : port_(tcp_port)
        , buffer_(buffer)
        , running_(false)
    {}
    
    ~RetransmissionServer() {
        stop();
    }
    
    bool start() {
        listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            return false;
        }
        
        // Set socket options
        int opt = 1;
        setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(port_);
        
        if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            close(listen_fd_);
            return false;
        }
        
        if (listen(listen_fd_, 10) < 0) {
            close(listen_fd_);
            return false;
        }
        
        running_.store(true, std::memory_order_release);
        
        accept_thread_ = std::thread([this]() {
            this->accept_loop();
        });
        
        return true;
    }
    
    void stop() {
        running_.store(false, std::memory_order_release);
        
        if (listen_fd_ >= 0) {
            close(listen_fd_);
            listen_fd_ = -1;
        }
        
        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
    }
    
private:
    void accept_loop() {
        while (running_.load(std::memory_order_acquire)) {
            sockaddr_in client_addr{};
            socklen_t addr_len = sizeof(client_addr);
            
            int client_fd = accept(listen_fd_, 
                                  reinterpret_cast<sockaddr*>(&client_addr),
                                  &addr_len);
            
            if (client_fd >= 0) {
                // Handle client in separate thread
                std::thread([this, client_fd]() {
                    this->handle_client(client_fd);
                }).detach();
            }
        }
    }
    
    void handle_client(int client_fd) {
        RetransmitRequest req;
        
        while (running_.load(std::memory_order_acquire)) {
            ssize_t received = recv(client_fd, &req, sizeof(req), 0);
            
            if (received != sizeof(req)) {
                break;
            }
            
            // Serve the requested sequences
            for (uint64_t seq = req.seq_start; seq <= req.seq_end; ++seq) {
                auto packet = buffer_.retrieve(seq);
                
                if (packet) {
                    send(client_fd, packet->data(), packet->size(), 0);
                } else {
                    // Send error indicator or skip
                    break;
                }
            }
        }
        
        close(client_fd);
    }
    
    int port_;
    int listen_fd_ = -1;
    CircularSequencedBuffer& buffer_;
    
    std::atomic<bool> running_;
    std::thread accept_thread_;
};

} // namespace hft::network
