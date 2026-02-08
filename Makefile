# Makefile for Reliable UDP Gateway
# For quick builds without CMake

CXX := g++
CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic
LDFLAGS := -lpthread

# Optimization flags for release
RELEASE_FLAGS := -O3 -DNDEBUG -march=native -mtune=native -flto \
                -ffast-math -funroll-loops -fno-exceptions -fno-rtti -mavx2 -mfma

# Debug flags
DEBUG_FLAGS := -g -O0 -DDEBUG

# Default to release build
CXXFLAGS += $(RELEASE_FLAGS)

# Source files
SOURCES := udp_gateway_utils.cpp
HEADERS := udp_gateway.hpp udp_sender.hpp udp_receiver.hpp

# Object files
OBJECTS := $(SOURCES:.cpp=.o)

# Targets
EXAMPLE := udp_gateway_example
TEST := udp_gateway_test
BENCHMARK := udp_gateway_benchmark

.PHONY: all clean debug release test benchmark run_test run_benchmark

all: $(EXAMPLE) $(TEST) $(BENCHMARK)

# Build example
$(EXAMPLE): example_usage.cpp $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

# Build test suite
$(TEST): test_suite.cpp $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

# Build benchmark
$(BENCHMARK): benchmark.cpp $(OBJECTS)
	$(CXX) $(CXXFLAGS) -DBENCHMARK_MODE -o $@ $^ $(LDFLAGS)

# Compile object files
%.o: %.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

# Debug build
debug: CXXFLAGS = -std=c++20 -Wall -Wextra -Wpedantic $(DEBUG_FLAGS)
debug: clean all

# Release build (default)
release: CXXFLAGS = -std=c++20 -Wall -Wextra -Wpedantic $(RELEASE_FLAGS)
release: clean all

# Run tests
test: $(TEST)
	./$(TEST)

# Run all benchmarks
benchmark: $(BENCHMARK)
	./$(BENCHMARK)

# Run specific benchmark
benchmark-%: $(BENCHMARK)
	./$(BENCHMARK) $*

# Clean build artifacts
clean:
	rm -f $(OBJECTS) $(EXAMPLE) $(TEST) $(BENCHMARK)
	rm -f *.o

# Install system-wide (requires sudo)
install: release
	sudo cp $(EXAMPLE) /usr/local/bin/
	sudo cp $(HEADERS) /usr/local/include/hft/network/
	@echo "Installed to /usr/local"

# Help
help:
	@echo "Reliable UDP Gateway - Build System"
	@echo ""
	@echo "Targets:"
	@echo "  all              - Build all targets (default: release mode)"
	@echo "  debug            - Build with debug symbols"
	@echo "  release          - Build with optimizations"
	@echo "  test             - Build and run tests"
	@echo "  benchmark        - Build and run all benchmarks"
	@echo "  benchmark-<type> - Run specific benchmark (latency, throughput, etc.)"
	@echo "  clean            - Remove build artifacts"
	@echo "  install          - Install system-wide (requires sudo)"
	@echo ""
	@echo "Examples:"
	@echo "  make               # Build everything in release mode"
	@echo "  make debug         # Build with debug symbols"
	@echo "  make test          # Build and run tests"
	@echo "  make benchmark-latency  # Run latency benchmark"
	@echo ""

# Print configuration
config:
	@echo "Compiler:  $(CXX)"
	@echo "C++ Flags: $(CXXFLAGS)"
	@echo "LD Flags:  $(LDFLAGS)"
	@echo "Sources:   $(SOURCES)"
	@echo "Headers:   $(HEADERS)"
