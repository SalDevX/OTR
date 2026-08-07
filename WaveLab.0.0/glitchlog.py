#!/usr/bin/env python3
"""1 Hz recorder for intermittent audio glitches. Single pass over /proc, no
subprocesses -- it must not become part of the problem it is measuring.

    ./glitchlog.py            -> /tmp/glitch.csv
    ./glitchlog.py mylog.csv

Play until the crackle happens two or three times, then Ctrl-C.
Columns are % of one core unless noted.
"""
import os, sys, time

HZ = os.sysconf('SC_CLK_TCK')
OUT = sys.argv[1] if len(sys.argv) > 1 else '/tmp/glitch.csv'

def procs():
    for pid in os.listdir('/proc'):
        if pid.isdigit():
            yield pid

def stat_cpu(path):
    try:
        with open(path) as f:
            s = f.read()
        s = s[s.rfind(')') + 1:].split()
        return int(s[11]) + int(s[12])          # utime + stime
    except (OSError, IndexError, ValueError):
        return None

def comm(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return '?'

# Rescanning every pid+comm each second cost 7.7% of a core -- unacceptable in
# a tool meant to observe a realtime problem. Build the process list once every
# RESCAN seconds and only stat those in between.
RESCAN = 15
tracked = {}          # pid -> comm
reaper_pid = None
last_scan = 0.0

def rescan():
    global tracked, reaper_pid
    tracked, reaper_pid = {}, None
    for pid in procs():
        c = comm('/proc/%s/comm' % pid)
        if c == 'reaper': reaper_pid = pid
        tracked[pid] = c

prev, pctx, pirq = {}, 0, 0
tnames = {}
t0 = time.time()
hdr = ('t,reaper_main,reaper_fxwork,jackd,xorg,other,other_name,'
       'freq_mhz,pkg_c,ctxsw,irq,loadavg')
print(hdr)
f = open(OUT, 'w'); f.write(hdr + '\n'); f.flush()
print('recording to %s -- play until the crackle happens a few times, Ctrl-C' % OUT,
      file=sys.stderr)

try:
    while True:
        if time.time() - last_scan > RESCAN:
            rescan(); last_scan = time.time()

        rg = ra = jd = xd = om = 0
        oname = '-'
        if reaper_pid:
            try: tids = os.listdir('/proc/%s/task' % reaper_pid)
            except OSError: tids = []
            for tid in tids:
                v = stat_cpu('/proc/%s/task/%s/stat' % (reaper_pid, tid))
                if v is None: continue
                k = 'r' + tid
                d = v - prev.get(k, v); prev[k] = v
                if d <= 0: continue
                tc = tnames.get(tid)
                if tc is None:
                    tc = comm('/proc/%s/task/%s/comm' % (reaper_pid, tid))
                    tnames[tid] = tc
                if 'mediaafx' in tc: ra += d
                elif d > rg: rg = d
        for pid, c in tracked.items():
            if pid == reaper_pid: continue
            v = stat_cpu('/proc/%s/stat' % pid)
            if v is None: continue
            k = 'p' + pid
            d = v - prev.get(k, v); prev[k] = v
            if c == 'jackd': jd += d
            elif c == 'Xorg': xd += d
            elif d > om: om, oname = d, c

        mhz = 0.0; n = 0
        try:
            with open('/proc/cpuinfo') as cf:
                for line in cf:
                    if line.startswith('cpu MHz'):
                        mhz += float(line.split(':')[1]); n += 1
        except OSError: pass
        mhz = mhz / n if n else 0

        pkg = 0
        for z in range(6):
            try:
                if 'x86_pkg' in open('/sys/class/thermal/thermal_zone%d/type' % z).read():
                    pkg = int(open('/sys/class/thermal/thermal_zone%d/temp' % z).read()) // 1000
                    break
            except OSError: pass

        ctx = irq = 0
        try:
            with open('/proc/stat') as sf:
                for line in sf:
                    if line.startswith('ctxt'): ctx = int(line.split()[1])
                    elif line.startswith('intr'): irq = int(line.split()[1])
        except OSError: pass
        dctx, dirq = ctx - pctx, irq - pirq
        pctx, pirq = ctx, irq

        try: la = open('/proc/loadavg').read().split()[0]
        except OSError: la = '0'

        row = '%d,%d,%d,%d,%d,%d,%s,%.0f,%d,%d,%d,%s' % (
            time.time() - t0, rg * 100 // HZ, ra * 100 // HZ, jd * 100 // HZ,
            xd * 100 // HZ, om * 100 // HZ, oname, mhz, pkg,
            max(dctx, 0), max(dirq, 0), la)
        print(row); f.write(row + '\n'); f.flush()
        time.sleep(1.0)
except KeyboardInterrupt:
    print('\nstopped; %s written' % OUT, file=sys.stderr)
    f.close()
