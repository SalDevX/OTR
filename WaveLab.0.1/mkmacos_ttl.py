#!/usr/bin/env python3
"""Derive the macOS bundle's TTL from the real one.

Same reasoning as mknogui_ttl.py, and the same failure it exists to prevent:
the port list drifts every time a control is added, and a hand-copied TTL goes
stale silently. The copy on the macOS test stick was written on 2026-08-06 with
75 ports while the plugin had moved on to 79 -- a host reading that would have
been given the wrong port count for the binary it was loading.

Two differences from the Linux TTL:

  * the binary is a Mach-O .dylib, not an ELF .so
  * no UI at all. The GUI is a raw Xlib + cairo ui:X11UI, which no macOS host
    can embed, so the X11UI subject and the ui:ui link are stripped exactly as
    the no-GUI twin strips them. The host then falls back to its own generic
    parameter panel, which is what the macOS test wants anyway.

The URI is deliberately left ALONE. This is the same plugin, built for another
operating system -- not a variant to be loaded alongside the Linux one.

    python3 mkmacos_ttl.py [outdir]
    python3 mkmacos_ttl.py --cocoa WaveLab_v1_cocoa.dylib [outdir]

With --cocoa, a ui:CocoaUI subject is declared pointing at that binary. That
is the ONE UI type a macOS host can embed, and it is what the eventual port
ships; until then it is how cocoa_probe.m gets in front of REAPER to prove the
host embeds CocoaUI at all.
"""
import re
import pathlib
import sys

SRC_TTL = pathlib.Path("WaveLab_v1.ttl")
URI     = "urn:saldev:otrwavelab_v1"
DYLIB   = "WaveLab_v1.dylib"

argv   = sys.argv[1:]
cocoa  = None
if argv and argv[0] == "--cocoa":
    cocoa = argv[1]
    argv = argv[2:]

out = pathlib.Path(argv[0] if argv else ".")
out.mkdir(parents=True, exist_ok=True)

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

# 4. the binary is Mach-O
t, n = re.subn(r"<WaveLab_v1\.so>", f"<{DYLIB}>", t)
assert n == 1, f"expected exactly one .so reference, found {n}"

if cocoa:
    # Re-attach a UI, this time one macOS can actually embed. The subject is
    # appended and the ui:ui link re-inserted into the plugin block; the
    # X11UI stripped above stays gone, because an ELF .so is not loadable here
    # and declaring it would only invite the host to try.
    ui_uri = f"{URI}#cocoa"
    t, n = re.subn(r"(<" + re.escape(URI) + r">\s*\n)",
                   rf"\1    ui:ui <{ui_uri}> ;\n", t, count=1)
    assert n == 1, "could not re-insert the ui:ui link"
    t += f"""
<{ui_uri}>
    a ui:CocoaUI ;
    ui:binary <{cocoa}> .
"""

(out / "WaveLab_v1.macos.ttl").write_text(t)
# The Linux manifest lists its UI subject alongside the plugin, and lilv-based
# hosts rely on that for discovery, so the macOS one mirrors it exactly.
man = f"""@prefix lv2: <http://lv2plug.in/ns/lv2core#> .
@prefix ui:   <http://lv2plug.in/ns/extensions/ui#> .
@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .

<{URI}>
    a lv2:Plugin ;
    lv2:binary <{DYLIB}> ;
    rdfs:seeAlso <WaveLab_v1.ttl> .
"""
if cocoa:
    man += f"""
<{URI}#cocoa>
    a ui:CocoaUI ;
    ui:binary <{cocoa}> ;
    rdfs:seeAlso <WaveLab_v1.ttl> .
"""
else:
    man = man.replace("@prefix ui:   <http://lv2plug.in/ns/extensions/ui#> .\n", "")
    man += ("\n# No UI subject at all: a raw Xlib GUI is not loadable on macOS,\n"
            "# so the host is given nothing to instantiate and falls back to\n"
            "# its own generic parameter panel.\n")
(out / "manifest.macos.ttl").write_text(man)

ports = len(re.findall(r"lv2:index", t))
ctl_in = len(re.findall(r"lv2:InputPort\s*,\s*lv2:ControlPort", t))
print(f"  {out/'WaveLab_v1.macos.ttl'}  ({ports} ports, "
      f"{ctl_in} control inputs, "
          f"{'CocoaUI: ' + cocoa if cocoa else 'no UI'})")
print(f"  {out/'manifest.macos.ttl'}")
