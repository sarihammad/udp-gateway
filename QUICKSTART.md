# Quick Start Guide - Reliable UDP Gateway

## 5-Minute Setup

### 1. Build the Project
```bash
# Using Makefile (fastest)
make

# Or using CMake
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
make -j$(nproc)
```

### 2. Run the Tests
```bash
./udp_gateway_test
```

Expected output:
```
=== Running UDP Gateway Test Suite ===

Running test: crc32_basic... PASSED
Running test: circular_buffer_store_retrieve... PASSED
Running test: circular_buffer_wraparound... PASSED
Running test: gap_detector_perfect_sequence... PASSED
Running test: gap_detector_single_gap... PASSED
...

=== All Tests Passed ===
```

### 3. Run Your First Example

**Terminal 1 - Start Receiver:**
```bash
./udp_gateway_example receiver_poll
```

**Terminal 2 - Start Sender:**
```bash
./udp_gateway_example sender
```

You should see market data flowing with latency metrics!

## Common Usage Patterns

### Pattern 1: Market Data Feed (Multicast)

**Sender (Exchange Feed):**
```cpp
#include "udp_sender.hpp"

int main() {
    // Create multicast sender
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    
    sockaddr_in dest;
    dest.sin_family = AF_INET;
    dest.sin_port = htons(9999);
    inet_pton(AF_INET, "239.1.1.1", &dest.sin_addr); // Multicast
    
    UDPSender sender(sock, dest);
    sender.start(1); // Heartbeat on CPU 1
    
    // Send market updates
    while (true) {
        std::string update = build_market_update();
        sender.send_message(as_bytes(update));
    }
}
```

**Receiver (Trading Application):**
```cpp
#include "udp_receiver.hpp"

int main() {
    // Create and join multicast group
    int sock = create_udp_socket(9999);
    
    struct ip_mreq mreq;
    mreq.imr_multiaddr.s_addr = inet_addr("239.1.1.1");
    mreq.imr_interface.s_addr = INADDR_ANY;
    setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, 
               &mreq, sizeof(mreq));
    
    UDPReceiver receiver(sock);
    
    // Process messages
    receiver.set_message_callback([](auto payload, auto& hdr) {
        process_market_data(payload);
    });
    
    // Handle gaps
    receiver.set_gap_callback([](uint64_t start, uint64_t end) {
        request_retransmission(start, end);
    });
    
    receiver.start(true, 2); // Busy-poll on CPU 2
    
    // Keep running
    while (true) sleep(1);
}
```

### Pattern 2: Order Entry (Unicast with ACKs)

**Client:**
```cpp
UDPSender order_sender(sock, exchange_addr);

// Send order
Order order = {
    .symbol = "AAPL",
    .side = Side::BUY,
    .price = 150.25,
    .quantity = 100
};

order_sender.send_message(serialize(order));

// Wait for ACK from exchange
// (Implement ACK handling in receiver callback)
```

### Pattern 3: High-Throughput Batch Feed

```cpp
// Use adaptive batcher
AdaptiveBatcher<MarketUpdate> batcher(
    [&sender](std::span<MarketUpdate> batch) {
        // Convert to wire format
        std::vector<std::vector<uint8_t>> buffers;
        std::vector<std::span<const uint8_t>> payloads;
        
        for (const auto& update : batch) {
            buffers.push_back(serialize(update));
            payloads.emplace_back(buffers.back());
        }
        
        // Send entire batch in one syscall
        sender.send_batch(std::span(payloads));
    },
    32,  // Batch up to 32 messages
    10   // Wait max 10 microseconds
);

batcher.start(3); // Pin to CPU 3

// Now just push messages - they'll be batched automatically
for (const auto& update : updates) {
    batcher.push(update);
}
```

### Pattern 4: Gap Recovery

**Automatic NACK:**
```cpp
UDPReceiver receiver(sock);

// Automatically detect and report gaps
receiver.set_gap_callback([&sender](uint64_t start, uint64_t end) {
    // Option 1: Send NACK to primary sender
    NackHeader nack;
    nack.missing_seq_start = start;
    nack.missing_seq_end = end;
    
    sender.send_nack(nack);
    
    // Option 2: Request from retransmission server
    // request_from_retrans_server(start, end);
});
```

**Retransmission Server:**
```cpp
UDPSender primary_sender(...);

// Start retransmission server on side-channel
RetransmissionServer retrans(
    12346,  // TCP port
    primary_sender.get_retransmit_buffer()
);

retrans.start(); // Now serving gap fill requests
```

## Performance Tuning Checklist

### ✅ Basic (Get Started)
- [ ] Set CPU affinity for threads
- [ ] Use busy-polling mode for lowest latency
- [ ] Configure socket buffer sizes
- [ ] Enable hardware timestamping

