# Reliable UDP Gateway

A focused C++20 implementation of a reliable UDP transport with sequence tracking, gap detection, and retransmission support. Intended as a compact, low-latency building block for market data or telemetry pipelines.

## Capabilities

- Reliable delivery over UDP with 64-bit sequence numbers
- Gap detection and NACK-based recovery
- Pre-allocated retransmit buffer
- Batched I/O via `sendmmsg`/`recvmmsg`
- Busy-poll or blocking receive modes

## Build

Requirements: C++20 compiler, CMake 3.20+, Linux with `sendmmsg`/`recvmmsg`.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

## Usage

```cpp
#include "udp_sender.hpp"
#include "udp_receiver.hpp"

int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
configure_socket_lowlatency(sockfd);

sockaddr_in dest{};
dest.sin_family = AF_INET;
dest.sin_port = htons(12345);
inet_pton(AF_INET, "239.1.1.1", &dest.sin_addr);

UDPSender sender(sockfd, dest);
sender.start(1);

std::string msg = "tick";
std::span<const uint8_t> payload(
    reinterpret_cast<const uint8_t*>(msg.data()),
    msg.size()
);

sender.send_message(payload);
```

## Tests and Benchmarks

```bash
./build/udp_gateway_test
./build/udp_gateway_benchmark
```

## Layout

```
udp_gateway.hpp
udp_sender.hpp
udp_receiver.hpp
udp_gateway_utils.cpp
example_usage.cpp
test_suite.cpp
benchmark.cpp
```

## Notes

This is a portfolio project intended to demonstrate low-latency systems work. It is not a drop-in replacement for a production transport.
