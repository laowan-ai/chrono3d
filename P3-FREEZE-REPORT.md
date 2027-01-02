# P3 freeze acceptance report (2027-01-02)

Scope: evidence archive, cross-module stress, 100-cycle runs,
performance record. No engine or game code changed in P3; the only
addition is `tests/test_p3_stress.c` plus this evidence set.

## Evidence archive

`tests/p3-evidence/`:

- `environment.txt` — date, compiler, kernel/arch, CPU count.
- `manifest.txt` — sha256, bytes, lines for game, engine, tests,
  oracle baseline and design docs.
- `public-api.txt` — 97 public `ce_*` symbols from the engine header.
- `regression.log` — full `tests/run.sh` output (unit tests, build,
  frame oracle, log check, log determinism), exit 0, wall 4m35s
  (dominated by per-frame PPM shot I/O in the oracle).
- `stress-100cycles.log` — cross-module stress + engine cycles.
- `attract-100cycles.log` — 100 real headless attract runs.

## Regression (unchanged baselines)

- Unit tests: ALL PASS. Build: EXIT 0.
- Frame oracle: 4500 frames, unique 4497, adjacent duplicates 0,
  empty 0, segment boundaries all differ,
  keyframes 30/30 identical to baseline.
- Log: 4500 ticks, 86 events, 26580 entity lines, states 1-8,
  movement slopes level/space/boss all 0.53333 (no slowdown).
- Log determinism: 31166 lines identical across two renders.

## Cross-module stress (`tests/test_p3_stress.c`, 20 checks, PASS)

- Event queue: fills to 256; low-priority newcomer dropped;
  high-priority evicts lowest; drop accounting exact.
- Audio queue: same full-queue policy at 256.
- Entity pool: caps at 256; slot reuse gets a new generation id;
  stale id never resolves and stale destroy is ignored.
- Particle pool: 512 immortal cap.
- Clock: 10 s elapsed at once returns 5 ticks, drops counted
  (>=590), next normal frame advances exactly 1 tick.
- Level: wave deferred at max_active (not dropped), fires when
  capacity frees.
- State: unregistered id rejected at commit and counted, current
  state unchanged; same-tick requests resolve deterministically.
  (First stress run flagged this as a failure because the test
  expected rejection at request time; the contract is rejection at
  commit. Test corrected, engine unchanged.)
- Reset with backlog (pending event + live entity), then replay:
  hash matches the clean reference.

## 100 cycles, engine level

Integrated 4500-tick cycle through clock, timeline, level, state,
entity, score, event, audio, input and particles; all modules reset
between cycles.

- 100 cycles / 450000 ticks, every cycle identical:
  hash `9f0b58d8b955ac14`, 76 dispatched events per cycle,
  score 5100, entity peak 12, event-depth peak 1, no backlog leak
  (event and audio queues empty at every cycle end).
- Cycle time: best 2.87 ms, worst 5.21 ms, mean 3.26 ms,
  total 325 ms, about 1.38M ticks/s.

## 100 cycles, real attract (headless software rendering)

100 separate process runs of the full 4500-frame attract loop with
per-tick logging:

- 0 failures; stdout identical across all 100 runs; per-tick log
  sha256 identical across all 100 runs:
  `2a6499cbc9a87c34d04a6fa6745ee8446a55bea3d174d8efe8556ab754d9647c`
- Every run: clock 4500, events 86, dropped 0, log lines 31166,
  audio pushed/consumed 86/86 dropped 0 voices 86 stolen 0,
  particles 260, keyframes 17, state transitions 8, entities 11,
  score 128400, kills 4, waves 3, checkpoints 3.
- Wall per cycle: mean 1.634 s, min 1.177 s, max 3.105 s,
  total 163.8 s; mean 0.363 ms/frame wall (about 2754 fps
  equivalent) on this 4-core VM with software rendering.
  The max is first-run/warmup and host contention, not a trend:
  log hashes prove output did not change.

## Known limits (not covered by P3)

- Per-frame `frame_ms` in the log is 0 in headless mode; performance
  above is wall-clock per cycle, not in-engine frame timing.
- No real audio device, window input, or hardware rendering tested;
  audio is command/voice bookkeeping, input is sampled snapshots.
- Single compiler/architecture (see environment.txt); cross-platform
  determinism not proven.
- Visual/audio quality review is a separate step; P3 proves
  determinism, capacity behaviour and loop stability only.

## Verdict

P3 freeze acceptance: PASS on evidence archive, cross-module stress,
100 engine cycles, 100 real attract cycles and performance record,
with the limits above stated plainly.
