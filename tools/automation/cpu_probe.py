"""Samples the CPU time of the game process on Linux, without a dev build.

  python3 tools/automation/cpu_probe.py [--match mgsvtpp] [--interval 1] [--duration 30] [--output cpu.csv]

CPU% is the share of one core: 100% is one core saturated, 200% two. Match is a substring of the executable name
from /proc/<pid>/cmdline or /proc/<pid>/comm, so mgsvtpp finds the game under Proton/Wine. Run it beside perf.py ab or
a release build to see what the add-on costs on Linux. Stops when the process exits or --duration (0 runs until Ctrl-C)
is reached.
"""
import argparse
import os
import signal
import sys
import time


def stop_signal(*_):
    raise KeyboardInterrupt


def process_matches(pid, match):
    if pid == os.getpid():
        return False
    # Only the process's own executable, not a wrapper that was handed the game's path as an argument.
    try:
        token = open(f"/proc/{pid}/cmdline", "rb").read().split(b"\0", 1)[0]
        name = os.path.basename(token.decode("utf-8", "replace").replace("\\", "/")).lower()
        if match.lower() in name:
            return True
    except OSError:
        return False
    try:
        name = open(f"/proc/{pid}/comm", "r", encoding="utf-8", errors="replace").read().strip().lower()
        return match.lower() in name
    except OSError:
        return False


def pids_matching(match):
    pids = []
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        pid = int(name)
        if process_matches(pid, match):
            pids.append(pid)
    return sorted(pids)


def pid_alive(pid):
    return os.path.isdir(f"/proc/{pid}")


def cpu_seconds(pid):
    try:
        data = open(f"/proc/{pid}/stat", "r", encoding="utf-8", errors="replace").read()
    except OSError:
        return 0.0
    # Fields after the comm field, whose ')' we find from the right.
    fields = data.rsplit(")", 1)[1].split()
    ticks = int(fields[11]) + int(fields[12])
    return ticks / os.sysconf("SC_CLK_TCK")


def main():
    signal.signal(signal.SIGTERM, stop_signal)
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--match", default="mgsvtpp", help="substring of the process command line or name (default: mgsvtpp)")
    parser.add_argument("--interval", type=float, default=1.0, help="seconds between samples (default: 1)")
    parser.add_argument("--duration", type=float, default=30.0, help="seconds to sample; 0 runs until Ctrl-C or the game exits")
    parser.add_argument("--output", help="write the samples to this CSV file")
    args = parser.parse_args()
    if args.interval <= 0:
        parser.error("--interval must be greater than 0")

    pids = pids_matching(args.match)
    if not pids:
        sys.exit(f"no process matches {args.match!r}")

    started = time.monotonic()
    deadline = started + args.duration if args.duration > 0 else None
    previous = {pid: cpu_seconds(pid) for pid in pids}
    previous_at = started
    samples = []
    out = open(args.output, "w", encoding="utf-8") if args.output else None
    if out:
        out.write("time_s,cpu_percent,cpu_ms,pids\n")
    print(f"matching PIDs: {' '.join(str(pid) for pid in pids)}", flush=True)

    try:
        while True:
            now = time.monotonic()
            if deadline is not None and now >= deadline:
                break
            target = min(previous_at + args.interval, deadline) if deadline is not None else previous_at + args.interval
            time.sleep(max(target - now, 0.0))
            at = time.monotonic()
            current = {pid: cpu_seconds(pid) for pid in pids}
            elapsed = at - previous_at
            cpu = sum(max(current[pid] - previous[pid], 0.0) for pid in pids)
            percent = 100.0 * cpu / elapsed if elapsed > 0 else 0.0
            line = f"{at - started:6.1f}s  {percent:6.1f}%  {cpu * 1000:7.0f} ms  {' '.join(str(pid) for pid in pids)}"
            print(line, flush=True)
            samples.append((at - started, percent, cpu * 1000))
            if out:
                out.write(f"{at - started:.3f},{percent:.1f},{cpu * 1000:.0f},{' '.join(str(pid) for pid in pids)}\n")
            previous, previous_at = current, at
            if not any(pid_alive(pid) for pid in pids):
                break
    except KeyboardInterrupt:
        pass
    finally:
        if out:
            out.close()
        if previous_at > started:
            total = previous_at - started
            cpu_total = sum(sample[2] for sample in samples)
            avg = 100.0 * (cpu_total / 1000.0) / total if total > 0 else 0.0
            print(f"summary: {total:.1f} s, {cpu_total:.0f} ms CPU, average {avg:.1f}% of one core ({avg / 100:.2f} cores), max {max((s[1] for s in samples), default=0.0):.1f}%")


if __name__ == "__main__":
    main()
