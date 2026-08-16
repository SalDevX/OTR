#!/usr/bin/env python3
"""Generate ports.inc from WaveLab_v2.ttl.

ports.inc has claimed "generated from WaveLab_v2.ttl" since it was written, but
no generator existed and it was maintained by hand -- so adding a port meant
remembering to edit two files that had no way of disagreeing loudly. This is
that generator. otr-offline and the offline measurement scripts index ports
through it, so a stale copy silently mismeasures rather than failing.

    python3 mkports.py          # rewrites ports.inc
"""
import re
import sys

TTL = "WaveLab_v2.ttl"
OUT = "ports.inc"


def kind(block):
    """'A' audio, 'M' atom sequence, 'C' control -- what otr-offline switches on."""
    if "lv2:AudioPort" in block:
        return "A"
    if "atom:AtomPort" in block:
        return "M"
    return "C"


def blocks(src):
    """Top-level [ ... ] groups of the lv2:port list, by bracket matching.

    Regex splitting does not survive this file: the type line sits BEFORE
    lv2:index, scalePoints are nested [ ... ] groups, and the atom port is
    laid out differently again. Two regex attempts each mislabelled a
    different port, both caught only by diffing against the previous
    hand-written ports.inc. Counting brackets is the thing that is actually
    true about the syntax.
    """
    k = src.index("lv2:port")
    depth, start = 0, None
    for i in range(k, len(src)):
        c = src[i]
        if c == "[":
            if depth == 0:
                start = i + 1
            depth += 1
        elif c == "]":
            depth -= 1
            if depth == 0:
                yield src[start:i]
            elif depth < 0:
                return


def main():
    src = open(TTL).read()
    ports = []
    for block in blocks(src):
        m = re.search(r"lv2:index\s+(\d+)\s*;", block)
        if not m:
            continue                      # a scalePoint or some other node
        sym = re.search(r'lv2:symbol\s+"([^"]+)"', block)
        if not sym:
            sys.exit("port %s has no lv2:symbol" % m.group(1))
        dv = re.search(r"lv2:default\s+(-?[\d.eE+-]+)", block)
        ports.append((int(m.group(1)), sym.group(1), kind(block),
                      float(dv.group(1)) if dv else 0.0))

    ports.sort()
    seen = [p[0] for p in ports]
    if seen != list(range(len(seen))):
        sys.exit("port indices are not contiguous from 0: %s" % seen)

    with open(OUT, "w") as f:
        f.write("/* generated from %s by mkports.py -- do not edit by hand */\n" % TTL)
        f.write("typedef struct { int idx; const char* sym; char type; float def; } PortDef;\n")
        f.write("static const PortDef PORTS[] = {\n")
        for idx, sym, t, dv in ports:
            f.write('    {%3d, "%s", \'%s\', %ff },\n' % (idx, sym, t, dv))
        f.write("};\n")
        f.write("#define N_PORTDEFS ((int)(sizeof PORTS / sizeof PORTS[0]))\n")
    print("%s: %d ports" % (OUT, len(ports)))


if __name__ == "__main__":
    main()
