#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cpumon {

// Raw CPU time counters for one execution unit (thread, physical core, or aggregate),
// as reported by /proc/stat, expressed in USER_HZ clock ticks.
struct CpuTimes {
    uint64_t user = 0;
    uint64_t nice = 0;
    uint64_t system = 0;
    uint64_t idle = 0;
    uint64_t iowait = 0;
    uint64_t irq = 0;
    uint64_t softirq = 0;
    uint64_t steal = 0;

    uint64_t total() const noexcept {
        return user + nice + system + idle + iowait + irq + softirq + steal;
    }
    uint64_t idleTotal() const noexcept { return idle + iowait; }

    CpuTimes& operator+=(const CpuTimes& other) noexcept {
        user += other.user;
        nice += other.nice;
        system += other.system;
        idle += other.idle;
        iowait += other.iowait;
        irq += other.irq;
        softirq += other.softirq;
        steal += other.steal;
        return *this;
    }
};

enum class MonitorMode {
    Threads, // Monitor logical threads / SMT (Thread 0..N-1)
    Cores    // Monitor aggregated physical cores (Core 0..M-1)
};

// Reads and computes per-thread and per-physical-core CPU load percentages from /proc/stat.
//
// Allocation policy:
//   All storage (per-thread & per-core vectors, /proc/stat scratch buffer) is
//   sized exactly once in the constructor (Init state) according to the detected
//   number of logical threads and physical cores. sample() never resizes,
//   reallocates, or touches the heap, allowing zero dynamic allocation during Run state.
//
// Thread-safety:
//   Not internally synchronized. A single CpuMonitor instance shared
//   between threads (e.g. the interactive command loop and the
//   periodic file-logging thread) must be protected by an external
//   mutex; see Application::monitorMutex_ in app.h/.cpp.
class CpuMonitor {
public:
    // Initializes monitor for 'threadCount' logical execution threads.
    // Automatically discovers CPU topology to group threads into physical cores.
    // Allocates and sizes all storage up front to match detected hardware.
    // Takes one initial sample so the very first call to sample() produces a meaningful delta.
    // Throws std::runtime_error if /proc/stat cannot be read.
    explicit CpuMonitor(std::size_t threadCount);

    // Re-reads /proc/stat and recomputes the load of every thread and physical core
    // based on the delta versus the previous sample. Performs no dynamic allocation.
    // Returns false (leaving previous values unchanged) if /proc/stat could not be read.
    bool sample() noexcept;

    // Load in percent [0.0, 100.0] for logical thread index in [0, threadCount()).
    // Throws std::out_of_range if threadIndex >= threadCount().
    double threadLoadPercent(std::size_t threadIndex) const;

    // Backward-compatibility alias for threadLoadPercent()
    double coreLoadPercent(std::size_t threadIndex) const {
        return threadLoadPercent(threadIndex);
    }

    // Load in percent [0.0, 100.0] for physical core index in [0, physicalCoreCount()).
    // Throws std::out_of_range if coreIndex >= physicalCoreCount().
    double physicalCoreLoadPercent(std::size_t coreIndex) const;

    // Aggregate load across all cores, as reported by the "cpu" line.
    double totalLoadPercent() const noexcept;

    // Physical core index that logical threadIndex belongs to.
    // Throws std::out_of_range if threadIndex >= threadCount().
    std::size_t threadToPhysicalCore(std::size_t threadIndex) const;

    std::size_t threadCount() const noexcept { return threadCount_; }
    std::size_t coreCount() const noexcept { return threadCount_; }
    std::size_t physicalCoreCount() const noexcept { return physicalCoreCount_; }

private:
    static bool parseLine(const char* line, CpuTimes& out) noexcept;
    void detectTopology();

    std::size_t threadCount_;
    std::size_t physicalCoreCount_{0};

    // Mapping from logical thread index [0..threadCount-1] to physical core index [0..physicalCoreCount-1]
    std::vector<std::size_t> threadToCoreMap_;

    // Index 0 = aggregate "cpu" line, index [1, threadCount_] = per-thread.
    std::vector<CpuTimes> previousThreads_;
    std::vector<CpuTimes> currentThreads_;
    std::vector<double> threadLoadPercent_;

    // Index 0 = unused, index [1, physicalCoreCount_] = per-physical-core.
    std::vector<CpuTimes> previousCores_;
    std::vector<CpuTimes> currentCores_;
    std::vector<double> physicalCoreLoadPercent_;

    // Fixed-capacity scratch buffer sized in constructor, reused by every sample() call.
    std::vector<char> readBuffer_;
};

} // namespace cpumon
