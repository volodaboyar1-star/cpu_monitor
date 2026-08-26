#include "app.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include <fcntl.h>
#include <unistd.h>

namespace cpumon {

namespace {

std::size_t queryCoreCount() {
    const long n = ::sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 0) {
        throw std::runtime_error("Unable to determine the number of CPU cores via sysconf");
    }
    return static_cast<std::size_t>(n);
}

constexpr std::size_t kBytesPerCoreLine = 64;
constexpr std::size_t kHeaderBytes = 256;

} // namespace

void printUsage(const char* programName) {
    std::cout
        << "Usage: " << programName << " [-m threads|cores] [-i N -o FILE] [-a ANOMALY_FILE]\n\n"
        << "CPU load monitor (supporting logical threads and physical cores).\n\n"
        << "Options:\n"
        << "  -m, --mode MODE            Monitoring mode: 'threads' (default) or 'cores'.\n"
        << "  -t, --threads              Alias for --mode threads.\n"
        << "  -c, --cores                Alias for --mode cores.\n"
        << "  -i, --interval N           Write a load snapshot to FILE every N seconds.\n"
        << "  -o, --output FILE          File to append periodic snapshots to.\n"
        << "                             --interval and --output must be given together.\n"
        << "  -a, --anomaly-output FILE  File to write anomaly snapshots to (default: anomalies.log).\n"
        << "  -h, --help                 Show this help text and exit.\n\n"
        << "Interactive commands (while running):\n"
        << "  p   print current CPU load (in active mode)\n"
        << "  t   switch to logical threads mode and print load\n"
        << "  c   switch to physical cores mode and print load\n"
        << "  q   quit\n";
}

CliOptions parseCliOptions(int argc, char** argv) {
    CliOptions opts;
    bool haveInterval = false;
    bool haveOutput = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];

        if (arg == "-h" || arg == "--help") {
            printUsage(argv[0]);
            std::exit(EXIT_SUCCESS);
        } else if (arg == "--mode" || arg == "-m") {
            if (i + 1 >= argc) {
                throw std::invalid_argument("--mode requires a value ('threads' or 'cores')");
            }
            const std::string_view modeStr = argv[++i];
            if (modeStr == "threads" || modeStr == "thread") {
                opts.mode = MonitorMode::Threads;
            } else if (modeStr == "cores" || modeStr == "core") {
                opts.mode = MonitorMode::Cores;
            } else {
                throw std::invalid_argument("Invalid --mode value. Expected 'threads' or 'cores'");
            }
            opts.explicitModeSpecified = true;
        } else if (arg == "--threads" || arg == "-t") {
            opts.mode = MonitorMode::Threads;
            opts.explicitModeSpecified = true;
        } else if (arg == "--cores" || arg == "-c") {
            opts.mode = MonitorMode::Cores;
            opts.explicitModeSpecified = true;
        } else if (arg == "--interval" || arg == "-i") {
            if (i + 1 >= argc) {
                throw std::invalid_argument("--interval requires a value");
            }
            char* end = nullptr;
            const long value = std::strtol(argv[++i], &end, 10);
            if (end == argv[i] || *end != '\0' || value <= 0) {
                throw std::invalid_argument("--interval must be a positive integer");
            }
            opts.intervalSeconds = static_cast<unsigned>(value);
            haveInterval = true;
        } else if (arg == "--output" || arg == "-o") {
            if (i + 1 >= argc) {
                throw std::invalid_argument("--output requires a file path");
            }
            opts.outputFilePath = argv[++i];
            haveOutput = true;
        } else if (arg == "--anomaly-output" || arg == "-a") {
            if (i + 1 >= argc) {
                throw std::invalid_argument("--anomaly-output requires a file path");
            }
            opts.anomalyFilePath = argv[++i];
        } else {
            throw std::invalid_argument("Unknown or malformed argument: " + std::string(arg));
        }
    }

    if (haveInterval != haveOutput) {
        throw std::invalid_argument("--interval and --output must be provided together");
    }

    opts.periodicLoggingEnabled = haveInterval && haveOutput;
    return opts;
}

