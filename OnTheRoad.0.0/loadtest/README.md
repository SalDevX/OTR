# OnTheRoad amp-stage load test

Not the amp. This runs the **inner loop the amp would run**, at the real
shapes, with the real transcendental calls, so its cost can be measured on the
target machine before the amp is built.

Per oversampled subsample it performs, exactly as milestone 3 measured them:

- 3 dense 25x25 MNA matrix-vector products
- `iters` Newton steps, each with
  - 6 Dempwolf-Zoelzer triode evaluations (current + 2x2 Jacobian block)
  - 1 Jiles-Atherton magnetic core solve (inner scalar Newton)
  - the Jacobian assembly `J = I - K.(di/dv)`
  - a linear solve, dense LU or block-Jacobi
- a polyphase FIR up/down at the chosen ratio

Audio passes through unchanged. The computed result is accumulated into the
reported figures so the compiler cannot remove the work.

## Reading it

`cpu_mean` and `cpu_peak` are the fraction of available block time consumed,
in percent. **Peak is the one that predicts xruns**, not mean.

100% means the DSP takes exactly as long as the audio it produced, i.e. one
core fully consumed by this plugin alone.

REAPER's own Performance Meter is the cross-check; if the two disagree, trust
REAPER, and tell me.
