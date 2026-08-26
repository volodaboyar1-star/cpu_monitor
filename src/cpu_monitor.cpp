#include "cpu_monitor.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace cpumon {

namespace {
constexpr const char* kProcStatPath = "/proc/stat";
constexpr std::size_t kBaseStatBufferSize = 64 * 1024;
constexpr std::size_t kBytesPerThreadStat = 256;

struct CoreKey {
    int packageId = 0;
    int coreId = 0;
};

// Computes load percent in [0.0, 100.0] from a pair of cumulative /proc/stat
// samples. totalDelta and idleDelta are each independently clamped to 0 to
// guard against a counter appearing to go backwards (e.g. right after CPU
// hotplug). That alone does NOT guarantee idleDelta <= totalDelta: if any
// single *non-idle* field (user/nice/system/irq/softirq/steal) regresses by
// even one tick between samples while idle/iowait still grows, idleDelta can
// exceed totalDelta. Previously "totalDelta - idleDelta" was computed
// directly as uint64_t, so that case silently underflowed and produced
// nonsensical multi-billion-percent readings. Clamping busyDelta itself
// fixes this at the source and keeps the result mathematically guaranteed
// to fall within [0.0, 100.0], matching the documented contract in
// cpu_monitor.h.
double computeLoadPercent(const CpuTimes& prev, const CpuTimes& curr) noexcept {
    const uint64_t prevTotal = prev.total();
    const uint64_t currTotal = curr.total();
    const uint64_t prevIdle = prev.idleTotal();
    const uint64_t currIdle = curr.idleTotal();

    const uint64_t totalDelta = (currTotal > prevTotal) ? (currTotal - prevTotal) : 0;
    const uint64_t idleDelta = (currIdle > prevIdle) ? (currIdle - prevIdle) : 0;
    const uint64_t busyDelta = (totalDelta > idleDelta) ? (totalDelta - idleDelta) : 0;

    return (totalDelta == 0)
        ? 0.0
        : (100.0 * static_cast<double>(busyDelta) / static_cast<double>(totalDelta));
}

} // namespace

void CpuMonitor::detectTopology() {
    std::vector<CoreKey> uniqueCores;
    uniqueCores.reserve(threadCount_);
    threadToCoreMap_.assign(threadCount_, 0);

    for (std::size_t i = 0; i < threadCount_; ++i) {
        int coreId = static_cast<int>(i);
        int packageId = 0;

        char pathBuf[128];
        std::snprintf(pathBuf, sizeof(pathBuf),
                      "/sys/devices/system/cpu/cpu%zu/topology/core_id", i);
        int fd = ::open(pathBuf, O_RDONLY);
        if (fd >= 0) {
            char buf[32];
            ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
            ::close(fd);
            if (n > 0) {
                buf[n] = '\0';
                char* end = nullptr;
                long val = std::strtol(buf, &end, 10);
                if (end != buf) {
                    coreId = static_cast<int>(val);
                }
            }
        }

        std::snprintf(pathBuf, sizeof(pathBuf),
                      "/sys/devices/system/cpu/cpu%zu/topology/physical_package_id", i);
        fd = ::open(pathBuf, O_RDONLY);
        if (fd >= 0) {
            char buf[32];
            ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
            ::close(fd);
            if (n > 0) {
                buf[n] = '\0';
                char* end = nullptr;
                long val = std::strtol(buf, &end, 10);
                if (end != buf) {
                    packageId = static_cast<int>(val);
                }
            }
        }

        std::size_t foundIdx = uniqueCores.size();
        for (std::size_t c = 0; c < uniqueCores.size(); ++c) {
            if (uniqueCores[c].packageId == packageId && uniqueCores[c].coreId == coreId) {
                foundIdx = c;
                break;
            }
        }
        if (foundIdx == uniqueCores.size()) {
            uniqueCores.push_back({packageId, coreId});
        }
        threadToCoreMap_[i] = foundIdx;
    }

    physicalCoreCount_ = (!uniqueCores.empty()) ? uniqueCores.size() : threadCount_;
}

CpuMonitor::CpuMonitor(std::size_t threadCount)
    : threadCount_(threadCount),
      previousThreads_(threadCount + 1),
      currentThreads_(threadCount + 1),
      threadLoadPercent_(threadCount + 1, 0.0),
      readBuffer_(std::max(kBaseStatBufferSize, threadCount * kBytesPerThreadStat + kBaseStatBufferSize), '\0') {
    if (threadCount == 0) {
        throw std::invalid_argument("CpuMonitor: thread count must be at least 1");
    }

    detectTopology();

    previousCores_.assign(physicalCoreCount_ + 1, CpuTimes{});
    currentCores_.assign(physicalCoreCount_ + 1, CpuTimes{});
    physicalCoreLoadPercent_.assign(physicalCoreCount_ + 1, 0.0);

    if (!sample()) {
        throw std::runtime_error(
            "CpuMonitor: failed to read /proc/stat during initialization");
    }
}

