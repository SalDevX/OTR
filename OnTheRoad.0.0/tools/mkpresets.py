#!/usr/bin/env python3
"""Generate REAPER FX chains for the tuning presets.

The plugin name is read from the .ttl rather than written out here. REAPER
identifies an LV2 in a chain file as "LV2: <doap:name> (Mono)", and the name
contains an em dash -- typing it by hand as a hyphen produces a chain REAPER
will not match.
"""
import os, re, uuid

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
URI  = "urn:saldev:ontheroad_v0"

ttl  = open(os.path.join(HERE, "OnTheRoad_v0.ttl"), encoding="utf-8").read()
name = re.search(r'doap:name\s+"([^"]*)"', ttl).group(1)
FXNAME = "LV2: %s (Mono)" % name

SYMS = ["treble","bass","mid","level","mid_pot","drive","clip_on","real_opamp",
        "rf_k","rdrv_k","r4_k","c3_nf","c4_pf","r8_k","c5_nf","d_is_na","d_n",
        "op_gbw_mhz","op_slew","op_rail","rt_k","rb_k","rm_k","rs_k",
        "c1_pf","c2_nf","c3f_nf","scope_time","scope_src"]

COMMON = dict(rt_k=250, rb_k=250, rm_k=10, rs_k=100, c1_pf=250, c2_nf=100,
              c3f_nf=47, scope_time=4, scope_src=0, clip_on=1, real_opamp=1,
              op_slew=1, op_rail=3.5, d_is_na=2.52, c5_nf=47)

PRESETS = {
 "OnTheRoad_0_Vintage": dict(COMMON,
    treble=0.5, bass=0.5, mid=0.5, level=12.0, mid_pot=0, drive=0.50,
    rf_k=51, rdrv_k=500, r4_k=4.7, c3_nf=47, c4_pf=0.1, r8_k=0.001,
    d_n=1.752, op_gbw_mhz=3),
 "OnTheRoad_1_Blues_Drive": dict(COMMON,
    treble=0.62, bass=0.45, mid=0.55, level=6.5, mid_pot=0, drive=0.55,
    rf_k=51, rdrv_k=500, r4_k=2.2, c3_nf=220, c4_pf=68, r8_k=1,
    d_n=2.0, op_gbw_mhz=3),
 "OnTheRoad_2_Open_Drive": dict(COMMON,
    treble=0.58, bass=0.35, mid=0.62, level=-0.5, mid_pot=1, drive=0.70,
    rf_k=150, rdrv_k=800, r4_k=0.68, c3_nf=1500, c4_pf=33, r8_k=0.68,
    d_n=2.4, op_gbw_mhz=8),
 "OnTheRoad_3_Your_Tuning": dict(COMMON,
    treble=0.5, bass=0.5, mid=0.5, level=1.5, mid_pot=0, drive=0.70,
    rf_k=180, rdrv_k=800, r4_k=0.5, c3_nf=3010, c4_pf=50, r8_k=0.5,
    d_n=2.4, op_gbw_mhz=3),
 "OnTheRoad_4_Stock_808": dict(COMMON,
    treble=0.5, bass=0.5, mid=0.5, level=12.0, mid_pot=0, drive=0.50,
    rf_k=51, rdrv_k=500, r4_k=4.7, c3_nf=47, c4_pf=51, r8_k=1,
    d_n=1.752, op_gbw_mhz=3),
}


def num(v):
    return str(int(v)) if v == int(v) else ("%.10f" % v).rstrip("0").rstrip(".")


def chain(vals):
    pairs = ["%s %s" % (s, num(vals[s])) for s in SYMS]
    rows = ["  P " + " ".join(pairs[i:i + 8]) for i in range(0, len(pairs), 8)]
    return ("BYPASS 0 0\n"
            '<LV2 "%s" %s ""\n'
            '  CFG 0 0 0 ""\n'
            "  <IN_PINS\n  >\n  <OUT_PINS\n    PIN 0 0 1\n  >\n"
            "%s\n  <STATE\n  >\n>\n"
            "FXID {%s}\nWAK 0 0\n"
            % (FXNAME, URI, "\n".join(rows), str(uuid.uuid4()).upper()))


ORDER = ["rf_k","rdrv_k","r4_k","c3_nf","c4_pf","r8_k","c5_nf","d_is_na","d_n",
         "op_gbw_mhz","op_slew","op_rail","rt_k","rb_k","rm_k","rs_k",
         "c1_pf","c2_nf","c3f_nf"]
UI_NAME = {"OnTheRoad_0_Vintage": "VINTAGE",
           "OnTheRoad_1_Blues_Drive": "BLUES DRIVE",
           "OnTheRoad_2_Open_Drive": "OPEN DRIVE",
           "OnTheRoad_3_Your_Tuning": None,
           "OnTheRoad_4_Stock_808": "STOCK 808"}


def check_against_ui():
    """The same four circuits are baked into the UI's VOICINGS table. Parse it
    and refuse to write chains that disagree -- two hand-maintained copies of
    the same numbers drift, and the drift would be silent."""
    src = open(os.path.join(HERE, "otr_gui.c"), encoding="utf-8").read()
    body = src[src.index("static const Voicing VOICINGS"):]
    body = body[:body.index("\n};")]
    found = {}
    for m in re.finditer(r'\{\s*"([A-Z0-9 ]+)",[^{]*\{([^}]*)\}', body):
        found[m.group(1)] = [float(x) for x in m.group(2).replace("f", "").split(",")]
    bad = 0
    for key, ui in UI_NAME.items():
        if ui is None or key not in PRESETS:
            continue
        if ui not in found:
            print("  !! %s not found in the UI table" % ui); bad += 1; continue
        want = [float(PRESETS[key][s]) for s in ORDER]
        got = found[ui]
        if len(got) != len(want) or any(abs(a - b) > 1e-6 for a, b in zip(want, got)):
            print("  !! %s differs from the UI table" % ui)
            for s, a, b in zip(ORDER, want, got):
                if abs(a - b) > 1e-6:
                    print("       %-10s chain %-10g ui %-10g" % (s, a, b))
            bad += 1
    if bad:
        raise SystemExit("mkpresets: chains and UI voicings disagree")
    print("  checked %d voicings against otr_gui.c: consistent" % (len(UI_NAME) - 1))


def main():
    check_against_ui()
    dests = [os.path.join(HERE, "presets"),
             os.path.expanduser("~/.config/REAPER/FXChains")]
    for d in dests:
        os.makedirs(d, exist_ok=True)
    print("  plugin name from ttl: %r" % FXNAME)
    for n, v in PRESETS.items():
        missing = [s for s in SYMS if s not in v]
        if missing:
            raise SystemExit("preset %s is missing %s" % (n, missing))
        txt = chain(v)
        for d in dests:
            with open(os.path.join(d, n + ".RfxChain"), "w", encoding="utf-8") as f:
                f.write(txt)
        print("  wrote %s.RfxChain" % n)


main()
