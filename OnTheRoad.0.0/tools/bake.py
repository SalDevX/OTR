#!/usr/bin/env python3
"""Read a component tuning back out of a REAPER project and bake it into the
source as the new stock values.

REAPER writes LV2 control ports into the .RPP by symbol, as `P sym val ...`,
so a tuning dialled in by ear is already saved in the project -- nothing has
to be exported from the plugin.

    tools/bake.py ~/Sessions/mine.RPP           # show what would change
    tools/bake.py ~/Sessions/mine.RPP --apply   # write it into the source

--apply rewrites the stock values in ts.h and otr.c, the DEF[] fallbacks, and
the lv2:default of each port, so a freshly inserted plugin comes up on the
tuned circuit.
"""
import re, sys, os, shutil

URI = "urn:saldev:ontheroad_v0"
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# symbol -> (file, C identifier, scale to SI, printf format)
MAP = [
    ("rf_k",      "ts.h",  "TS_RF",    1e3,   "%ge3"),
    ("rdrv_k",    "ts.h",  "TS_RDRV",  1e3,   "%ge3"),
    ("r4_k",      "ts.h",  "TS_R4",    1e3,   "%ge3"),
    ("c3_nf",     "ts.h",  "TS_C3",    1e-9,  "%ge-9"),
    ("c4_pf",     "ts.h",  "TS_C4",    1e-12, "%ge-12"),
    ("r8_k",      "ts.h",  "TS_R8",    1e3,   "%ge3"),
    ("c5_nf",     "ts.h",  "TS_C5",    1e-9,  "%ge-9"),
    ("d_is_na",   "ts.h",  "TS_IS",    1e-9,  "%ge-9"),
    ("d_n",       "ts.h",  "TS_NEM",   1.0,   "%g"),
    ("op_rail",   "ts.h",  "OP_VRAIL", 1.0,   "%g"),
    ("rt_k",      "otr.c", "RT_VAL",   1e3,   "%ge3"),
    ("rb_k",      "otr.c", "RB_VAL",   1e3,   "%ge3"),
    ("rm_k",      "otr.c", "RM_10K",   1e3,   "%ge3"),
    ("rs_k",      "otr.c", "RS_VAL",   1e3,   "%ge3"),
    ("c1_pf",     "otr.c", "C1_VAL",   1e-12, "%ge-12"),
    ("c2_nf",     "otr.c", "C2_VAL",   1e-9,  "%ge-9"),
    ("c3f_nf",    "otr.c", "C3_VAL",   1e-9,  "%ge-9"),
]
# op-amp gbw/slew are stored as the elements they imply, not directly
DERIVED = ("op_gbw_mhz", "op_slew")
ORDER = [m[0] for m in MAP[:9]] + list(DERIVED) + ["op_rail"] + [m[0] for m in MAP[10:]]

STOCK = dict(rf_k=51, rdrv_k=500, r4_k=4.7, c3_nf=47, c4_pf=51, r8_k=1, c5_nf=47,
             d_is_na=2.52, d_n=1.752, op_gbw_mhz=3, op_slew=1, op_rail=3.5,
             rt_k=250, rb_k=250, rm_k=10, rs_k=100, c1_pf=250, c2_nf=100, c3f_nf=47)
UNIT = dict(rf_k="k", rdrv_k="k", r4_k="k", c3_nf="nF", c4_pf="pF", r8_k="k",
            c5_nf="nF", d_is_na="nA", d_n="", op_gbw_mhz="MHz", op_slew="V/us",
            op_rail="V", rt_k="k", rb_k="k", rm_k="k", rs_k="k", c1_pf="pF",
            c2_nf="nF", c3f_nf="nF")


def instances(rpp):
    """Every OnTheRoad instance in the project, as {symbol: value}.

    The block nests -- <IN_PINS>, <OUT_PINS> and <STATE> each contribute a
    closing '>' of their own -- so the end of the plugin has to be found by
    tracking depth. Treating the first '>' as the end silently returned no
    parameters at all for any real project or FX chain.
    """
    out, cur, depth = [], None, 0
    for line in open(rpp, errors="replace"):
        st = line.strip()
        if cur is None:
            if st.startswith("<LV2") and URI in st:
                cur, depth = {}, 1
            continue
        if st.startswith("<"):
            depth += 1
        elif st == ">":
            depth -= 1
            if depth == 0:
                if cur:
                    out.append(cur)
                cur = None
            continue
        if depth == 1 and st.startswith("P "):
            tok = st[2:].split()
            for i in range(0, len(tok) - 1, 2):
                try:
                    cur[tok[i]] = float(tok[i + 1])
                except ValueError:
                    pass
    return out


