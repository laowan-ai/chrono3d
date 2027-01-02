"""Frame oracle + log regression for the attract demo.

The oracle is the pre-refactor render: keyframe hashes captured from the
binary before the engine split (keyframes.json). Any refactor that claims
"behaviour unchanged" must reproduce those hashes exactly, keep 4500
frames with no empty/adjacent-duplicate frames, and produce a per-tick
log that diffs clean against a second run (determinism) and against the
stored log baseline (regression).

Usage:
  oracle.py capture  --bin BIN --out keyframes.json [--log run.csv]
  oracle.py check    --bin BIN [--baseline keyframes.json] [--log run.csv]
  oracle.py log-diff A.csv B.csv
  oracle.py log-check run.csv [--frames 4500]

Rendering writes one PPM per frame (~756 MB for 4500 frames), so shots go
to a scratch dir under the repo (not /tmp, which may be small) and are
hashed then deleted unless --keep-shots is given.
"""
import argparse, hashlib, json, os, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
KEYFRAMES = [0, 240, 479, 480, 700, 899, 900, 1200, 1439, 1440, 1700,
             1900, 2050, 2339, 2340, 2500, 2800, 3239, 3240, 3600, 3700,
             3880, 3900, 4019, 4020, 4200, 4379, 4380, 4450, 4499]
# segment boundary pairs that must differ (transition actually happened)
BOUNDARIES = [(479, 480), (899, 900), (1439, 1440), (2339, 2340),
              (3239, 3240), (4019, 4020), (4379, 4380)]


def render(binary, frames, log_path=None, keep=False):
    shots = os.path.join(REPO, ".oracle-shots")
    shutil.rmtree(shots, ignore_errors=True)
    os.makedirs(shots)
    env = dict(os.environ)
    env.setdefault("VK_ICD_FILENAMES",
                   "/usr/share/vulkan/icd.d/lvp_icd.json")
    cmd = [binary, "--headless", "--updates", str(frames),
           "--shots", shots]
    if log_path:
        cmd += ["--ce-log", log_path, "--ce-log-entities"]
    r = subprocess.run(cmd, env=env, capture_output=True, text=True,
                       timeout=900)
    print(r.stdout.strip())
    if r.returncode != 0:
        print(r.stderr[-2000:], file=sys.stderr)
        raise SystemExit(f"render failed EXIT:{r.returncode}")
    hashes, sizes = {}, {}
    for name in sorted(os.listdir(shots)):
        data = open(os.path.join(shots, name), "rb").read()
        idx = int(name[:6])
        hashes[idx] = hashlib.md5(data).hexdigest()
        sizes[idx] = len(data)
    if not keep:
        shutil.rmtree(shots, ignore_errors=True)
    return hashes, sizes


def summarise(hashes, sizes, frames):
    ordered = [hashes[i] for i in range(frames) if i in hashes]
    return {
        "frames": len(ordered),
        "unique": len(set(ordered)),
        "adjacent_dup": sum(1 for a, b in zip(ordered, ordered[1:])
                            if a == b),
        "empty": sum(1 for s in sizes.values() if s == 0),
        "boundary_diff": all(hashes[a] != hashes[b]
                             for a, b in BOUNDARIES
                             if a in hashes and b in hashes),
    }


def cmd_capture(a):
    hashes, sizes = render(a.bin, a.frames, a.log, a.keep_shots)
    doc = {"frames": a.frames, "summary": summarise(hashes, sizes, a.frames),
           "keyframes": {str(f): hashes[f] for f in KEYFRAMES
                         if f in hashes}}
    with open(a.out, "w") as fh:
        json.dump(doc, fh, indent=1)
        fh.write("\n")
    print("captured", a.out, doc["summary"])
    return 0


