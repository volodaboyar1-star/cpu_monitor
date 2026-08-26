#!/usr/bin/env python3
"""
Dynamic chaotic CPU load generator for testing cpu_load_monitor.
Generates realistic fluctuating workloads across all CPU threads.
"""
import math
import multiprocessing as mp
import os
import random
import signal
import sys
import time

def worker(core_idx, stop_flag):
    try:
        os.sched_setaffinity(0, {core_idx})
    except (AttributeError, OSError):
        pass

    while not stop_flag.value:
        target_pct = random.choice([0, 15, 30, 50, 70, 85, 100])
        phase_duration = random.uniform(1.5, 4.0)
        phase_start = time.time()

        if target_pct == 0:
            time.sleep(phase_duration)
            continue

        while time.time() - phase_start < phase_duration and not stop_flag.value:
            cycle_start = time.time()
            busy_time = 0.05 * (target_pct / 100.0)
            sleep_time = 0.05 * (1.0 - target_pct / 100.0)

            while time.time() - cycle_start < busy_time:
                _ = math.sin(12345.67) * math.cos(76543.21)

            if sleep_time > 0.001:
                time.sleep(sleep_time)

def main():
    num_cpus = os.cpu_count() or 1
    print(f"=== Chaotic CPU Load Generator ({num_cpus} threads) ===")
    print("Generating fluctuating loads per core (0% .. 100%)...")
    print("Press Ctrl+C to stop.\n")

    stop_flag = mp.Value('b', False)
    processes = []

    for i in range(num_cpus):
        p = mp.Process(target=worker, args=(i, stop_flag))
        p.start()
        processes.append(p)

    def shutdown(sig=None, frame=None):
        print("\nStopping chaotic load generator...")
        stop_flag.value = True
        for p in processes:
            p.join(timeout=0.5)
            if p.is_alive():
                p.terminate()
        sys.exit(0)

    signal.signal(signal.SIGINT, shutdown)
    signal.signal(signal.SIGTERM, shutdown)

    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        shutdown()

if __name__ == '__main__':
    main()
