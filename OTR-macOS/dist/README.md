# dist/

`build-installer.sh` writes `OTR-nodal-DK-<version>.pkg` here. It is **not**
committed: shipped installers live on GitHub Releases,
<https://github.com/SalDevX/OTR/releases>, one per version tag (`v0.2.0`, ...).

Until 2026-12-03 the .pkg was committed here, and the 0.2 one passed GitHub's
50 MB file-size warning (the hard limit is 100 MB). The old ones are still in
the history, at bcd4e7b..bb8c40d.

To publish a version: set `VERSION` in `build-installer.sh`, push a tag
`v<VERSION>`, and the macOS installer workflow builds, tests and attaches the
package to that release.