bool CpuMonitor::parseLine(const char* line, CpuTimes& out) noexcept {
    // Format: "cpu<N?>  user nice system idle iowait irq softirq steal ..."
    // The aggregate line is "cpu"; per-thread lines are "cpu0", "cpu1", ...
    const char* p = line;
    while (*p != '\0' && *p != ' ') {
        ++p; // skip the "cpu"/"cpuN" token
    }
    int matched = std::sscanf(p, "%lu %lu %lu %lu %lu %lu %lu %lu",
                               &out.user, &out.nice, &out.system, &out.idle,
                               &out.iowait, &out.irq, &out.softirq, &out.steal);
    return matched >= 4; // require at least user/nice/system/idle
}

bool CpuMonitor::sample() noexcept {
    int fd = ::open(kProcStatPath, O_RDONLY);
    if (fd < 0) {
        return false;
    }

    std::size_t totalBytesRead = 0;
    while (totalBytesRead < readBuffer_.size() - 1) {
        const ssize_t n = ::read(fd, readBuffer_.data() + totalBytesRead,
                                 readBuffer_.size() - 1 - totalBytesRead);
        if (n < 0) {
            ::close(fd);
            return false;
        }
        if (n == 0) {
            break; // EOF
        }
        totalBytesRead += static_cast<std::size_t>(n);
    }
    ::close(fd);

    if (totalBytesRead == 0) {
        return false;
    }
    readBuffer_[totalBytesRead] = '\0';

    std::size_t threadLinesFound = 0;
    char* cursor = readBuffer_.data();
    while (*cursor != '\0') {
        char* lineStart = cursor;
        char* newline = std::strchr(cursor, '\n');
        if (newline != nullptr) {
            *newline = '\0';
            cursor = newline + 1;
        } else {
            cursor += std::strlen(cursor);
        }

        if (std::strncmp(lineStart, "cpu", 3) == 0) {
            CpuTimes times{};
            if (parseLine(lineStart, times)) {
                const bool isAggregate =
                    std::isdigit(static_cast<unsigned char>(lineStart[3])) == 0;
                const std::size_t idx = isAggregate ? 0 : (threadLinesFound + 1);
                if (idx < currentThreads_.size()) {
                    currentThreads_[idx] = times;
                }
                if (!isAggregate) {
                    ++threadLinesFound;
                }
            }
        } else if (threadLinesFound >= threadCount_) {
            break; // all "cpu*" lines have been consumed
        }

        if (newline == nullptr) {
            break;
        }
    }

    // Reset current physical core counters
    for (std::size_t c = 1; c <= physicalCoreCount_; ++c) {
        currentCores_[c] = CpuTimes{};
    }

    // Aggregate thread counters into physical core counters
    for (std::size_t i = 0; i < threadCount_; ++i) {
        const std::size_t coreIdx = threadToCoreMap_[i];
        if (coreIdx < physicalCoreCount_) {
            currentCores_[coreIdx + 1] += currentThreads_[i + 1];
        }
    }

    // Compute thread load percentages (index 0 is total/aggregate)
    for (std::size_t i = 0; i < currentThreads_.size(); ++i) {
        threadLoadPercent_[i] = computeLoadPercent(previousThreads_[i], currentThreads_[i]);
    }

    // Compute physical core load percentages (index 1..physicalCoreCount_)
    for (std::size_t c = 1; c <= physicalCoreCount_; ++c) {
        physicalCoreLoadPercent_[c] = computeLoadPercent(previousCores_[c], currentCores_[c]);
    }

    previousThreads_ = currentThreads_;
    previousCores_ = currentCores_;
    return true;
}

double CpuMonitor::threadLoadPercent(std::size_t threadIndex) const {
    return threadLoadPercent_.at(threadIndex + 1);
}

double CpuMonitor::physicalCoreLoadPercent(std::size_t coreIndex) const {
    return physicalCoreLoadPercent_.at(coreIndex + 1);
}

double CpuMonitor::totalLoadPercent() const noexcept {
    return threadLoadPercent_[0];
}

std::size_t CpuMonitor::threadToPhysicalCore(std::size_t threadIndex) const {
    return threadToCoreMap_.at(threadIndex);
}

} // namespace cpumon