Application::Application(int argc, char** argv)
    : state_(AppState::Init),
      options_(parseCliOptions(argc, argv)),
      currentMode_(options_.mode),
      threadCount_(queryCoreCount()),
      monitor_(threadCount_) {
    lineBuffer_.assign(threadCount_ * kBytesPerCoreLine + kHeaderBytes, '\0');
    anomalyBuffer_.assign(threadCount_ * kBytesPerCoreLine + kHeaderBytes, '\0');

    if (options_.periodicLoggingEnabled) {
        const int fd = ::open(options_.outputFilePath.c_str(),
                               O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd < 0) {
            throw std::runtime_error("Failed to open output file: " + options_.outputFilePath);
        }
        outputFd_ = FileDescriptor(fd);
    }

    if (!options_.anomalyFilePath.empty()) {
        const int aFd = ::open(options_.anomalyFilePath.c_str(),
                               O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (aFd >= 0) {
            anomalyFd_ = FileDescriptor(aFd);
        }
    }

    // Init is finished: move to Run automatically.
    state_ = AppState::Run;
}

Application::~Application() {
    stopRequested_.store(true, std::memory_order_relaxed);
    stopCv_.notify_all();
    if (loggerThread_.joinable()) {
        loggerThread_.join();
    }
}

int Application::run() {
    if (options_.periodicLoggingEnabled) {
        loggerThread_ = std::thread(&Application::periodicLoggerThreadFunc, this);
    }

    std::cout << "CPU Load Monitor running.\n"
              << "  - Logical threads: " << threadCount_ << "\n"
              << "  - Physical cores:  " << monitor_.physicalCoreCount() << "\n"
              << "  - Active mode:     "
              << (currentMode_.load() == MonitorMode::Threads ? "Threads" : "Physical Cores") << "\n";
    if (options_.periodicLoggingEnabled) {
        std::cout << "Logging a snapshot every " << options_.intervalSeconds
                  << "s to '" << options_.outputFilePath << "'.\n";
    }
    std::cout << "Commands: [p] print, [t] threads mode, [c] cores mode, [q] quit\n> " << std::flush;

    char cmdBuf[64];
    bool shouldQuit = false;
    while (!shouldQuit) {
        const ssize_t n = ::read(STDIN_FILENO, cmdBuf, sizeof(cmdBuf) - 1);
        if (n <= 0) {
            break; // EOF or error on stdin: shut down
        }
        cmdBuf[n] = '\0';

        // A single read() can return several queued commands at once (piped
        // input, a fast paste, or just quick typing) -- process every
        // non-whitespace byte in this chunk as its own command instead of
        // only the first and discarding the rest.
        bool anyCommand = false;
        for (ssize_t i = 0; i < n && !shouldQuit; ++i) {
            const char command = cmdBuf[i];
            if (std::isspace(static_cast<unsigned char>(command)) != 0) {
                continue;
            }
            anyCommand = true;

            if (command == 'q' || command == 'Q') {
                shouldQuit = true;
                break;
            } else if (command == 'p' || command == 'P') {
                printLoadToStdout();
            } else if (command == 't' || command == 'T') {
                currentMode_ = MonitorMode::Threads;
                printLoadToStdout();
            } else if (command == 'c' || command == 'C') {
                currentMode_ = MonitorMode::Cores;
                printLoadToStdout();
            } else {
                std::cout << "Unknown command. Commands: [p] print, [t] threads mode, [c] cores mode, [q] quit.\n";
            }
            std::cout << "> " << std::flush;
        }
        if (!anyCommand && !shouldQuit) {
            std::cout << "> " << std::flush; // blank line: just re-print the prompt
        }
    }

    return EXIT_SUCCESS;
}

void Application::formatSnapshot(bool forStdout, MonitorMode mode, int& outLength) {
    // Must be called with monitorMutex_ already held.
    int offset = 0;

    if (forStdout) {
        if (mode == MonitorMode::Threads) {
            offset = std::snprintf(lineBuffer_.data(), lineBuffer_.size(),
                                   "---- CPU load (Logical Threads: %zu) ----\nTotal: %.2f%%\n",
                                   threadCount_, monitor_.totalLoadPercent());
            if (offset < 0 || static_cast<std::size_t>(offset) >= lineBuffer_.size()) {
                outLength = (offset > 0) ? static_cast<int>(lineBuffer_.size() - 1) : 0;
                return;
            }
            for (std::size_t i = 0; i < threadCount_; ++i) {
                const std::size_t rem = lineBuffer_.size() - static_cast<std::size_t>(offset);
                const int written = std::snprintf(
                    lineBuffer_.data() + offset, rem,
                    "Thread %zu: %.2f%%\n", i, monitor_.threadLoadPercent(i));
                if (written < 0 || static_cast<std::size_t>(written) >= rem) {
                    offset = static_cast<int>(lineBuffer_.size() - 1);
                    break;
                }
                offset += written;
            }
        } else {
            const std::size_t pCores = monitor_.physicalCoreCount();
            offset = std::snprintf(lineBuffer_.data(), lineBuffer_.size(),
                                   "---- CPU load (Physical Cores: %zu) ----\nTotal: %.2f%%\n",
                                   pCores, monitor_.totalLoadPercent());
            if (offset < 0 || static_cast<std::size_t>(offset) >= lineBuffer_.size()) {
                outLength = (offset > 0) ? static_cast<int>(lineBuffer_.size() - 1) : 0;
                return;
            }
            for (std::size_t c = 0; c < pCores; ++c) {
                const std::size_t rem = lineBuffer_.size() - static_cast<std::size_t>(offset);
                const int written = std::snprintf(
                    lineBuffer_.data() + offset, rem,
                    "Core %zu: %.2f%%\n", c, monitor_.physicalCoreLoadPercent(c));
                if (written < 0 || static_cast<std::size_t>(written) >= rem) {
                    offset = static_cast<int>(lineBuffer_.size() - 1);
                    break;
                }
                offset += written;
            }
        }
    } else {
        char timeBuf[32];
        const std::time_t now = std::time(nullptr);
        std::tm localTime{};
        ::localtime_r(&now, &localTime); // POSIX reentrant variant of localtime()
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", &localTime);

        if (mode == MonitorMode::Threads) {
            offset = std::snprintf(lineBuffer_.data(), lineBuffer_.size(), "[%s] Total: %.2f%%",
                                   timeBuf, monitor_.totalLoadPercent());
            if (offset < 0 || static_cast<std::size_t>(offset) >= lineBuffer_.size()) {
                outLength = (offset > 0) ? static_cast<int>(lineBuffer_.size() - 1) : 0;
                return;
            }
            for (std::size_t i = 0; i < threadCount_; ++i) {
                const std::size_t rem = lineBuffer_.size() - static_cast<std::size_t>(offset);
                const int written = std::snprintf(
                    lineBuffer_.data() + offset, rem,
                    " Thread%zu:%.2f%%", i, monitor_.threadLoadPercent(i));
                if (written < 0 || static_cast<std::size_t>(written) >= rem) {
                    offset = static_cast<int>(lineBuffer_.size() - 1);
                    break;
                }
                offset += written;
            }
        } else {
            const std::size_t pCores = monitor_.physicalCoreCount();
            offset = std::snprintf(lineBuffer_.data(), lineBuffer_.size(), "[%s] Total: %.2f%%",
                                   timeBuf, monitor_.totalLoadPercent());
            if (offset < 0 || static_cast<std::size_t>(offset) >= lineBuffer_.size()) {
                outLength = (offset > 0) ? static_cast<int>(lineBuffer_.size() - 1) : 0;
                return;
            }
            for (std::size_t c = 0; c < pCores; ++c) {
                const std::size_t rem = lineBuffer_.size() - static_cast<std::size_t>(offset);
                const int written = std::snprintf(
                    lineBuffer_.data() + offset, rem,
                    " Core%zu:%.2f%%", c, monitor_.physicalCoreLoadPercent(c));
                if (written < 0 || static_cast<std::size_t>(written) >= rem) {
                    offset = static_cast<int>(lineBuffer_.size() - 1);
                    break;
                }
                offset += written;
            }
        }
        if (offset > 0 && static_cast<std::size_t>(offset) < lineBuffer_.size() - 1) {
            lineBuffer_[static_cast<std::size_t>(offset)] = '\n';
            ++offset;
        }
    }

    outLength = offset;
}

void Application::checkAndWriteAnomalyLog() {
    // Must be called with monitorMutex_ already held
    bool isAnomaly = (monitor_.totalLoadPercent() > 100.0 || monitor_.totalLoadPercent() < 0.0);
    if (!isAnomaly) {
        for (std::size_t i = 0; i < threadCount_; ++i) {
            const double val = monitor_.threadLoadPercent(i);
            if (val > 100.0 || val < 0.0) {
                isAnomaly = true;
                break;
            }
        }
    }
    if (!isAnomaly) {
        const std::size_t pCores = monitor_.physicalCoreCount();
        for (std::size_t c = 0; c < pCores; ++c) {
            const double val = monitor_.physicalCoreLoadPercent(c);
            if (val > 100.0 || val < 0.0) {
                isAnomaly = true;
                break;
            }
        }
    }

    if (isAnomaly && anomalyFd_.valid()) {
        char timeBuf[32];
        const std::time_t now = std::time(nullptr);
        std::tm localTime{};
        ::localtime_r(&now, &localTime);
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%d %H:%M:%S", &localTime);

        int offset = std::snprintf(anomalyBuffer_.data(), anomalyBuffer_.size(),
                                   "[%s] [ANOMALY DETECTED] Total: %.2f%%",
                                   timeBuf, monitor_.totalLoadPercent());
        if (offset < 0 || static_cast<std::size_t>(offset) >= anomalyBuffer_.size()) {
            return;
        }

        for (std::size_t i = 0; i < threadCount_; ++i) {
            const double val = monitor_.threadLoadPercent(i);
            if (val > 100.0 || val < 0.0) {
                const std::size_t rem = anomalyBuffer_.size() - static_cast<std::size_t>(offset);
                const int written = std::snprintf(
                    anomalyBuffer_.data() + offset, rem,
                    " Thread%zu:%.2f%%", i, val);
                if (written < 0 || static_cast<std::size_t>(written) >= rem) {
                    offset = static_cast<int>(anomalyBuffer_.size() - 1);
                    break;
                }
                offset += written;
            }
        }

        const std::size_t pCores = monitor_.physicalCoreCount();
        for (std::size_t c = 0; c < pCores; ++c) {
            const double val = monitor_.physicalCoreLoadPercent(c);
            if (val > 100.0 || val < 0.0) {
                const std::size_t rem = anomalyBuffer_.size() - static_cast<std::size_t>(offset);
                const int written = std::snprintf(
                    anomalyBuffer_.data() + offset, rem,
                    " Core%zu:%.2f%%", c, val);
                if (written < 0 || static_cast<std::size_t>(written) >= rem) {
                    offset = static_cast<int>(anomalyBuffer_.size() - 1);
                    break;
                }
                offset += written;
            }
        }

        if (offset > 0 && static_cast<std::size_t>(offset) < anomalyBuffer_.size() - 1) {
            anomalyBuffer_[static_cast<std::size_t>(offset)] = '\n';
            ++offset;
        }

        if (offset > 0) {
            const ssize_t written = ::write(anomalyFd_.get(), anomalyBuffer_.data(), static_cast<std::size_t>(offset));
            if (written > 0) {
                ::fdatasync(anomalyFd_.get());
            }
        }
    }
}

void Application::printLoadToStdout() {
    std::lock_guard<std::mutex> lock(monitorMutex_);
    monitor_.sample();
    checkAndWriteAnomalyLog();

    int length = 0;
    formatSnapshot(/*forStdout=*/true, currentMode_.load(), length);
    if (length > 0) {
        const ssize_t written =
            ::write(STDOUT_FILENO, lineBuffer_.data(), static_cast<std::size_t>(length));
        if (written < 0) {
            std::cerr << "Warning: failed to write load report to stdout\n";
        }
    }
}

void Application::writeSnapshotToFile() {
    std::lock_guard<std::mutex> lock(monitorMutex_);
    monitor_.sample();
    checkAndWriteAnomalyLog();

    int length = 0;
    const MonitorMode logMode = options_.explicitModeSpecified ? options_.mode : currentMode_.load();
    formatSnapshot(/*forStdout=*/false, logMode, length);
    if (length > 0 && outputFd_.valid()) {
        const ssize_t written =
            ::write(outputFd_.get(), lineBuffer_.data(), static_cast<std::size_t>(length));
        if (written < 0) {
            std::cerr << "Warning: failed to write CPU load snapshot to output file\n";
        } else {
            ::fdatasync(outputFd_.get());
        }
    }
}

void Application::periodicLoggerThreadFunc() {
    while (!stopRequested_.load(std::memory_order_relaxed)) {
        std::unique_lock<std::mutex> cvLock(cvMutex_);
        const bool stopped = stopCv_.wait_for(
            cvLock, std::chrono::seconds(options_.intervalSeconds),
            [this] { return stopRequested_.load(std::memory_order_relaxed); });
        cvLock.unlock();

        if (stopped) {
            break; // stop was requested while waiting
        }
        writeSnapshotToFile();
    }
}

} // namespace cpumon
