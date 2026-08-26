# CPU Load Monitor

A POSIX command-line application that monitors per-core CPU load and
prints it to stdout on request. Optionally, it can also append a
snapshot of the load to a file every N seconds.

See `DESIGN_DECISIONS.md` for the reasoning behind every ambiguous
requirement in the original spec.

## Requirements

- Linux (reads `/proc/stat`; see DESIGN_DECISIONS.md for why)
- A C++17 compiler (tested with g++ 13)
- POSIX threads (`-lpthread`)
- Bazel (optional — a plain `g++` command also works, see below)

## Building

### With g++ (no build system required)

```bash
g++ -std=c++17 -Wall -Wextra -O2 -pthread \
    src/main.cpp src/app.cpp src/cpu_monitor.cpp \
    -o cpu_load_monitor
```

### With Bazel

```bash
bazel build //:cpu_load_monitor
bazel-bin/cpu_load_monitor
```

### Running the tests

```bash
# g++
g++ -std=c++17 -Wall -Wextra -O2 -pthread \
    test/cpu_monitor_test.cpp src/cpu_monitor.cpp -o cpu_monitor_test
./cpu_monitor_test

# Bazel
bazel test //:cpu_monitor_test
```

## Usage

```bash
# Interactive monitor in default logical threads mode (Thread 0..N-1):
./cpu_load_monitor

# Interactive monitor in physical cores mode (Core 0..M-1):
./cpu_load_monitor -c
# or
./cpu_load_monitor --mode cores

# Also append a snapshot to monitor.log every 3 seconds:
./cpu_load_monitor -i 3 -o monitor.log

# Specify custom file for anomaly logging (e.g. load > 100%):
./cpu_load_monitor -i 1 -o monitor.log -a custom_anomalies.log
```

Once running, the application accepts single-character commands on
stdin:

| Command | Effect                                                |
|---------|-------------------------------------------------------|
| `p`     | Print current CPU load in active mode to stdout       |
| `t`     | Switch to logical threads mode (SMT) and print load   |
| `c`     | Switch to physical cores mode and print load          |
| `q`     | Quit                                                  |

Example session:

```
$ ./cpu_load_monitor
CPU Load Monitor running.
  - Logical threads: 16
  - Physical cores:  8
  - Active mode:     Threads
Commands: [p] print, [t] threads mode, [c] cores mode, [q] quit
> p
---- CPU load (Logical Threads: 16) ----
Total: 12.34%
Thread 0: 5.10%
Thread 1: 42.80%
...
> c
---- CPU load (Physical Cores: 8) ----
Total: 12.34%
Core 0: 23.95%
Core 1: 10.40%
...
> q
```

## Project layout

```
.
├── WORKSPACE                 Bazel workspace root
├── BUILD                     Bazel targets (library, binary, test)
├── src/
│   ├── main.cpp               Entry point
│   ├── app.h / app.cpp        Init/Run state machine, CLI parsing, I/O
│   ├── cpu_monitor.h / .cpp   /proc/stat reading & per-core load math
│   └── file_descriptor.h      RAII wrapper for a POSIX file descriptor
├── test/
│   └── cpu_monitor_test.cpp   Dependency-free sanity tests
├── DESIGN_DECISIONS.md        Assumptions & justifications
└── README.md                  This file
```
