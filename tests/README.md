
# Regression tests

`./run.sh` runs everything and exits non-zero on first failure:

1. `test_engine.c` — unit tests for chrono_engine P0+P1+P2
   (ce_core clock/dropped ticks, ce_event ordering + priority eviction,
   ce_timeline once/interval/repeat/reset, ce_log CSV output,
   ce_audio tick->sample/queue/mixer, ce_input mapping + edges,
   ce_particle pool/lifetime/determinism, ce_overlay format/rects/pixels,
   ce_keyframe marks/boundary/event/interval,
   ce_state deferred commit/reject/reset, ce_entity generation ids +
   dormant slots + capacity, ce_score ledger/combo/floor,
   ce_level segment/wave-defer/checkpoint/reset).
2. Build `attract.c` + `engine/chrono_engine.c` against nativeshvc.
3. Frame oracle: headless lavapipe render of all 4500 frames, compare
   30 keyframe hashes against `keyframes.json`, plus frame-count /
   empty / adjacent-duplicate / segment-boundary checks.
4. Log check: 4500 tick lines, strictly increasing ticks, segment state
   sequence, constant movement slope across level/space/boss.
5. Log determinism: second render, per-tick logs must diff identical
   (31166 lines; only the trailing frame_ms column is ignored).

## Frame oracle baseline

`keyframes.json` was captured from the binary built **before** the P0
engine split, so it is an independent oracle for "behaviour unchanged":
post-split renders must match it bit-for-bit. Recapture only for an
intentional visual change, and say so in the commit. Recaptured
2027-01-02 for P1: only keyframe 1200 changed, from the intentional
briefing-screen place-name text replacement; the other 29 keyframes
still match the pre-P0 baseline bit-for-bit, which is the P1
behaviour-unchanged evidence.

```sh
python3 tests/oracle.py capture --bin /path/to/attract
python3 tests/oracle.py check   --bin /path/to/attract [--log run.csv]
python3 tests/oracle.py log-check run.csv
python3 tests/oracle.py log-diff  run1.csv run2.csv
```

Note: `--shots` writes one PPM per frame (~756 MB per full run); the
oracle hashes and deletes them. Do not point shots at a small tmpfs.

Attract logging is opt-in and off by default:
`attract --headless --updates 4500 --ce-log run.csv --ce-log-entities`

P1 opt-ins, also off by default (oracle renders without them):
`--ce-overlay` burns frame/timecode/state/speed/counts into the picture;
`--ce-keyframe-manifest out.csv` records automatic keyframe captures
(marks + segment boundaries + boss-core event).