def sub(path, pat, new, why=None):
    p = os.path.join(HERE, path)
    s = open(p).read()
    s2, n = re.subn(pat, new, s, count=1)
    if n != 1:
        raise SystemExit("bake: pattern not found in %s: %s" % (path, pat))
    open(p, "w").write(s2)


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    rpp = os.path.expanduser(sys.argv[1])
    apply_ = "--apply" in sys.argv
    got = instances(rpp)
    if not got:
        raise SystemExit("bake: no %s instance found in %s" % (URI, rpp))
    which = 0
    for a in sys.argv:
        if a.startswith("--instance="):
            which = int(a.split("=")[1])
    if len(got) > 1:
        print("  %d instances found; using #%d (--instance=N to pick)\n" % (len(got), which))
    v = got[which]

    missing = [s for s in ORDER if s not in v]
    if missing:
        print("  note: not in the project, keeping stock: %s\n" % ", ".join(missing))

    print("  %-11s %12s %12s   %s" % ("component", "stock", "yours", ""))
    changed = {}
    for s in ORDER:
        val = v.get(s, STOCK[s])
        mark = ""
        if abs(val - STOCK[s]) > 1e-9 * max(1.0, abs(STOCK[s])):
            changed[s] = val
            mark = "  <-- changed"
        print("  %-11s %12g %12g %-4s%s" % (s, STOCK[s], val, UNIT[s], mark))

    if not changed:
        print("\n  nothing differs from stock.")
        return
    if not apply_:
        print("\n  %d changed. Re-run with --apply to bake them in." % len(changed))
        return

    for f in ("ts.h", "otr.c", "OnTheRoad_v0.ttl"):
        shutil.copy(os.path.join(HERE, f), os.path.join(HERE, f + ".prebake"))

    for sym, path, ident, scale, fmt in MAP:
        val = v.get(sym, STOCK[sym]) * scale
        lit = (fmt % (val / scale)) if "e" in fmt else (fmt % val)
        sub(path, r"(#define\s+%s\s+)\S+" % ident, lambda m: m.group(1) + lit)

    # op-amp: the controls are GBW and slew, the model holds Cc and Ilim
    gbw = v.get("op_gbw_mhz", STOCK["op_gbw_mhz"]) * 1e6
    slew = v.get("op_slew", STOCK["op_slew"])
    cc = 1.0e-3 / (2 * 3.14159265358979 * gbw)
    sub("ts.h", r"(#define\s+OP_CC\s+)\S+",   lambda m: m.group(1) + "%.6ge-12" % (cc * 1e12))
    sub("ts.h", r"(#define\s+OP_ILIM\s+)\S+", lambda m: m.group(1) + "%.6ge-6" % (slew * 1e6 * cc * 1e6))

    # DEF[] fallbacks used when a host leaves a port unconnected.
    # "%g" alone yields things like `47f`, which is not a C float literal.
    def cf(x):
        t = "%.9g" % x
        return t + ("f" if ("." in t or "e" in t) else ".0f")
    defs = ", ".join(cf(v.get(s, STOCK[s])) for s in ORDER)
    sub("otr.c", r"(static const float DEF\[N_TWEAK\] = \{)[^}]*(\})",
        lambda m: m.group(1) + "\n        " + defs + "\n    " + m.group(2))

    # and the port defaults, so a fresh instance comes up tuned
    t = open(os.path.join(HERE, "OnTheRoad_v0.ttl")).read()
    for s in ORDER:
        t = re.sub(r'(lv2:symbol "%s" ;[^\]]*?lv2:default )[-\d.eE+]+' % s,
                   lambda m: m.group(1) + "%g" % v.get(s, STOCK[s]), t, count=1)
    open(os.path.join(HERE, "OnTheRoad_v0.ttl"), "w").write(t)

    print("\n  baked %d values into ts.h, otr.c and the .ttl "
          "(originals kept as *.prebake)" % len(changed))
    print("  now: make install, then fully restart REAPER")


main()
