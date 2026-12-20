#!/usr/bin/env python3
"""Deterministic mutation fuzz campaign for the Hydrogen front end.

Unlike tests/fuzz_smoke.py (short CI smoke), this runs a larger mutation
campaign seeded from the committed test/example corpus plus adversarial
seeds.  Every run must finish within the timeout, exit 0 or 1 (no signal),
and write bounded stderr.  Intended for periodic stability checks:

    python3 tests/fuzz_campaign.py                 # 5000 cases, seed 20261219
    python3 tests/fuzz_campaign.py --cases 20000 --seed 777
"""
from __future__ import annotations

import argparse
import os
import pathlib
import random
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
HYDROGEN = pathlib.Path(os.environ.get("HYDROGEN_BIN", str(ROOT / "build" / "hydrogen")))
CORPUS_DIRS = [
    "tests/run", "tests/compile_fail", "tests/native", "tests/native_probes",
    "tests/test_blocks", "tests/fmt", "examples",
]
CHARS = (
    'fn let var if else while for in loop match return break continue true false '
    'struct enum trait impl const type import test pub mut self Int Float Bool String '
    'Array Map Option Result Some None Ok Err println print format panic assert spawn '
    'channel move extern C 0123456789+-*/%<>=!&|^~(){}[],:;."\'\\\n\t\x00\xffé中'
)
ADVERSARIAL = [
    "fn main(){let x=" + "(" * 1000 + "1" + ")" * 1000 + "}\n",
    "fn f<T>(x:T)->Int{f([x])}\nfn main(){f(1)}\n",
    "const A = B\nconst B = A\nfn main(){A}\n",
    "/*" * 100 + "*/" * 100 + "\nfn main(){}\n",
    "import " + "a\n" * 0 + "x\n",
]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--cases", type=int, default=5000)
    ap.add_argument("--seed", type=int, default=20261219)
    ap.add_argument("--timeout", type=float, default=3.0)
    ap.add_argument("--max-stderr", type=int, default=16384)
    args = ap.parse_args()
    if not HYDROGEN.exists():
        print("compiler not found; run `make` first", file=sys.stderr)
        return 2
    rng = random.Random(args.seed)
    corpus: list[bytes] = []
    for d in CORPUS_DIRS:
        for p in sorted((ROOT / d).glob("*.hydro")):
            try:
                corpus.append(p.read_bytes())
            except OSError:
                pass
    corpus += [s.encode("utf-8", "surrogateescape") for s in ADVERSARIAL]
    if not corpus:
        print("empty corpus", file=sys.stderr)
        return 2
    work = ROOT / ".hydrogen" / "fuzz_campaign"
    work.mkdir(parents=True, exist_ok=True)
    case_path = work / "case.hydro"
    failures = 0
    for i in range(args.cases):
        # Decode with latin1 so arbitrary bytes survive mutation.
        s = bytearray(rng.choice(corpus))
        if rng.random() < 0.6 and len(corpus) > 1:
            other = rng.choice(corpus)
            a = rng.randrange(len(s) + 1)
            b = rng.randrange(len(other) + 1)
            s = s[:a] + other[b:b + rng.randint(1, 200)] + s[a:]
        for _ in range(rng.randint(1, 10)):
            pos = rng.randrange(len(s) + 1) if s else 0
            op = rng.random()
            if not s:
                s = bytearray(b"fn main(){}")
            if op < 0.4:
                s[pos:pos] = "".join(rng.choice(CHARS) for _ in range(rng.randint(1, 20))).encode("utf-8")
            elif op < 0.75:
                del s[pos:pos + rng.randint(1, 30)]
            else:
                a = rng.randrange(len(s))
                chunk = s[a:a + rng.randint(1, 60)]
                s[pos:pos] = chunk
        case_path.write_bytes(bytes(s))
        try:
            r = subprocess.run(
                [str(HYDROGEN), "check", str(case_path)],
                cwd=str(ROOT), capture_output=True, timeout=args.timeout,
            )
        except subprocess.TimeoutExpired:
            failures += 1
            (work / f"timeout_{i}.hydro").write_bytes(bytes(s))
            print(f"FAIL timeout case {i} saved to timeout_{i}.hydro")
            continue
        err = r.stderr
        sanitizer = (b"AddressSanitizer" in err or b"UndefinedBehaviorSanitizer" in err
                     or b"runtime error:" in err)
        if r.returncode not in (0, 1) or len(err) > args.max_stderr or sanitizer:
            failures += 1
            (work / f"crash_{i}.hydro").write_bytes(bytes(s))
            print(f"FAIL case {i}: rc={r.returncode} stderr={len(err)} bytes "
                  f"sanitizer={sanitizer} (saved crash_{i}.hydro)")
            if failures >= 10:
                break
    print(f"fuzz campaign: cases={args.cases} seed={args.seed} failures={failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
