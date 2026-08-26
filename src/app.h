#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "cpu_monitor.h"
#include "file_descriptor.h"

namespace cpumon {

// Options parsed from argv exactly once, during Init.
struct CliOptions {
    bool periodicLoggingEnabled = false;
    unsigned intervalSeconds = 0;
    std::string outputFilePath;
    std::string anomalyFilePath = "anomalies.log";
    MonitorMode mode = MonitorMode::Threads;
    bool explicitModeSpecified = false;
};

// Parses argv into CliOptions.
// Throws std::invalid_argument on malformed/incomplete arguments.
// Prints usage and calls std::exit(EXIT_SUCCESS) for -h/--help.
CliOptions parseCliOptions(int argc, char** argv);

void printUsage(const char* programName);

enum class AppState { Init, Run };

// Top-level application state machine.
class Application {
public:
    Application(int argc, char** argv);
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // Runs the Run-state command loop. Returns the process exit code.
    int run();

private:
    void printLoadToStdout();
    void periodicLoggerThreadFunc();
    void writeSnapshotToFile();
    void formatSnapshot(bool forStdout, MonitorMode mode, int& outLength);
    void checkAndWriteAnomalyLog();

    AppState state_;
    CliOptions options_;
    // Written by the main thread on 't'/'c' commands, read by the periodic
    // logger thread in writeSnapshotToFile() when no explicit --mode was
    // given at launch. monitorMutex_ only guards monitor_/the format
    // buffers, not this field, so it needs its own synchronization.
    std::atomic<MonitorMode> currentMode_;
    std::size_t threadCount_;

    CpuMonitor monitor_;
    std::mutex monitorMutex_; // guards monitor_ across the main and logger threads

    FileDescriptor outputFd_;   // opened in Init, only if periodic logging is enabled
    FileDescriptor anomalyFd_;  // separate file descriptor for anomaly logging

    std::thread loggerThread_;
    std::mutex cvMutex_;
    std::condition_variable stopCv_;
    std::atomic<bool> stopRequested_{false};

    // Fixed-capacity scratch buffer sized in Init, reused (never reallocated)
    // by both printLoadToStdout() and writeSnapshotToFile().
    std::vector<char> lineBuffer_;
    std::vector<char> anomalyBuffer_;
};

} // namespace cpumon
