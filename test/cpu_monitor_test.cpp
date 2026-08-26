// Minimal, dependency-free sanity checks for CpuMonitor.
//
// Intentionally avoids a third-party test framework (e.g. GoogleTest)
// so the project has no external Bazel dependencies to fetch.

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include "../src/cpu_monitor.h"

#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " << (msg) \
                      << " (expression: `" #cond "`)\n"; \
            std::exit(EXIT_FAILURE); \
        } \
    } while (false)

namespace {

void testConstructionAndCoreCount() {
    cpumon::CpuMonitor monitor(2);
    CHECK(monitor.threadCount() == 2, "Thread count should match requested");
    CHECK(monitor.physicalCoreCount() >= 1 && monitor.physicalCoreCount() <= 2,
          "Physical core count should be in [1, 2]");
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
    CHECK(ok, "sample() must succeed");

    for (std::size_t i = 0; i < threads; ++i) {
        const double load = monitor.threadLoadPercent(i);
        CHECK(load >= 0.0 && load <= 100.0, "Thread load must be within [0.0, 100.0]");
    }
    for (std::size_t c = 0; c < monitor.physicalCoreCount(); ++c) {
        const double load = monitor.physicalCoreLoadPercent(c);
        CHECK(load >= 0.0 && load <= 100.0, "Core load must be within [0.0, 100.0]");
    }
    const double total = monitor.totalLoadPercent();
    CHECK(total >= 0.0 && total <= 100.0, "Total load must be within [0.0, 100.0]");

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
    CHECK(threwThread, "Accessing out-of-range thread index must throw std::out_of_range");

    bool threwCore = false;
    try {
        (void)monitor.physicalCoreLoadPercent(5);
    } catch (const std::out_of_range&) {
        threwCore = true;
    }
    CHECK(threwCore, "Accessing out-of-range physical core index must throw std::out_of_range");
    std::cout << "[PASS] testOutOfRangeCoreIndexThrows\n";
}

void testZeroThreadsThrows() {
    bool threw = false;
    try {
        cpumon::CpuMonitor monitor(0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw, "Constructing CpuMonitor with 0 threads must throw std::invalid_argument");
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
