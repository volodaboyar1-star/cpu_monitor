# Design Decisions

The original task description leaves several points open ("If something
is unclear, make your own decision"). This document lists each of
those points and the decision taken, with justification.

## 1. Source of CPU load data (POSIX vs. `/proc/stat`)

**Ambiguity:** requirement #5 says "Use POSIX-compliant APIs only," but
POSIX itself defines no API for querying per-core CPU load or even the
number of CPU cores directly — `sysconf(_SC_NPROCESSORS_ONLN)` (used
here for core count) is a common POSIX/SUSv4 extension, but per-core
*load* has no standard cross-UNIX interface at all.

**Decision:** read `/proc/stat`, which is a Linux-specific (procfs)
interface, not a POSIX one. This is the de facto standard mechanism
every Linux tool (`top`, `mpstat`, `htop`) uses for exactly this
purpose, and no portable alternative exists.

**Justification:** given the requirement to report *per-core* load, and
that POSIX has no such facility, `/proc/stat` is the best available
option on the (implicitly Linux) target platform. All other OS
interactions — file descriptors, `read`/`write`/`open`/`close`,
`sysconf` — are standard POSIX calls, so the spirit of requirement #5
(avoid vendor-specific frameworks, third-party libraries, or
non-standard OS abstractions) is honored everywhere except this one
unavoidable point, which is called out explicitly here rather than
silently assumed.

## 2. Threading primitives: `std::thread`/`std::mutex` vs. raw `pthread_*`

**Decision:** use the C++ standard library's threading facilities
(`std::thread`, `std::mutex`, `std::condition_variable`) rather than
calling `pthread_create`/`pthread_mutex_t` directly.

**Justification:** on POSIX systems, libstdc++ and libc++ implement
`std::thread` etc. directly on top of `pthreads`; no non-POSIX
mechanism is introduced. Using the standard wrappers gives correct
RAII behavior (join-on-destruction patterns, exception safety) for
free and is idiomatic C++17, per requirement #6/#7, without giving up
POSIX compliance underneath.

## 3. What "by request" means for printing CPU load (requirement #4)

**Ambiguity:** the spec does not say how a "request" is delivered —
candidates include a signal (e.g. `SIGUSR1`), a named pipe, a socket,
or plain interactive stdin input.

**Decision:** implement "request" as a simple interactive command loop
read from stdin: typing `p` (+ Enter) prints a snapshot to stdout;
typing `q` quits.

**Justification:** this is the simplest mechanism consistent with
"CMD line application" (requirement #1), needs no additional IPC
mechanism or documentation for the caller, and is trivial to script
(e.g. `echo p | ./cpu_load_monitor`) for automated use if needed. A
signal-based design was considered but rejected as a default because
it is less discoverable and harder to demonstrate/test interactively;
the codebase is small enough that swapping in a signal handler later
would be a small, isolated change.

## 4. Two states, Init → Run, and the "no dynamic allocation in Run" rule

**Interpretation:** `Application`'s constructor *is* the Init state:
it parses arguments, queries the core count, constructs `CpuMonitor`
(which allocates all of its per-core vectors and its `/proc/stat`
scratch buffer up front), sizes the shared line-formatting buffer, and
opens the output file if periodic logging was requested. When the
constructor returns successfully, the object is by definition in the
Run state ("Application moves to the Run state automatically when the
Init state finishes").

**Steady-state Run behavior performs no heap allocation:**
- `CpuMonitor::sample()` only overwrites already-sized `std::vector`
  elements; it never calls `resize`/`push_back`/`new`.
- Report lines (both the interactive stdout report and the periodic
  file snapshot) are formatted with `snprintf` into a `std::vector<char>`
  buffer sized once in Init, then emitted with `write(2)` — no
  `std::string` concatenation, no `std::ostringstream`.
- The interactive command loop reads into a fixed-size stack buffer
  (`char cmdBuf[64]`).

**One acknowledged exception:** starting the periodic-logging
`std::thread` happens at the very beginning of `run()`, i.e. at the
Init→Run boundary, and the OS necessarily performs a one-time
allocation for the new thread's stack. This is treated as part of the
state transition itself rather than steady-state Run behavior — it
happens exactly once, not repeatedly — and is called out here rather
than glossed over. An alternative would be to spawn the thread inside
the constructor (still "Init," strictly), but starting it before the
Run-state command loop begins was judged clearer and safer (it avoids
the logger thread touching `CpuMonitor` before the object is fully
constructed).

## 5. Periodic file logging arguments & behavior (nice-to-have #2)

**Decision:** two named flags, `--interval N` (seconds) and `--output
FILE`, which must be supplied together or not at all. `--interval` must
be a positive integer.

**Justification:** named flags are self-documenting and order
independent, unlike positional arguments, and make the "both or
neither" constraint easy to validate with a clear error message. The
output file is opened once, in Init, with `O_CREAT | O_APPEND` so
re-running the tool does not clobber earlier data.

**Logging Mode Rules:**
- If an explicit mode flag (`-c` / `--cores` or `-t` / `--threads`) is passed at launch, periodic file logging is fixed strictly to that requested mode.
- If no mode flag is passed at launch, periodic file logging dynamically follows the active interactive mode selected in the console (`currentMode_`).

**Real-time I/O Flushing:**
To ensure zero-latency log visibility in external tools and editors, every file write is followed by `fdatasync(2)`, instantly flushing OS page cache buffers without extra heap allocation.

## 6. RAII usage (requirement #7)

- `FileDescriptor` (`src/file_descriptor.h`) wraps the POSIX file
  descriptor for the (optional) output file; it closes the descriptor
  in its destructor and is move-only so ownership is never ambiguous.
- `std::lock_guard`/`std::unique_lock` guard every access to the
  shared `CpuMonitor` instance from both the main thread and the
  periodic-logger thread.
- The periodic-logger `std::thread` is joined in `Application`'s
  destructor, guaranteeing the background thread is never leaked or
  left running past the `Application` object's lifetime.
- `CpuMonitor` itself manages its own buffers via `std::vector`,
  requiring no manual `new`/`delete`.

## 7. Build system (nice-to-have #1)

A classic Bazel project is provided with three targets: `//:cpu_monitor_lib`
(library), `//:cpu_load_monitor` (binary), and `//:cpu_monitor_test` (test).
No external dependencies are declared, so `bazel build //:cpu_load_monitor`
works offline. A plain `g++` command is also documented in `README.md` for
environments without Bazel installed.

**Verification:** Build targets and automated unit tests (`//:cpu_monitor_test`)
were fully verified and executed under WSL (Ubuntu) using both standard `g++` (C++17)
and `Bazel`.

## 8. Publishing to GitHub

The task states "the final solution must be downloaded at GitHub." I
have no ability to create repositories or push code on your behalf
(no GitHub credentials, and no network access to git hosting from this
environment). The complete project is provided to you as files; to
publish it yourself:

```bash
cd cpu_load_monitor
git init
git add .
git commit -m "CPU load monitor: initial implementation"
git branch -M main
git remote add origin https://github.com/<your-username>/<your-repo>.git
git push -u origin main
```
