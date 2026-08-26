// Minimal, dependency-free sanity checks for CpuMonitor.
//
// Intentionally avoids a third-party test framework (e.g. GoogleTest)
// so the project has no external Bazel dependencies to fetch.

#include <cassert>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <thread>

#include "../src/cpu_monitor.h"

namespace {

void testConstructionAndCoreCount() {
    cpumon::CpuMonitor monitor(2);
    assert(monitor.threadCount() == 2);
    assert(monitor.physicalCoreCount() >= 1 && monitor.physicalCoreCount() <= 2);
    std::cout << "[PASS] testConstructionAndCoreCount\n";
}

void testSampleProducesBoundedLoad() {
    const std::size_t threads = std::thread::hardware_concurrency() > 0
                                    ? std::thread::hardware_concurrency()
                                    : 1;
    cpumon::CpuMonitor monitor(threads);

    // Give the system a brief moment so the next sample has a non-zero
    // time delta to compute a load percentage from.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const bool ok = monitor.sample();
    assert(ok);

    for (std::size_t i = 0; i < threads; ++i) {
        const double load = monitor.threadLoadPercent(i);
        assert(load >= 0.0 && load <= 100.0);
    }
    for (std::size_t c = 0; c < monitor.physicalCoreCount(); ++c) {
        const double load = monitor.physicalCoreLoadPercent(c);
        assert(load >= 0.0 && load <= 100.0);
    }
    const double total = monitor.totalLoadPercent();
    assert(total >= 0.0 && total <= 100.0);

    std::cout << "[PASS] testSampleProducesBoundedLoad (threads=" << threads
              << ", physicalCores=" << monitor.physicalCoreCount() << ")\n";
}

void testOutOfRangeCoreIndexThrows() {
    cpumon::CpuMonitor monitor(1);
    bool threwThread = false;
    try {
        (void)monitor.threadLoadPercent(5);
    } catch (const std::out_of_range&) {
        threwThread = true;
    }
    assert(threwThread);

    bool threwCore = false;
    try {
        (void)monitor.physicalCoreLoadPercent(5);
    } catch (const std::out_of_range&) {
        threwCore = true;
    }
    assert(threwCore);
    std::cout << "[PASS] testOutOfRangeCoreIndexThrows\n";
}

void testZeroThreadsThrows() {
    bool threw = false;
    try {
        cpumon::CpuMonitor monitor(0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);
    std::cout << "[PASS] testZeroThreadsThrows\n";
}

} // namespace

int main() {
    testConstructionAndCoreCount();
    testSampleProducesBoundedLoad();
    testOutOfRangeCoreIndexThrows();
    testZeroThreadsThrows();
    std::cout << "All tests passed.\n";
    return 0;
}
