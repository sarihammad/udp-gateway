#pragma once

#include "udp_gateway.hpp"
#include <sys/uio.h>
#include <sys/socket.h>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <functional>

namespace hft::network {

// ============================================================================
// UDP Sender with Batching and Coalescing
// ============================================================================

class UDPSender {
public:
    explicit UDPSender(int sockfd, const sockaddr_in& dest_addr)
        : sockfd_(sockfd)
        , dest_addr_(dest_addr)
        , next_sequence_(0)
        , running_(false)
        , stats_() 
    {
        crc_ = std::make_unique<CRC32>();
    }
    
    ~UDPSender() {
        stop();
    }
    
    // Start background heartbeat thread
    void start(int cpu_affinity = -1) {
        running_.store(true, std::memory_order_release);
        
        heartbeat_thread_ = std::thread([this]() {
            this->heartbeat_loop();
        });
        
        if (cpu_affinity >= 0) {
            set_thread_affinity(heartbeat_thread_, cpu_affinity);
        }
    }
    
    void stop() {
        running_.store(false, std::memory_order_release);
        if (heartbeat_thread_.joinable()) {
            heartbeat_thread_.join();
        }
    }
    
    // Send a single message (non-batched)
    bool send_message(std::span<const uint8_t> payload) {
        PacketHeader header = build_header(PacketType::DATA, payload.size());
        
        // Calculate checksum over header + payload
        std::vector<uint8_t> full_packet;
        full_packet.reserve(sizeof(PacketHeader) + payload.size());
        
        // Copy header (checksum is zero initially)
        full_packet.insert(full_packet.end(), 
                          reinterpret_cast<const uint8_t*>(&header),
                          reinterpret_cast<const uint8_t*>(&header) + sizeof(PacketHeader));
        
        // Copy payload
        full_packet.insert(full_packet.end(), payload.begin(), payload.end());
        
        // Calculate and update checksum
        auto* hdr = reinterpret_cast<PacketHeader*>(full_packet.data());
        hdr->checksum = crc_->calculate(std::span(full_packet));
        
        // Store in retransmission buffer
        retransmit_buffer_.store(header.sequence, std::span(full_packet),
                                std::chrono::nanoseconds(header.timestamp_ns));
        
        // Send the packet
        ssize_t sent = sendto(sockfd_, full_packet.data(), full_packet.size(), 0,
                             reinterpret_cast<const sockaddr*>(&dest_addr_),
                             sizeof(dest_addr_));
        
        if (sent > 0) {
            stats_.packets_sent.fetch_add(1, std::memory_order_relaxed);
            stats_.bytes_sent.fetch_add(sent, std::memory_order_relaxed);
            return true;
        }
        
        return false;
    }
    
    // Batched send using sendmmsg
    size_t send_batch(std::span<std::span<const uint8_t>> payloads) {
        if (payloads.empty() || payloads.size() > BATCH_SIZE) {
            return 0;
        }
        
        // Prepare mmsghdr structures
        std::array<mmsghdr, BATCH_SIZE> messages{};
        std::array<iovec, BATCH_SIZE> iovecs{};
        std::array<std::vector<uint8_t>, BATCH_SIZE> packets;
        
        size_t count = 0;
        for (const auto& payload : payloads) {
            PacketHeader header = build_header(PacketType::DATA, payload.size());
            
            // Build packet
            packets[count].reserve(sizeof(PacketHeader) + payload.size());
            packets[count].insert(packets[count].end(),
                                 reinterpret_cast<const uint8_t*>(&header),
                                 reinterpret_cast<const uint8_t*>(&header) + sizeof(PacketHeader));
            packets[count].insert(packets[count].end(), payload.begin(), payload.end());
            
            // Calculate checksum
            auto* hdr = reinterpret_cast<PacketHeader*>(packets[count].data());
            hdr->checksum = crc_->calculate(std::span(packets[count]));
            
            // Store for retransmission
            retransmit_buffer_.store(header.sequence, std::span(packets[count]),
                                    std::chrono::nanoseconds(header.timestamp_ns));
            
            // Setup iovec
            iovecs[count].iov_base = packets[count].data();
            iovecs[count].iov_len = packets[count].size();
            
            // Setup mmsghdr
            messages[count].msg_hdr.msg_iov = &iovecs[count];
            messages[count].msg_hdr.msg_iovlen = 1;
            messages[count].msg_hdr.msg_name = 
                const_cast<sockaddr*>(reinterpret_cast<const sockaddr*>(&dest_addr_));
            messages[count].msg_hdr.msg_namelen = sizeof(dest_addr_);
            
            ++count;
        }
        
        // Send all messages in one syscall
        int sent = sendmmsg(sockfd_, messages.data(), count, 0);
        
        if (sent > 0) {
            stats_.packets_sent.fetch_add(sent, std::memory_order_relaxed);
            for (int i = 0; i < sent; ++i) {
                stats_.bytes_sent.fetch_add(messages[i].msg_len, 
                                           std::memory_order_relaxed);
            }
        }
        
        return sent > 0 ? sent : 0;
    }
    