def cmd_check(a):
    base = json.load(open(a.baseline))
    hashes, sizes = render(a.bin, a.frames, a.log, a.keep_shots)
    s = summarise(hashes, sizes, a.frames)
    fails = []
    if s["frames"] != a.frames:
        fails.append(f"frame count {s['frames']} != {a.frames}")
    if s["empty"]:
        fails.append(f"{s['empty']} empty frames")
    if s["adjacent_dup"]:
        fails.append(f"{s['adjacent_dup']} adjacent duplicate frames")
    if not s["boundary_diff"]:
        fails.append("a segment boundary pair is identical")
    for f, want in base["keyframes"].items():
        got = hashes.get(int(f))
        if got != want:
            fails.append(f"keyframe {f}: {got} != baseline {want}")
    print("summary", s)
    if fails:
        print("ORACLE FAIL")
        for f in fails:
            print(" -", f)
        return 1
    print(f"ORACLE PASS keyframes {len(base['keyframes'])}/"
          f"{len(base['keyframes'])} identical to baseline")
    return 0


def read_log(path):
    ticks, events, entities = [], [], 0
    for line in open(path):
        if line.startswith("tick,"):
            ticks.append(line.strip().split(","))
        elif line.startswith("ev,"):
            events.append(line.strip())
        elif line.startswith("ent,"):
            entities += 1
    return ticks, events, entities


def cmd_log_check(a):
    ticks, events, entities = read_log(a.log)
    fails = []
    if len(ticks) != a.frames:
        fails.append(f"tick lines {len(ticks)} != {a.frames}")
    nums = [int(t[1]) for t in ticks]
    if nums != sorted(nums) or len(set(nums)) != len(nums):
        fails.append("tick numbers not strictly increasing")
    states = []
    for t in ticks:
        if not states or states[-1] != t[2]:
            states.append(t[2])
    # movement slope must be constant across level/space/boss segments:
    # sample movement_tick delta between segment interiors
    mv = {int(t[1]): float(t[3]) for t in ticks}
    slopes = {}
    for name, f0, f1 in [("level", 1500, 2300), ("space", 2400, 3200),
                         ("boss", 3300, 4000)]:
        if f0 in mv and f1 in mv:
            slopes[name] = (mv[f1] - mv[f0]) / (f1 - f0)
    if len(slopes) == 3:
        lo, hi = min(slopes.values()), max(slopes.values())
        if hi - lo > 0.01 * hi:
            fails.append(f"movement slope varies by segment: {slopes}")
    print(f"log ticks={len(ticks)} events={len(events)} "
          f"entities={entities} states={states} slopes={slopes}")
    if fails:
        print("LOG FAIL"); [print(" -", f) for f in fails]
        return 1
    print("LOG PASS")
    return 0


def cmd_log_diff(a):
    # frame_ms is the last tick column and may vary; drop it. Everything
    # else (positions, speeds, counts, events) must be identical.
    def norm(path):
        out = []
        for line in open(path):
            if line.startswith("#"):
                continue
            parts = line.strip().split(",")
            if parts and parts[0] == "tick":
                parts = parts[:-1]
            out.append(",".join(parts))
        return out
    x, y = norm(a.a), norm(a.b)
    if x == y:
        print(f"LOG DIFF PASS {len(x)} lines identical")
        return 0
    print(f"LOG DIFF FAIL lines {len(x)} vs {len(y)}")
    shown = 0
    for i, (p, q) in enumerate(zip(x, y)):
        if p != q and shown < 10:
            print(f" line {i}:\n  A {p}\n  B {q}")
            shown += 1
    return 1


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("capture", "check"):
        s = sub.add_parser(name)
        s.add_argument("--bin", required=True)
        s.add_argument("--frames", type=int, default=4500)
        s.add_argument("--log")
        s.add_argument("--keep-shots", action="store_true")
        if name == "capture":
            s.add_argument("--out", default=os.path.join(HERE,
                                                         "keyframes.json"))
        else:
            s.add_argument("--baseline",
                           default=os.path.join(HERE, "keyframes.json"))
    s = sub.add_parser("log-check")
    s.add_argument("log"); s.add_argument("--frames", type=int, default=4500)
    s = sub.add_parser("log-diff")
    s.add_argument("a"); s.add_argument("b")
    a = p.parse_args()
    return {"capture": cmd_capture, "check": cmd_check,
            "log-check": cmd_log_check,
            "log-diff": cmd_log_diff}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
