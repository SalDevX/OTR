# Phase 0 — the 6V6 reference, pinned to the datasheet

**Done.** The target the pentode device must reproduce is fitted to the GE
6V6-GT / 5V6-GT sheet **ET-T914**, all three Class A1 columns, and agrees with
every published quantity to within **6%**.

Sheet is committed beside this file (`6V6GT-GE-ET-T914.pdf`, General Electric,
3-55) and the fit script with it (`fit-6v6-pentode.py`).

## Why this phase existed at all

The first pass was built on remembered numbers and **one of the four was
wrong**: gm was taken as 3750 micromhos, which is the *315 V* column. At the
250 V operating point the sheet says **4100**. rp was taken as 52 k; the sheet
says **50 k**. Ip 45 mA and Ig2 4.5 mA were right.

Nothing downstream had been built yet, which is the entire argument for doing
reference work before device code.

## What the sheet says

```
CLASS A1 AMPLIFIER            180     250     315
  Plate Voltage                180     250     315   V
  Screen Voltage               180     250     225   V
  Grid-Number 1 Voltage       -8.5   -12.5   -13.0   V
  Plate Resistance, approx   50000   50000   80000   ohms
  Transconductance            3700    4100    3750   micromhos
  Zero-Signal Plate Current     29      45      34    mA
  Maximum-Signal Plate Current  30      47      35    mA
  Zero-Signal Screen Current   3.0     4.5     2.2    mA
  Maximum-Signal Screen Current 4.0     7.0     6.0    mA
  Load Resistance             5500    5000    8500   ohms
  Total Harmonic Distortion      8       8      12    percent
  Maximum-Signal Power Output  2.0     4.5     5.5    watts
```

Two more tables that matter later:

**Push-pull Class AB1, two tubes** — the Deluxe's actual operating mode, and a
stage-level validation target for phase 1:

```
  Plate / Screen Voltage       250 / 250      285 / 285   V
  Grid-Number 1 Voltage             -15            -19    V
  Zero-Signal Plate Current          70             70    mA
  Maximum-Signal Plate Current       79             92    mA
  Zero-Signal Screen Current        5.0            4.0    mA
  Maximum-Signal Screen Current      13           13.5    mA
  Effective Load, Plate-to-Plate  10000           8000   ohms
  Total Harmonic Distortion           5            3.5    percent
  Maximum-Signal Power Output        10             14    watts
```

**Triode connection** — this validates what 0.1 ships TODAY:

```
  Amplification Factor        9.8          <- amp_pp.h's A_TMU, off the sheet
  Plate Resistance, approx    1960 ohms
  Transconductance            5000 micromhos
  Plate Current               49.5 mA      (at 250 V, -12.5 V)
```

Measured on the shipped device function: rp **2.25 k against 1960 ohms**, and
Ip 45.00 mA against 49.5. So 0.1's tube is a decent triode-connected 6V6 and
the header is honest about it. The gap to the pentode's 50 k is **25.5x**.

Maximum ratings, for the sag phase: plate 315 V, screen supply 315 V, screen
285 V, **plate dissipation 12 W, screen dissipation 2.0 W**.

## The model form

Cathode current set by grid 1 and the SCREEN, with only a weak plate term --
that weak term is what gives a pentode its finite rp:

```
  u   = vg1 + vg2/mu_s + vp/mu_p            mu_p >> mu_s
  ik  = G * softplus(C*u)^gamma             same DZ form the triode uses
  p   = (2/pi) * atan( vp / (kr * vg2) )    knee, and it SCALES WITH Vg2
  s   = a + (1-a)*(1-p)                     screen share of cathode current
  ip  = ik*(1-s)     ig2 = ik*s
```

Two form errors were found and fixed by measurement, both worth recording:

1. **Screen share and plate resistance cannot share one knee parameter.** The
   first form tied them together and the fit went singular. A pentode's rp
   comes from the weak plate term in `u`, not from the plate/screen split.
2. **The knee must scale with Vg2, not sit at a fixed voltage.** With a fixed
   knee the fit matched the 250 V column and then missed screen current at the
   315 V column (where Vg2 is only 225) by **+36%**. With `kr*vg2` it is +6%.

## The fit

```
  G = 1.22267e-3   C = 1.711   mu_screen = 9.258   mu_plate = 654.6
  a = 0.0099123    kr = 0.1247   gamma = 1.364

  rms |log residual| 0.0349    worst 0.0617
```

`mu_plate/mu_screen = 70.7`: the plate has 1.4% of the screen's grip on the
cathode current. That single ratio is the pentode.

`gamma = 1.364` landed near the triode model's existing 1.26, which is a mild
independent check on the form.

## The table phase 1 must reproduce

```
TARGET PLATE CURVES  Ip (mA), Vg2 = 250 V
  Vg1     Vp=50   100     150     200     250     300     350     400
    0.0  70.29   88.34   95.48   99.38  101.91  103.75  105.19  106.37
   -5.0  53.21   66.93   72.40   75.42   77.41   78.87   80.03   81.00
  -10.0  37.48   47.22   51.15   53.35   54.83   55.94   56.84   57.60
  -12.5  30.21   38.09   41.30   43.12   44.37   45.31   46.08   46.75
  -15.0  23.37   29.51   32.05   33.51   34.52   35.31   35.96   36.53
  -20.0  11.28   14.32   15.65   16.46   17.05   17.54   17.96   18.35
  -25.0   2.14    2.81    3.17    3.44    3.67    3.88    4.09    4.28
```

Compare the shipped triode-connected tube over the same sweep at Vg1 -10:
**14.5 -> 106 mA**. The pentode moves 51.2 -> 56.8.

## Still assumed, and how to kill the assumption

Nothing in the electrical fit is now assumed -- all seven parameters are fitted
to published numbers. What remains is that the sheet gives no plate-curve
GRAPH data in machine-readable form, so the curve table above is the model's
extrapolation between three measured columns, not digitised curves. If the
curve sheet is ever digitised, refit with those points added: the script takes
a list, and adding rows is the whole change.
