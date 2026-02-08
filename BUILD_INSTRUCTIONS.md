# Build Instructions - Reliable UDP Gateway

## Quick Start (5 Minutes)

### Extract the Archive
```bash
tar -xzf reliable-udp-gateway.tar.gz
cd reliable-udp-gateway
```

### Build (Choose One Method)

#### Option 1: Using Make (Simplest)
```bash
make                    # Build all targets
./udp_gateway_test      # Run tests
```

#### Option 2: Using CMake (Recommended for IDEs)
```bash
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
make -j$(nproc)
./udp_gateway_test
```

### Run Your First Example
```bash
# Terminal 1 - Start receiver
./udp_gateway_example receiver_poll

# Terminal 2 - Start sender
./udp_gateway_example sender
```

You should see market data flowing with latency metrics!

---

## System Requirements

### Minimum Requirements
- **OS**: Linux (Ubuntu 20.04+, RHEL 8+, or similar)
- **Compiler**: GCC 11+ or Clang 14+ (C++20 support)
- **RAM**: 2 GB
- **CPU**: x86_64 with SSE4.2

### Recommended for Best Performance
- **CPU**: x86_64 with AVX2 support (Intel Haswell+, AMD Zen+)
- **RAM**: 8 GB+
- **Network**: 10 Gbps NIC
- **OS**: Linux with real-time kernel patches
- **Cores**: 4+ dedicated cores

---

## Detailed Build Instructions

### 1. Install Dependencies

#### Ubuntu/Debian
```bash
sudo apt-get update
sudo apt-get install -y \
    build-essential \
    cmake \
    g++-11 \
    git
```

#### RHEL/CentOS/Rocky
```bash
sudo yum groupinstall "Development Tools"
sudo yum install -y cmake gcc-c++
```

#### Arch Linux
```bash
sudo pacman -S base-devel cmake
```

### 2. Verify C++20 Support
```bash
g++ --version
# Should show GCC 11.0 or later

# Test C++20 compilation
echo 'import <iostream>; int main() {}' > test.cpp
g++ -std=c++20 -fmodules-ts test.cpp 2>&1 | grep -q error || echo "C++20 OK"
rm -f test.cpp a.out
```

### 3. Build Options

#### Release Build (Maximum Performance)
```bash
make release
# or
cmake -DCMAKE_BUILD_TYPE=Release ..
```

Enables:
- `-O3` (maximum optimization)
- `-march=native` (CPU-specific instructions)
- `-flto` (link-time optimization)
- `-mavx2` (SIMD vectorization)
- `-ffast-math` (aggressive math opts)
- `-fno-exceptions` (zero exception overhead)

#### Debug Build (Development)
```bash
make debug
# or
cmake -DCMAKE_BUILD_TYPE=Debug ..
```

Enables:
- `-g` (debug symbols)
- `-O0` (no optimization)
- `-DDEBUG` (debug assertions)

---

## Build Targets

### Make Targets
```bash
make                  # Build all (release mode)
make debug           # Build with debug symbols
make test            # Build and run tests
make benchmark       # Build and run benchmarks
make clean           # Remove build artifacts

# Run specific benchmark
make benchmark-latency
make benchmark-throughput
make benchmark-batch
```

### CMake Targets
```bash
cmake --build . --target udp_gateway_example
cmake --build . --target udp_gateway_test
cmake --build . --target udp_gateway_benchmark
```

---

## Verification

### 1. Run Tests (Essential)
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
Running test: gap_detector_out_of_order... PASSED
Running test: packet_header_size_alignment... PASSED
Running test: timestamp_monotonic... PASSED
Running test: packet_type_enum... PASSED
Running test: sender_receiver_loopback... PASSED
Running test: batch_send_receive... PASSED
Running test: retransmission_buffer_functionality... PASSED
Running test: checksum_performance... PASSED
Running test: sequence_processing_performance... PASSED

=== All Tests Passed ===
```

### 2. Run Benchmarks (Optional)
```bash
./udp_gateway_benchmark latency
```

Expected latency (modern hardware):
- **p50**: 1-2 µs
- **p99**: 2-5 µs
- **p99.9**: 5-10 µs

```bash
./udp_gateway_benchmark throughput
```

Expected throughput:
- **Single message**: 500K+ msg/sec
- **Batched**: 2M+ msg/sec

---

## System Optimization (Optional but Recommended)

### Quick Setup
```bash
# Run the configuration script
sudo ./configure_system.sh
```

This configures:
- Socket buffer sizes
- CPU governor (performance mode)
- Network parameters

### Manual Optimization

#### 1. Increase Socket Buffers
```bash
sudo sysctl -w net.core.rmem_max=134217728
sudo sysctl -w net.core.wmem_max=134217728
sudo sysctl -w net.core.rmem_default=16777216
sudo sysctl -w net.core.wmem_default=16777216
```

#### 2. Set CPU to Performance Mode
```bash
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor
```

#### 3. Disable CPU Frequency Scaling
```bash
# Edit /etc/default/grub and add:
# GRUB_CMDLINE_LINUX="intel_pstate=disable"
sudo update-grub
sudo reboot
```

#### 4. Isolate CPUs for HFT Workload
```bash
# Edit /etc/default/grub and add:
# GRUB_CMDLINE_LINUX="isolcpus=2,3,4,5 nohz_full=2,3,4,5 rcu_nocbs=2,3,4,5"
sudo update-grub
sudo reboot
```

---

## Running Examples

### Example 1: Market Data Feed (Multicast)

**Terminal 1 - Receiver:**
```bash
./udp_gateway_example receiver_poll
```

**Terminal 2 - Sender:**
```bash
./udp_gateway_example sender
```

Watch the latency metrics in Terminal 1!

### Example 2: Batch Mode
```bash
# Terminal 1
./udp_gateway_example receiver

