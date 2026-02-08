#!/bin/bash

# System Configuration Script for Reliable UDP Gateway
# Run with sudo for system-wide changes

set -e

echo "╔════════════════════════════════════════════════════╗"
echo "║  Reliable UDP Gateway - System Configuration      ║"
echo "╚════════════════════════════════════════════════════╝"
echo ""

# Check if running as root
if [ "$EUID" -ne 0 ]; then 
    echo "⚠️  Warning: Not running as root. Some optimizations will be skipped."
    echo "   Run with: sudo ./configure_system.sh"
    echo ""
    SKIP_ROOT_TASKS=1
else
    SKIP_ROOT_TASKS=0
fi

# ============================================================================
# 1. Socket Buffer Configuration
# ============================================================================

if [ $SKIP_ROOT_TASKS -eq 0 ]; then
    echo "📡 Configuring socket buffers..."
    
    cat >> /etc/sysctl.conf << EOF

# UDP Gateway Performance Tuning
net.core.rmem_max = 134217728
net.core.wmem_max = 134217728
net.core.rmem_default = 16777216
net.core.wmem_default = 16777216
net.ipv4.udp_mem = 102400 873800 16777216
net.ipv4.udp_rmem_min = 16384
net.ipv4.udp_wmem_min = 16384
net.ipv4.tcp_timestamps = 0
EOF
    
    sysctl -p
    echo "✅ Socket buffers configured"
else
    echo "⏭️  Skipping socket buffer configuration (requires root)"
fi

# ============================================================================
# 2. CPU Frequency Scaling
# ============================================================================

echo ""
echo "⚡ Setting CPU governor to performance mode..."

CPUS=$(nproc)
for ((i=0; i<$CPUS; i++)); do
    GOVERNOR_FILE="/sys/devices/system/cpu/cpu$i/cpufreq/scaling_governor"
    if [ -f "$GOVERNOR_FILE" ]; then
        if [ $SKIP_ROOT_TASKS -eq 0 ]; then
            echo "performance" > "$GOVERNOR_FILE"
            echo "  CPU $i: performance mode"
        else
            echo "  CPU $i: would set to performance (requires root)"
        fi
    fi
done

if [ $SKIP_ROOT_TASKS -eq 0 ]; then
    echo "✅ CPU governor set to performance"
else
    echo "⏭️  To set CPU governor, run: sudo ./configure_system.sh"
fi

# ============================================================================
# 3. CPU Isolation (requires reboot)
# ============================================================================

echo ""
echo "🔧 CPU Isolation Configuration"
echo "   To isolate CPUs for HFT workloads, add to /etc/default/grub:"
echo "   GRUB_CMDLINE_LINUX=\"isolcpus=2,3,4,5 nohz_full=2,3,4,5 rcu_nocbs=2,3,4,5\""
echo ""
echo "   Then run: sudo update-grub && sudo reboot"
echo ""

# ============================================================================
# 4. Huge Pages Configuration
# ============================================================================

if [ $SKIP_ROOT_TASKS -eq 0 ]; then
    echo "📄 Configuring huge pages..."
    
    # Allocate 1024 huge pages (2MB each = 2GB total)
    echo 1024 > /proc/sys/vm/nr_hugepages
    
    # Make persistent
    echo "vm.nr_hugepages = 1024" >> /etc/sysctl.conf
    
    echo "✅ Huge pages configured (1024 pages = 2GB)"
else
    echo "⏭️  Skipping huge pages configuration (requires root)"
fi

# ============================================================================
# 5. IRQ Affinity (Advanced)
# ============================================================================

echo ""
echo "🎯 IRQ Affinity"
echo "   For optimal performance, bind network IRQs to specific CPUs:"
echo ""
echo "   # Find your network interface IRQs"
echo "   grep eth0 /proc/interrupts"
echo ""
echo "   # Set IRQ affinity (example for IRQ 45 to CPU 0)"
echo "   echo 1 > /proc/irq/45/smp_affinity"
echo ""

# ============================================================================
# 6. Network Interface Configuration
# ============================================================================

echo "🌐 Network Interface Optimization"
echo "   To optimize your network interface (replace eth0):"
echo ""
echo "   # Increase ring buffer size"
echo "   sudo ethtool -G eth0 rx 4096 tx 4096"
echo ""
echo "   # Disable interrupt coalescing (lower latency)"
echo "   sudo ethtool -C eth0 rx-usecs 0 tx-usecs 0"
echo ""
echo "   # Enable hardware timestamping"
echo "   sudo ethtool -T eth0"
echo ""

# ============================================================================
# 7. Build Environment Check
# ============================================================================

echo "🔍 Checking build environment..."
echo ""

# Check C++ compiler
if command -v g++ &> /dev/null; then
    GCC_VERSION=$(g++ --version | head -n1)
    echo "✅ GCC found: $GCC_VERSION"
    
    # Check version
    GCC_MAJOR=$(g++ -dumpversion | cut -d. -f1)
    if [ "$GCC_MAJOR" -ge 11 ]; then
        echo "   Version OK (C++20 supported)"
    else
        echo "   ⚠️  Warning: GCC 11+ recommended for full C++20 support"
    fi
else
    echo "❌ GCC not found. Install: sudo apt-get install g++"
fi

# Check CMake
if command -v cmake &> /dev/null; then
    CMAKE_VERSION=$(cmake --version | head -n1)
    echo "✅ CMake found: $CMAKE_VERSION"
else
    echo "⚠️  CMake not found. Install: sudo apt-get install cmake"
fi

# Check AVX2 support
if grep -q avx2 /proc/cpuinfo; then
    echo "✅ AVX2 support detected (SIMD optimizations available)"
else
    echo "⚠️  AVX2 not detected. SIMD optimizations will be disabled."
fi

# ============================================================================
# 8. Create Runtime Directories
# ============================================================================

echo ""
echo "📁 Creating runtime directories..."

mkdir -p logs
mkdir -p data
mkdir -p config

echo "✅ Directories created"

# ============================================================================
# 9. Test Build
# ============================================================================

echo ""
echo "🔨 Testing build..."

if [ -f "Makefile" ]; then
    echo "Building with make..."
    make clean > /dev/null 2>&1 || true
    
    if make -j$(nproc) > build.log 2>&1; then
        echo "✅ Build successful!"
        echo ""
        echo "Available executables:"
        ls -lh udp_gateway_* 2>/dev/null || true
    else
        echo "❌ Build failed. Check build.log for details."
        tail -20 build.log
    fi
else
    echo "⚠️  Makefile not found. Run from project directory."
fi

# ============================================================================
# 10. Summary
# ============================================================================

echo ""
echo "╔════════════════════════════════════════════════════╗"
echo "║  Configuration Summary                             ║"
echo "╚════════════════════════════════════════════════════╝"
echo ""

if [ $SKIP_ROOT_TASKS -eq 0 ]; then
    echo "✅ System configured for low-latency UDP"
    echo ""
    echo "Next steps:"
    echo "  1. Review /etc/default/grub for CPU isolation"
    echo "  2. Configure network interface (see above)"
    echo "  3. Run: ./udp_gateway_test"
    echo "  4. Benchmark: ./udp_gateway_benchmark"
else
    echo "⚠️  Some optimizations require root access"
    echo ""
    echo "Run with root for full configuration:"
    echo "  sudo ./configure_system.sh"
    echo ""
    echo "You can still build and run the project:"
    echo "  make"
    echo "  ./udp_gateway_test"
fi

echo ""
echo "🚀 Ready to start! See QUICKSTART.md for usage examples."
echo ""
