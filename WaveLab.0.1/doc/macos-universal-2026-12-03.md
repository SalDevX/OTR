# macOS: the installer becomes universal — 2026-12-03

**Outcome: `OTR-nodal-DK-0.1.0.pkg` runs on Apple Silicon and Intel, is built
and tested on every relevant push to `master`, and the first copy has gone to
a tester on an M-series Mac.**

## The fault

The 0.1.0 package did not open on an M-series MacBook Pro. Unpacking it showed
why: all four bundles — AU, VST3, CLAP, standalone — were **x86_64 only**.
`build-au.sh` builds for the host CPU by design, and the package had been made
from that build on the Intel Mac. `build-installer.sh` never looked. With no
`hostArchitectures` in its Distribution, Installer also treated the package
itself as Intel-only and wanted Rosetta before showing anything.

There was no Apple Silicon Mac to build on, and the arm64 AU cannot be built
anywhere else: clap-wrapper's AUv2 build helper is compiled for the target arch
and then *executed* (it dlopens the fresh CLAP). An Intel Mac cannot execute
the arm64 one; an M-series Mac runs the x86_64 one under Rosetta.

## What changed

| | |
|---|---|
| `build-universal.sh` (new) | x86_64 (AVX2+FMA, as measured) and arm64 built separately, every Mach-O `lipo`-joined, skin copied, signed last (ad-hoc, or `OTR_SIGN_ID`), and refuses any binary missing a slice |
| `build-installer.sh` | checks every binary's arches; refuses thin bundles unless `OTR_ALLOW_THIN=1`; writes `hostArchitectures="arm64,x86_64"`; prefers `build-universal/`; signs with `OTR_INSTALLER_SIGN_ID` |
| `build-cairo-static.sh` | `OTR_ARCH`; explicit `--host/--build` (the 2018 `config.guess` calls an M-series Mac 32-bit ARM); CFLAGS in the configure signature, or switching arch reused the x86_64 tree; libpng's `<fp.h>` patch (below) |
| `CMakeLists.txt` | the standalone's `CFBundleIdentifier` was `On The Road Wave Lab.standalone`, spaces and all, from clap-wrapper's template; now `org.saldev.wavelab.standalone` |
| skin copy (`build-universal.sh`, `build-au.sh`) | only the 14 files `wavelab_gui.c`'s `SKIN_FILE[]` names |
| `.github/workflows/macos-installer.yml` (new) | the whole build on a GitHub-hosted Apple Silicon Mac; see `OTR-macOS/README.md` |
| `OTR-macOS/sdks.tar.gz`, pixman, libpng tarballs | force-added: `*.tar.gz` is gitignored, so they had never been committed and a fresh checkout could not build |

All scripts and `CMakeLists.txt` are identical in `WaveLab.0.1/` (canonical),
`OTR-macOS/` and `WaveLab.0.2/`.

## What the cloud runs found, in order

1. `macos-14` is retired — refused before starting. Now `macos-latest`.
2. libpng 1.6.40: `pngpriv.h:524: fatal error: 'fp.h' file not found`. It
   includes the classic Mac OS `<fp.h>` whenever `TARGET_OS_MAC` is defined;
   current SDKs define it, macOS 13 did not. Upstream dropped that test in
   1.6.44; `build-cairo-static.sh` does the same after unpacking.
3. Everything built, and the final check rejected it: the pattern
   `*" x86_64 "*" arm64 "*` wants two spaces between the names and `lipo`
   prints one. Each arch is now tested on its own.
4. Green, but a **370 MB** package: `skin/` had become the artwork's working
   folder (114 MB) and was copied whole into four bundles. 42 MB after.

## Verified

Run 47031040908, macOS 26.7.2 on arm64: package installed on the runner,
`auval -v aufx Wlb1 Sldv` **succeeded natively and under Rosetta**. The copy in
`OTR-macOS/dist/` and the one sent for testing are that run's artifact:
sha256 `82722b42db94db4706eb58d75aad3c85af486b3e5a98e993c8fc266a2f44210f`.
Later runs produce a different hash from the same source — the package
carries build timestamps.

auval's three warnings are not failures and were present before: no
recommended property, preset name not retained, and `MusicDeviceMIDIEvent` on an
`aufx` (it "should be" `aumf`). The last is gone after this run: the AU is now
`aumf`, because MIDI input is planned (the plugin reads none yet; the warning
itself came from clap-wrapper building every AU on the instrument factory),
and clap-wrapper's build helper is patched to wrap `aumf` as an effect rather
than an instrument. Sessions saved with the `aufx` test copy will not
find the new one.

## Open

- **Still unsigned.** First launch needs System Settings → Privacy & Security →
  Open Anyway. Signing and notarisation need a paid Apple Developer account;
  the commands are at the end of `build-installer.sh`.
- **Never run on a real Apple Silicon Mac with a DAW.** auval passes on the
  runner; whether it loads and sounds right in Logic is what the tester is for.
- **`WaveLab.0.2/CMakeLists.txt` is still 0.1's**: same `OUTPUT_NAME`, same
  `org.saldev.wavelab.v1`, and the kit builds `src/WaveLab.0.1`. A 0.2 macOS
  build would install *over* 0.1, not beside it.
- `Sldv` must be registered with Apple before a public release (unchanged).
