#!/usr/bin/env python3
"""Derive the CLAP parameter table from WaveLab_v2.ttl.

    python3 mkclap_params.py            # writes clap_params.inc

WHY THE IDS ARE HASHES OF THE SYMBOL, NOT PORT INDICES.

A CLAP parameter id is permanent. It is written into every saved project and
every automation lane a user ever draws, by every host, forever. Get it wrong
once and their sessions open with the wrong knob moving.

The obvious choice -- use the LV2 port index -- is the wrong one here, and this
project already has the receipt: the TTL carries the note "was 75, which was
wrong and unused", and ports have been appended in blocks over months. Index is
a POSITION, and position changes. Delete one port and all 40 after it shift by
one, silently repointing every automation lane in every existing session.

The symbol is the identity. `drive` is `drive` wherever it sits in the list,
which is why the preset code already keys on symbols. So the id is a 32-bit
FNV-1a hash of the symbol, and:

  * collisions are checked here and abort the build. With 76 symbols in a
    32-bit space a collision is vanishingly unlikely, but "unlikely" is not a
    guarantee, and the failure mode is silent corruption of a user's project.
  * FROZEN below is the escape hatch. If a symbol is ever RENAMED, put the old
    id in FROZEN so the parameter keeps its identity across the rename. Never
    let a rename silently mint a new id.
  * the generated .inc is committed. Once shipped, the table -- not this
    script -- is the authority. If this script's hash ever changed, the
    committed ids must not.

Readout ports (the DSP writes them) become read-only, non-automatable params,
so a host still displays them.
"""
import pathlib
import re
import sys

SRC = pathlib.Path("WaveLab_v2.ttl")
OUT = pathlib.Path("clap_params.inc")

# symbol -> id, for parameters whose SYMBOL changed after release. Empty is
# the healthy state; an entry here is a promise kept to old sessions.
FROZEN: dict[str, int] = {}


# LV2 unit URI -> the symbol a host should print after the number. The custom
# urn:saldev: ones are defined in the TTL; the units: ones are standard.
UNITS = {
    "units:db": "dB", "units:hz": "Hz", "units:mhz": "MHz", "units:pc": "%",
    "units:cm": "cm", "units:degree": "deg",
    "<urn:saldev:unit_ohm>": "ohm", "<urn:saldev:unit_kohm>": "k",
    "<urn:saldev:unit_nf>": "nF", "<urn:saldev:unit_pf>": "pF",
    "<urn:saldev:unit_uf>": "uF", "<urn:saldev:unit_v>": "V",
    "<urn:saldev:unit_na>": "nA", "<urn:saldev:unit_mh>": "mH",
    "<urn:saldev:unit_cm2>": "cm2", "<urn:saldev:unit_vus>": "V/us",
    "<urn:saldev:unit_turn>": "turns", "<urn:saldev:unit_ps>": "/s",
}

# Cosmetic only -- CLAP module strings group parameters in a host's list and
# are NOT part of parameter identity, so these can be changed freely later.
GROUPS = [
    ("amp_",    "Power Amp"),
    ("pre_",    "Preamp"),
    ("cab_",    "Cabinet"),
    ("mic_",    "Cabinet/Mic"),
    ("spk_",    "Speaker"),
    ("d_",      "Clipper/Diode"),
    ("op_",     "Clipper/Op-Amp"),
    ("scope_",  "Scope"),
    # Its own group rather than Tone Stack: it is after the cabinet, not in
    # the amp. Prefix-safe -- the BASS knob's symbol is "bass", which does
    # not start with "bass_boost".
    ("bass_boost", "Bass Boost"),
]
TONE = {"treble", "bass", "mid", "mid_pot", "stack_type", "mid_fix", "bright",
        "bright_pf", "volume", "vol_pot", "rt_k", "rb_k", "rm_k", "rs_k",
        "c1_pf", "c2_nf", "c3f_nf"}
CLIP = {"drive", "clip_on", "real_opamp", "rf_k", "rdrv_k", "r4_k", "c3_nf",
        "c4_pf", "r8_k", "c5_nf", "ts_asym", "diode_lift"}


def fnv1a(s: str) -> int:
    h = 0x811C9DC5
    for b in s.encode("utf-8"):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def group_of(sym: str) -> str:
    for pre, name in GROUPS:
        if sym.startswith(pre):
            return name
    if sym in TONE:
        return "Tone Stack"
    if sym in CLIP:
        return "Clipper"
    return ""