    // Retransmit specific sequences
    bool retransmit(uint64_t seq_start, uint64_t seq_end) {
        bool all_sent = true;
        
        for (uint64_t seq = seq_start; seq <= seq_end; ++seq) {
            auto packet = retransmit_buffer_.retrieve(seq);
            if (packet) {
                ssize_t sent = sendto(sockfd_, packet->data(), packet->size(), 0,
                                     reinterpret_cast<const sockaddr*>(&dest_addr_),
                                     sizeof(dest_addr_));
                
                if (sent > 0) {
                    stats_.retransmits_sent.fetch_add(1, std::memory_order_relaxed);
                } else {
                    all_sent = false;
                }
            } else {
                // Sequence not available anymore
                all_sent = false;
            }
        }
        
        return all_sent;
    }
    
    CircularSequencedBuffer& get_retransmit_buffer() {
        return retransmit_buffer_;
    }
    
    const GatewayStats& get_stats() const {
        return stats_;
    }
    
private:
    PacketHeader build_header(PacketType type, size_t payload_length) {
        PacketHeader header{};
        header.magic = PacketHeader::MAGIC;
        header.type = type;
        header.version = PacketHeader::VERSION;
        header.payload_length = static_cast<uint16_t>(payload_length);
        header.sequence = next_sequence_.fetch_add(1, std::memory_order_relaxed);
        header.timestamp_ns = get_timestamp_ns();
        header.checksum = 0; // Will be calculated later
        
        return header;
    }
    
    void heartbeat_loop() {
        using namespace std::chrono;
        
        while (running_.load(std::memory_order_acquire)) {
            auto start = steady_clock::now();
            
            // Send heartbeat
            send_heartbeat();
            
            // Sleep for the remaining time
            auto elapsed = steady_clock::now() - start;
            auto sleep_time = microseconds(HEARTBEAT_INTERVAL_US) - 
                             duration_cast<microseconds>(elapsed);
            
            if (sleep_time.count() > 0) {
                std::this_thread::sleep_for(sleep_time);
            }
        }
    }
    
    void send_heartbeat() {
        PacketHeader header = build_header(PacketType::HEARTBEAT, 0);
        
        // Calculate checksum
        header.checksum = crc_->calculate(
            std::span(reinterpret_cast<const uint8_t*>(&header), sizeof(header))
        );
        
        ssize_t sent = sendto(sockfd_, &header, sizeof(header), 0,
                             reinterpret_cast<const sockaddr*>(&dest_addr_),
                             sizeof(dest_addr_));
        
        if (sent > 0) {
            stats_.heartbeats_sent.fetch_add(1, std::memory_order_relaxed);
        }
    }
    
    int sockfd_;
    sockaddr_in dest_addr_;
    std::atomic<uint64_t> next_sequence_;
    CircularSequencedBuffer retransmit_buffer_;
    std::unique_ptr<CRC32> crc_;
    
    std::atomic<bool> running_;
    std::thread heartbeat_thread_;
    
    GatewayStats stats_;
};

// ============================================================================
// Adaptive Batching Engine (Coalesce messages for throughput)
// ============================================================================

template<typename MessageType>
class AdaptiveBatcher {
public:
    using BatchCallback = std::function<void(std::span<MessageType>)>;
    
    AdaptiveBatcher(BatchCallback callback, 
                   size_t max_batch_size = MAX_COALESCE_MSGS,
                   uint64_t max_wait_us = MAX_COALESCE_US)
        : callback_(std::move(callback))
        , max_batch_size_(max_batch_size)
        , max_wait_us_(max_wait_us)
        , running_(false)
    {}
    
    void start(int cpu_affinity = -1) {
        running_.store(true, std::memory_order_release);
        
        worker_thread_ = std::thread([this]() {
            this->batch_loop();
        });
        
        if (cpu_affinity >= 0) {
            set_thread_affinity(worker_thread_, cpu_affinity);
        }
    }
    
    void stop() {
        running_.store(false, std::memory_order_release);
        cv_.notify_all();
        
        if (worker_thread_.joinable()) {
            worker_thread_.join();
        }
    }
    
    void push(MessageType&& msg) {
        std::lock_guard<std::mutex> lock(mutex_);
        batch_.push_back(std::move(msg));
        
        if (batch_.size() >= max_batch_size_) {
            cv_.notify_one();
        }
    }
    
private:
    void batch_loop() {
        using namespace std::chrono;
        
        while (running_.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(mutex_);
            
            // Wait for either: timeout OR batch full
            cv_.wait_for(lock, microseconds(max_wait_us_), [this]() {
                return batch_.size() >= max_batch_size_ || 
                       !running_.load(std::memory_order_acquire);
            });
            
            if (!batch_.empty()) {
                // Flush the batch
                callback_(std::span(batch_));
                batch_.clear();
            }
        }
        
        // Final flush on shutdown
        if (!batch_.empty()) {
            callback_(std::span(batch_));
        }
    }
    
    BatchCallback callback_;
    size_t max_batch_size_;
    uint64_t max_wait_us_;
    
    std::vector<MessageType> batch_;
    std::mutex mutex_;
    std::condition_variable cv_;
    
    std::atomic<bool> running_;
    std::thread worker_thread_;
};

} // namespace hft::network
