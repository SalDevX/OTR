#!/usr/bin/env python3
"""Derive the no-GUI bundle's TTL from the real one.

Generated, never hand-maintained: the port list is 76 entries and drifts every
time a control is added. Deriving it means the twin cannot fall out of sync
with the plugin it is supposed to be identical to.

Strips the X11UI declaration and the ui:ui link, rewrites the plugin URI and
binary name, and renames it so the two are distinguishable in a host's list.
"""
import re, sys, pathlib

SRC_TTL   = pathlib.Path("WaveLab_v1.ttl")
OUT_TTL   = pathlib.Path("WaveLab_v1_nogui.ttl")
OUT_MAN   = pathlib.Path("manifest_nogui.ttl")
URI       = "urn:saldev:otrwavelabguard_v1"
URI_NG    = "urn:saldev:otrwavelabguard_v1_nogui"
SO_NG     = "WaveLab_v1_nogui.so"

t = SRC_TTL.read_text()

# 1. drop the whole <...#gui> subject block, up to the "." that closes it
t, n = re.subn(r"<" + re.escape(URI) + r"#gui>\s*\n(?:.*?\n)*?\s*\]\s*\.\s*\n",
               "", t, count=1)
assert n == 1, "could not find the #gui block to remove"

# 2. drop the ui:ui link out of the plugin block
t, n = re.subn(r"^\s*ui:ui\s+<[^>]*#gui>\s*;\s*\n", "", t, count=1, flags=re.M)
assert n == 1, "could not find the ui:ui link to remove"

# 3. nothing should reference the UI any more
assert "#gui" not in t, "a #gui reference survived"
assert "ui:" not in t.replace("@prefix ui:", ""), "a ui: predicate survived"

# 4. rename the plugin, its binary, and its human-readable name
t = t.replace(f"<{URI}>", f"<{URI_NG}>")
t = t.replace("<WaveLab_v1.so>", f"<{SO_NG}>")
t = re.sub(r'doap:name\s+"[^"]*"',
           'doap:name "On The Road Wave Lab 0.1 NO GUI"', t, count=1)

OUT_TTL.write_text(t)

OUT_MAN.write_text(f"""@prefix lv2: <http://lv2plug.in/ns/lv2core#> .
@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .

# No ui:ui and no X11UI subject: the host has nothing to instantiate and
# falls back to its own generic control panel.
<{URI_NG}>
    a lv2:Plugin ;
    lv2:binary <{SO_NG}> ;
    rdfs:seeAlso <WaveLab_v1_nogui.ttl> .
""")

ports = len(re.findall(r"lv2:index", t))
print(f"  {OUT_TTL}  ({ports} ports, no UI)")
print(f"  {OUT_MAN}")
