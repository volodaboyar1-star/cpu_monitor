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
//
// Init state (the constructor):
//   - parses CLI arguments
//   - queries the number of CPU execution threads (sysconf)
//   - constructs the CpuMonitor, sizing all buffers to match hardware
//   - if periodic file logging was requested, opens the output file
//   - pre-allocates line-formatting buffer
//   All dynamic allocation happens here. On success, state_ becomes AppState::Run automatically.
//
// Run state (run()):
//   - starts the periodic-logging thread, if enabled
//   - reads commands from stdin in a loop:
//       'p' prints current load in active mode
//       't' switches to thread-level monitoring and prints load
//       'c' switches to physical-core-level monitoring and prints load
//       'q' quits
//   - the periodic-logging thread independently wakes up every N
//     seconds and appends a snapshot to the output file
//   Neither the command loop nor the periodic-logging thread performs
//   any dynamic allocation in steady state: load lines are formatted
//   with snprintf into a pre-sized buffer and emitted with write(2).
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

    AppState state_;
    CliOptions options_;
    MonitorMode currentMode_;
    std::size_t threadCount_;

    CpuMonitor monitor_;
    std::mutex monitorMutex_; // guards monitor_ across the main and logger threads

    FileDescriptor outputFd_;  // opened in Init, only if periodic logging is enabled

    std::thread loggerThread_;
    std::mutex cvMutex_;
    std::condition_variable stopCv_;
    std::atomic<bool> stopRequested_{false};

    // Fixed-capacity scratch buffer sized in Init, reused (never reallocated)
    // by both printLoadToStdout() and writeSnapshotToFile().
    std::vector<char> lineBuffer_;
};

} // namespace cpumon
