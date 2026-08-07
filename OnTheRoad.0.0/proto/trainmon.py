#!/usr/bin/env python3
"""
Progress bar for a neural_train.py run, driven off its log file.

Reads rather than wraps, so it attaches to a run already in flight and costs
the training process nothing.

    python3 trainmon.py <logfile>            live bar, redraws in place
    python3 trainmon.py <logfile> --events   one line per update, for piping

Rate is measured from the epochs actually seen, so the ETA reflects the machine
the job is on rather than an assumption. Data-generation time is excluded --
it is a fixed prologue and counting it drags the per-epoch rate.
"""

import argparse
import os
import re
import sys
import time

EPOCH = re.compile(r"epoch\s+(\d+)\s+train\s+(\S+)\s+val\s+(\S+)")
SEGS = re.compile(r"(\d+) segments of .*?([\d.]+) s of audio\s+(\d+) s")
DONE = re.compile(r"best val MSE (\S+)")
BLOCK = "█"
LIGHT = "░"


def proc_elapsed(pattern="neural_train.py"):
    """Seconds since the training process started, from /proc. Used only to
    seed the rate when the watcher attaches to a run already in progress."""
    try:
        up = float(open("/proc/uptime").read().split()[0])
        hz = os.sysconf("SC_CLK_TCK")
    except (OSError, ValueError):
        return None
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            with open("/proc/%s/cmdline" % pid, "rb") as f:
                if pattern.encode() not in f.read():
                    continue
            with open("/proc/%s/stat" % pid) as f:
                # field 22 is starttime; skip comm, which may contain spaces
                fields = f.read().rsplit(")", 1)[1].split()
            return up - float(fields[19]) / hz
        except (OSError, IndexError, ValueError):
            continue
    return None


def hms(s):
    s = int(max(0, s))
    if s >= 3600:
        return "%dh%02dm" % (s // 3600, (s % 3600) // 60)
    if s >= 60:
        return "%dm%02ds" % (s // 60, s % 60)
    return "%ds" % s


def bar(frac, width=30):
    n = int(round(frac * width))
    return BLOCK * n + LIGHT * (width - n)


def render(ep, total, val, rate, gen_done, width=30):
    frac = (ep + 1) / total
    left = (total - ep - 1) * rate if rate else 0
    return ("[%s] %3.0f%%  epoch %d/%d   val %s   %s/ep   eta %s"
            % (bar(frac, width), 100 * frac, ep + 1, total, val,
               hms(rate) if rate else "  ?", hms(left) if rate else " ?"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--total", type=int, default=60, help="total epochs")
    ap.add_argument("--events", action="store_true",
                    help="one line per update instead of an in-place bar")
    ap.add_argument("--poll", type=float, default=5.0)
    a = ap.parse_args()

    seen = {}
    t_first = None
    ep_first = None
    primed = False
    gen_done = None
    last_drawn = -1
    tty = sys.stdout.isatty() and not a.events

    while True:
        try:
            txt = open(a.log).read()
        except OSError:
            time.sleep(a.poll)
            continue

        m = SEGS.search(txt)
        if m and gen_done is None:
            gen_done = float(m.group(3))
            line = ("  data: %s segments, %s s of audio, generated in %s"
                    % (m.group(1), m.group(2), hms(gen_done)))
            if a.events:
                print(line, flush=True)
            elif tty:
                print(line)

        # The first read backfills whatever is already in the log. Those all
        # arrive at once, so timing them would put the rate at ~0 -- the clock
        # only starts on epochs this watcher actually waits for.
        for mm in EPOCH.finditer(txt):
            ep = int(mm.group(1))
            if ep not in seen:
                seen[ep] = (mm.group(3), time.time())
                if primed and t_first is None:
                    t_first, ep_first = time.time(), ep
        if not primed:
            primed = True
            ep_first = max(seen) if seen else None

        if seen:
            ep = max(seen)
            val, _ = seen[ep]
            # rate from the span actually observed by this watcher
            rate = None
            if t_first is not None and ep_first is not None and ep > ep_first:
                rate = (seen[ep][1] - t_first) / (ep - ep_first)
            else:
                # Attached mid-run, only one epoch seen so far: take the rate
                # from the process's own elapsed time less the generation
                # prologue, so the bar is useful immediately instead of after
                # two more epochs.
                el = proc_elapsed()
                if el is not None and gen_done is not None and ep > 0:
                    rate = (el - gen_done) / (ep + 1)
            if ep != last_drawn:
                s = render(ep, a.total, val, rate, gen_done)
                if tty:
                    sys.stdout.write("\r" + s + " " * 6)
                    sys.stdout.flush()
                else:
                    print(s, flush=True)
                last_drawn = ep

        d = DONE.search(txt)
        if d:
            if tty:
                sys.stdout.write("\r" + bar(1.0) + " 100%%  done, best val MSE %s"
                                 % d.group(1) + " " * 20 + "\n")
            else:
                print("[%s] 100%%  done, best val MSE %s" % (bar(1.0), d.group(1)),
                      flush=True)
            return 0

        time.sleep(a.poll)


if __name__ == "__main__":
    sys.exit(main())
