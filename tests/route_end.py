#!/usr/bin/env python3
"""Drive the car's route position over the finish line on the host.

A stage's .cat decodes more nodes than its last checkpoint (the finish): the
run-off after the line. After the finish the car's route position reaches
those nodes, and the callout scan reads them and one node past the array.
The probe walks the position from just before the last checkpoint to the
last decoded node, one node per tick. Builds where the route-node getter
returned NULL for the run-off nodes segfaulted in
Race_UpdateCarRouteAndWrongWayState; the fixed build completes. Run it under
linux-debug to check the reads under ASan/UBSan.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SUMMARY = re.compile(r"probe: \d+ ticks, \d+ driving ticks, .* complete\s*$", re.MULTILINE)
WALK = re.compile(r"probe: route position walks from node (\d+) to (\d+) \(checkpoint nodes (\d+)\)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("--start", type=int, default=600)
    parser.add_argument("--ticks", type=int, default=800)
    args = parser.parse_args()

    if not args.probe.is_file():
        raise SystemExit(f"probe not found: {args.probe}")
    if not args.data.is_dir():
        raise SystemExit(f"data directory not found: {args.data}")

    with tempfile.TemporaryDirectory(prefix="opencmr2-route-end-") as user_dir:
        user_dir = Path(user_dir)
        log = user_dir / "probe.log"
        env = dict(os.environ,
                   XDG_DATA_HOME=str(user_dir),
                   SDL_VIDEODRIVER="dummy",
                   SDL_AUDIODRIVER="dummy",
                   OPENCMR2_HEADLESS="1",
                   OPENCMR2_PROBE_ROUTE_END_AT_TICK=str(args.start))
        try:
            with log.open("w") as output:
                result = subprocess.run(
                    [str(args.probe), str(args.data), str(user_dir / "trace.jsonl"), "60", str(args.ticks)],
                    env=env, stdout=output, stderr=subprocess.STDOUT, timeout=280)
        except subprocess.TimeoutExpired:
            print(log.read_text(), file=sys.stderr)
            raise SystemExit("route end probe timed out")
        text = log.read_text()
        walk = WALK.search(text)
        if (walk is None or "AddressSanitizer" in text or "runtime error:" in text or
                result.returncode != 0 or not SUMMARY.search(text)):
            print(text, file=sys.stderr)
            raise SystemExit(f"route end probe failed ({result.returncode})")
        last, checkpoints = int(walk.group(2)), int(walk.group(3))
        if last < checkpoints:
            print(text, file=sys.stderr)
            raise SystemExit(f"the stage has no run-off nodes ({last + 1} decoded, {checkpoints} to the finish)")

    print(f"route end: OK (walked to node {last}, {checkpoints} nodes to the finish)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