def main():
    t = SRC.read_text()
    # One block per port. The first block starts after the plugin's own
    # "lv2:port [", the rest are separated by "] , [".
    body = t[re.search(r"^lv2:port\b", t, re.M).start():]
    blocks = re.split(r"\]\s*,\s*\[", body)

    params, seen, skipped = [], {}, []
    for b in blocks:
        m = re.search(r"lv2:index\s+(\d+)", b)
        if not m:
            continue
        idx = int(m.group(1))
        sym = re.search(r'lv2:symbol\s+"([^"]+)"', b)
        if not sym:
            continue
        sym = sym.group(1)

        if "lv2:AudioPort" in b or "atom:AtomPort" in b:
            skipped.append((idx, sym, "audio" if "Audio" in b else "atom"))
            continue

        name = re.search(r'lv2:name\s+"([^"]+)"', b)
        name = name.group(1) if name else sym

        def num(key, default):
            mm = re.search(rf"lv2:{key}\s+(-?[\d.]+(?:e-?\d+)?)", b)
            return float(mm.group(1)) if mm else default

        lo, hi, dv = num("minimum", 0.0), num("maximum", 1.0), num("default", 0.0)
        readonly = "lv2:OutputPort" in b
        toggled = "lv2:toggled" in b
        integer = "lv2:integer" in b
        enum = "lv2:scalePoint" in b

        um = re.search(r"units:unit\s+(\S+)\s*;", b)
        unit = UNITS.get(um.group(1), "") if um else ""
        # scale-point labels, in value order, so a host can print a name
        # every [ rdfs:label "X" ; rdf:value N ] in the block; the keyword
        # lv2:scalePoint is written once for a comma-separated list, so it
        # cannot be part of the pattern
        pts = re.findall(r'rdfs:label\s+"([^"]+)"\s*;\s*rdf:value\s+(-?[\d.]+)', b)
        labels = [l for l, _ in sorted(pts, key=lambda t: float(t[1]))]

        pid = FROZEN.get(sym, fnv1a(sym))
        if pid in seen:
            sys.exit(f"FATAL: id collision 0x{pid:08X} between "
                     f"'{seen[pid]}' and '{sym}'.\n"
                     f"Add an explicit entry to FROZEN to break it, and do NOT "
                     f"renumber anything already shipped.")
        seen[pid] = sym

        flags = []
        if readonly:
            # A readout. Not automatable, and the host must not write it.
            flags = ["CLAP_PARAM_IS_READONLY"]
        else:
            flags = ["CLAP_PARAM_IS_AUTOMATABLE"]
            if toggled or integer or enum:
                flags.append("CLAP_PARAM_IS_STEPPED")
            if enum:
                flags.append("CLAP_PARAM_IS_ENUM")
        mod = group_of(sym)
        if readonly and not mod:
            mod = "Health"      # the readouts belong together in a host's list
        params.append(dict(id=pid, port=idx, sym=sym, name=name, lo=lo, hi=hi,
                           dv=dv, flags=" | ".join(flags), module=mod,
                           unit=unit, labels=labels))

    params.sort(key=lambda p: p["port"])
    labdefs = "\n".join(
        'static const char* const LBL_%s[] = { %s };' %
        (p["sym"], ", ".join('"%s"' % l for l in p["labels"]))
        for p in params if p["labels"])
    rows = "\n".join(
        f'    {{ 0x{p["id"]:08X}u, {p["port"]:3d}, "{p["sym"]}", "{p["name"]}", '
        f'"{p["module"]}",\n      {p["lo"]:g}, {p["hi"]:g}, {p["dv"]:g}, '
        f'{p["flags"]},\n      "{p["unit"]}", '
        f'{("LBL_" + p["sym"]) if p["labels"] else "NULL"}, {len(p["labels"])} }},'
        for p in params)

    OUT.write_text(f"""/* GENERATED by mkclap_params.py from WaveLab_v2.ttl -- do not edit by hand.
 *
 * These ids are PERMANENT. They are written into saved projects and automation
 * lanes by every host. Regenerating this file must never change an existing
 * id: the id is a hash of the parameter's SYMBOL, so it survives ports being
 * added, removed or reordered. If a symbol is ever renamed, freeze its old id
 * in mkclap_params.py's FROZEN table rather than letting a new one be minted.
 *
 * {len(params)} parameters, of which {sum(1 for p in params if 'READONLY' in p['flags'])} are read-only readouts.
 * Not parameters: {", ".join(f"{s} ({k})" for _, s, k in skipped)}.
 */
typedef struct {{
    uint32_t    id;         /* permanent; hash of symbol                    */
    int         port;       /* LV2 port index -- where it lands in the DSP  */
    const char* symbol;
    const char* name;
    const char* module;     /* cosmetic grouping, not part of identity      */
    double      min, max, def;
    uint32_t    flags;
    const char* unit;       /* printed after the number; "" when unitless   */
    const char* const* labels;  /* scale-point names, NULL when not an enum */
    int         nlabels;
}} OtrParam;

{labdefs}

static const OtrParam OTR_PARAMS[] = {{
{rows}
}};

#define OTR_NPARAMS ((int)(sizeof OTR_PARAMS / sizeof OTR_PARAMS[0]))
""")
    print(f"  {OUT}: {len(params)} parameters, no id collisions")
    print(f"  not parameters: {', '.join(s for _, s, _ in skipped)}")
    ro = [p['sym'] for p in params if 'READONLY' in p['flags']]
    print(f"  read-only readouts: {', '.join(ro)}")


if __name__ == "__main__":
    main()