# Terminal 2
./udp_gateway_example batch
```

### Example 3: Custom Application

Create `my_app.cpp`:
```cpp
#include "udp_receiver.hpp"

int main() {
    int sock = hft::network::create_udp_socket(9999, false);
    hft::network::UDPReceiver receiver(sock);
    
    receiver.set_message_callback([](auto payload, auto& hdr) {
        std::cout << "Received: " << payload.size() << " bytes\n";
    });
    
    receiver.start(true, 2); // Busy-poll on CPU 2
    
    while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
}
```

Build:
```bash
g++ -std=c++20 -O3 -march=native my_app.cpp udp_gateway_utils.o -lpthread -o my_app
./my_app
```

---

## Troubleshooting

### Build Errors

**Error: `std::span` not found**
- Solution: Upgrade to GCC 11+ or Clang 14+
```bash
sudo apt-get install g++-11
export CXX=g++-11
make clean && make
```

**Error: AVX2 instructions not supported**
- Solution: Remove `-mavx2` flag from Makefile or CMakeLists.txt
- Or build without native optimizations:
```bash
make CXXFLAGS="-std=c++20 -O3"
```

**Error: Permission denied on socket bind**
- Solution: Use port > 1024 or run with sudo (not recommended)
- Or: `sudo setcap cap_net_bind_service=+ep ./udp_gateway_example`

### Runtime Issues

**No messages received**
- Check firewall: `sudo ufw allow 12345/udp`
- Verify loopback: `ping 127.0.0.1`
- Check socket buffers: `sysctl net.core.rmem_max`

**High latency (>10µs)**
- Enable busy-polling mode
- Pin threads to isolated CPUs
- Disable CPU frequency scaling
- Check for background processes

**Packet loss**
- Increase socket buffer sizes
- Use batching mode
- Check network MTU: `ip link show`
- Monitor with: `netstat -su | grep -i dropped`

---

## Performance Tuning Guide

### For Lowest Latency (<2µs)
1. ✅ Use busy-polling mode
2. ✅ Pin threads to isolated CPUs
3. ✅ Disable CPU frequency scaling
4. ✅ Use kernel-bypass (DPDK/OpenOnload)
5. ✅ Disable hyperthreading

### For Highest Throughput (>2M msg/s)
1. ✅ Use batched sending/receiving
2. ✅ Enable adaptive batching
3. ✅ Increase socket buffers
4. ✅ Use multiple sender threads
5. ✅ Tune batch size (16-32 messages)

### For Production Deployment
1. ✅ Run system configuration script
2. ✅ Monitor with built-in statistics
3. ✅ Enable hardware timestamping
4. ✅ Set up logging and alerts
5. ✅ Test failover scenarios

---

## Advanced Configuration

### Kernel Parameters (`/etc/sysctl.conf`)
```bash
# UDP optimizations
net.core.rmem_max = 134217728
net.core.wmem_max = 134217728
net.core.netdev_max_backlog = 5000
net.ipv4.udp_mem = 102400 873800 16777216

# Network stack
net.core.somaxconn = 1024
net.ipv4.tcp_max_syn_backlog = 2048

# Apply changes
sudo sysctl -p
```

### Network Interface Tuning
```bash
# Get interface name
ip link show

# Increase ring buffer (replace eth0)
sudo ethtool -G eth0 rx 4096 tx 4096

# Disable interrupt coalescing (lower latency)
sudo ethtool -C eth0 rx-usecs 0 tx-usecs 0

# Enable hardware timestamping
sudo ethtool -T eth0
```

### CPU Configuration
```bash
# Disable C-States (lower latency)
# Edit /etc/default/grub:
# GRUB_CMDLINE_LINUX="intel_idle.max_cstate=0 processor.max_cstate=1"

# Set CPU affinity for process
taskset -c 2,3 ./udp_gateway_example receiver_poll
```

---

## Integration Examples

### With CMake Project
```cmake
# Add to your CMakeLists.txt
add_subdirectory(reliable-udp-gateway)
target_link_libraries(your_app PRIVATE udp_gateway)
```

### With Existing Code
```cpp
#include "reliable-udp-gateway/udp_receiver.hpp"
#include "reliable-udp-gateway/udp_sender.hpp"

// Your code here
```

### With Docker
```dockerfile
FROM ubuntu:22.04
RUN apt-get update && apt-get install -y build-essential cmake
COPY reliable-udp-gateway /app/udp-gateway
WORKDIR /app/udp-gateway
RUN make
CMD ["./udp_gateway_example", "receiver_poll"]
```

---

## Documentation

- **README.md**: Complete architecture and API documentation
- **QUICKSTART.md**: Usage examples and patterns
- **PROJECT_SUMMARY.md**: Feature list and portfolio highlights
- **Source code**: Fully commented implementation

---

## Support

If you encounter issues:

1. Check this BUILD_INSTRUCTIONS.md
2. Review README.md for architecture details
3. Examine test_suite.cpp for usage examples
4. Check benchmark.cpp for performance examples

---

## License

This is a portfolio project for demonstration purposes.

---

## Next Steps

1. ✅ Build the project
2. ✅ Run the tests
3. ✅ Try the examples
4. ✅ Read the documentation
5. ✅ Optimize your system
6. ✅ Integrate with your application

**Good luck with your HFT development! 🚀**