### ✅ Intermediate (Production)
- [ ] Isolate CPUs in kernel boot parameters
- [ ] Increase system socket buffer limits
- [ ] Disable CPU frequency scaling (set to performance)
- [ ] Use huge pages for memory

### ✅ Advanced (Ultra-Low Latency)
- [ ] Kernel bypass (DPDK/OpenOnload)
- [ ] NUMA-aware memory allocation
- [ ] Disable hyperthreading
- [ ] Pin interrupts to specific cores
- [ ] Use PTP for clock synchronization

## System Configuration Examples

### CPU Isolation
```bash
# Edit /etc/default/grub
GRUB_CMDLINE_LINUX="isolcpus=2,3,4,5 nohz_full=2,3,4,5 rcu_nocbs=2,3,4,5"

# Update grub and reboot
sudo update-grub
sudo reboot
```

### Socket Buffers
```bash
# Edit /etc/sysctl.conf
net.core.rmem_max = 134217728
net.core.wmem_max = 134217728
net.core.rmem_default = 16777216
net.core.wmem_default = 16777216

# Apply changes
sudo sysctl -p
```

### CPU Governor
```bash
# Set all CPUs to performance mode
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
```

## Benchmarking Your Setup

### Quick Latency Test
```bash
# Terminal 1
./udp_gateway_example receiver_poll

# Terminal 2
./udp_gateway_benchmark latency
```

Look for:
- **p50 < 1.5 µs**: Excellent
- **p99 < 2.0 µs**: Good
- **p99 > 5.0 µs**: Check system tuning

### Throughput Test
```bash
./udp_gateway_benchmark throughput
```

Target: **2M+ messages/second** on modern hardware

## Debugging Tips

### Enable Verbose Logging
```cpp
// Add in your code
#define VERBOSE_DEBUG 1

// Now you'll see detailed packet info
```

### Check for Packet Loss
```cpp
const auto& stats = receiver.get_stats();

double loss_rate = (stats.gaps_detected * 100.0) / 
                   stats.packets_received;

if (loss_rate > 0.01) {
    std::cout << "WARNING: " << loss_rate << "% packet loss\n";
}
```

### Monitor System Resources
```bash
# CPU usage per core
mpstat -P ALL 1

# Network statistics
watch -n 1 'netstat -s | grep -i udp'

# Socket buffers
ss -u -m
```

## Integration Examples

### With Lock-Free Queue (Inter-thread Communication)
```cpp
#include "lock_free_queue.hpp" // Your other portfolio project

LockFreeQueue<MarketUpdate> queue;

// Network thread: busy-poll and enqueue
UDPReceiver receiver(sock);
receiver.set_message_callback([&](auto payload, auto& hdr) {
    MarketUpdate update = parse(payload);
    queue.push(update); // Lock-free handoff
});

// Logic thread: process from queue
while (true) {
    if (auto update = queue.pop()) {
        process_update(*update);
    }
}
```

### With Custom Memory Pool
```cpp
#include "memory_pool.hpp" // Your other portfolio project

MemoryPool<Packet, 65536> packet_pool;

// Allocate from pool instead of heap
auto* pkt = packet_pool.allocate();
std::memcpy(pkt->data, payload.data(), payload.size());

// Use packet...

// Return to pool
packet_pool.deallocate(pkt);
```

## Common Pitfalls

### ❌ Don't: Block in Callbacks
```cpp
// BAD - Blocks the network thread
receiver.set_message_callback([](auto payload, auto& hdr) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1)); // NO!
    process(payload);
});
```

### ✅ Do: Use Lock-Free Queue
```cpp
// GOOD - Quick handoff to logic thread
receiver.set_message_callback([&queue](auto payload, auto& hdr) {
    queue.push(parse(payload)); // Fast!
});
```

### ❌ Don't: Allocate Memory in Hot Path
```cpp
// BAD - Heap allocation every message
receiver.set_message_callback([](auto payload, auto& hdr) {
    auto msg = std::make_unique<Message>(); // NO!
});
```

### ✅ Do: Use Pre-allocated Buffers or Pool
```cpp
// GOOD - Pre-allocated or from pool
Message msg_buffer[1024];
size_t idx = 0;

receiver.set_message_callback([&](auto payload, auto& hdr) {
    msg_buffer[idx++ % 1024] = parse(payload);
});
```

## Next Steps

1. **Integrate with your other projects**: Memory Pool, Lock-Free Queue
2. **Add application protocol**: FIX, ITCH, OUCH, etc.
3. **Implement multicast recovery**: Full ARQ protocol
4. **Add encryption**: TLS-like security for UDP
5. **Build monitoring**: Prometheus metrics, Grafana dashboards

## Support

Questions? Check the README.md for detailed architecture and API documentation.

Good luck with your HFT portfolio! 🚀
