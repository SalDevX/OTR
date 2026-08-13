# The xruns were CPU frequency — closed 2026-08-12

This closes the question left open in `handoff-2026-08-07.md` §2, which
correctly concluded *"the plugin is exonerated, the cause is host-side and
still open"* and listed three REAPER settings to try. It was none of them.

## The cause

The default CPU frequency floor was **800 MHz — 25% of the 3200 MHz maximum**.
`isolcpus=3` gave jackd a core that stayed pegged at 3200 MHz because it always
had work, so it never clocked down. Every other core — including the ones
REAPER's audio thread runs on — sat at **798 MHz** between audio blocks and had
to ramp on every callback.

The governor was already `performance`. That is a red herring: it sets the
frequency a *running* core requests, and says nothing about a core that has
just been idle for most of a 10.67 ms period.

## The evidence

Measured from inside `run()` with the block log (`OTR_BLOCKLOG`, or
`touch /tmp/otr-blocklog`), ~10,500 blocks of 512 frames in REAPER, deadline
10.67 ms:

| | before | after |
|---|---|---|
| median | 2.46 ms | 2.56 ms |
| p90 | **7.62 ms** | 2.93 ms |
| p99 | **9.00 ms** | 3.14 ms |
| max | **12.18 ms** | 3.75 ms |
| blocks over deadline | 13 | **0** |
| late calls (missed periods) | **179** | **1** |

The before distribution was **bimodal** and that is the whole story:

```
   2- 3 ms | ############################################################ 7044
   3- 4 ms | 50
   5- 6 ms | 1
   6- 7 ms | ##### 604
   7- 8 ms | ############## 1644
   8- 9 ms | #### 551
```

Two separate regimes with a near-empty gap between them, for **identical work** —
every call was 512 frames. The ratio of the modes (~3×) is the ratio of the
clocks (3200/798 ≈ 4), not a difference in computation. Afterwards the slow
mode is gone entirely: a single peak at 2–3 ms, nothing above 4 ms.

**Every xrun was preceded by a slow block.** The block immediately before a late
call had a median of 9.09 ms against an overall median of 2.46 ms — but only 13
of 179 had actually exceeded the deadline. The plugin did not usually blow the
deadline itself; it consumed 70–85% of the block and left too little for the
host and everything else in the chain.

## Why this misled everyone for so long

- **Cost looked irrelevant.** OnTheRoad.3 at 1.7% failed identically to
  WaveLab 0.1 at ~15%. That killed every "make it cheaper" theory — correctly.
  Clock, not cost, was the variable, and it scales *everything* by the same
  factor.
- **A JS reverb showed the same symptom.** Different language, different runtime.
  Consistent with frequency, which is indifferent to what is running.
- **The standalone was always stable, even unpinned.** It runs the plugin alone,
  so even a 9 ms slow-mode block still fits in 10.67 ms. Add anything else and
  it does not. Worse, `wavelab-jack` pins to the kernel-isolated set by default,
  i.e. the one core already held at full clock — the most flattering possible
  measurement.
- **`ps` and `/proc` sampling was unreliable.** An idle core reports its idle
  clock, so instantaneous frequency reads mean nothing without knowing whether
  the core was working. Two wrong conclusions were drawn from exactly that.

## Method note

The thing that finally worked was measuring **from inside `run()`** rather than
from outside with `ps`, `jackd` and sysfs. Everything measured externally was
either ambiguous or actively misleading. The block log is opt-in, costs one
branch and two vDSO clock reads when enabled, and writes on `cleanup()` so
nothing touches I/O on the audio thread.

Second method note: the agent's own compiles were caught in the user's
`glitchlog.csv` at **up to 711% of a core** during several tests, which
invalidated at least one A/B (an earlier, correct frequency-floor test that was
dismissed as a failure). Measure with the machine quiet, and check whether you
are part of the system under test.

## The fix

`standalone/cpu-audio-floor.service` — pins every CPU's `scaling_min_freq` to
`cpuinfo_max_freq`, reversible with `systemctl stop`.

```
sudo cp standalone/cpu-audio-floor.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now cpu-audio-floor
```

Costs power and heat: the CPU never clocks down. On a laptop that is a real
battery trade-off — enable it per session if that matters.
