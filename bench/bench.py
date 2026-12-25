"""Compares the index with a full scan of the same file. Needs only Python's standard library.

Each run is a new process, so the times include starting it and loading the index. Everything is
read from the operating system's file cache.
"""

import hashlib
import os
import re
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

BUILD = Path(__file__).parent.parent / "build"
REPEATS = 7
DAY = "2031-03-03T"
QUERIES = {
    "one minute": (DAY + "14:02:00Z", DAY + "14:03:00Z"),
    "one hour": (DAY + "14:00:00Z", DAY + "15:00:00Z"),
    "whole day": (DAY + "00:00:00Z", "2031-03-04T00:00:00Z"),
    "another day": ("2031-03-07T00:00:00Z", "2031-03-08T00:00:00Z"),
}


def run(*args: object) -> tuple[float, float, str]:
    """Milliseconds, peak memory in MB, and what it said on stderr."""
    start = time.perf_counter()
    with tempfile.TemporaryFile() as errors:
        child = subprocess.Popen(
            [str(a) for a in args], stdout=subprocess.DEVNULL, stderr=errors
        )
        _, status, used = os.wait4(child.pid, 0)
        child.returncode = os.waitstatus_to_exitcode(status)
        took = (time.perf_counter() - start) * 1000
        errors.seek(0)
        said = errors.read().decode()
    if child.returncode not in (0, 1):
        sys.exit(f"{args} failed: {said}")
    return took, used.ru_maxrss * (1 if sys.platform == "darwin" else 1024) / 1e6, said


def digest(*args: object) -> str:
    with subprocess.Popen([str(a) for a in args], stdout=subprocess.PIPE) as child:
        found = hashlib.sha256()
        while piece := child.stdout.read(1 << 20):
            found.update(piece)
        return found.hexdigest()


def main() -> None:
    size = int(sys.argv[1]) if len(sys.argv) > 1 else 256
    tool = BUILD / "log-slice"
    with tempfile.TemporaryDirectory(dir=BUILD) as folder:
        cases = [("sorted", size << 20), ("late", size << 20), ("shuffled", size << 20), ("sorted", 1 << 16)]
        print("| Log | Query | Read with index | Index ms | Scan ms | Faster | Build + 1 query ms | Index MB | Scan MB |")
        print("| --- | --- | --- | --- | --- | --- | --- | --- | --- |")
        built = []
        for kind, wanted in cases:
            log = Path(folder, f"{kind}-{wanted}.log")
            with log.open("wb") as out:
                subprocess.run([BUILD / "make-log", kind, str(wanted)], stdout=out, check=True)
            name = f"{kind}, {wanted >> 20} MB" if wanted >= 1 << 20 else f"{kind}, {wanted >> 10} KB"
            runs = [run(tool, "index", log)[:2] for _ in range(3)]
            index = Path(f"{log}.lsx").stat().st_size
            built.append((name, statistics.median(r[0] for r in runs), max(r[1] for r in runs), index, log.stat().st_size))
            for title, (start, end) in QUERIES.items():
                query = (tool, "query", log, "--from", start, "--to", end)
                same = digest(*query)
                if same != digest(*query, "--scan"):
                    sys.exit(f"{name}, {title}: the index and the scan disagree")
                if title == "one hour":  # A third opinion that shares no code.
                    first, last = start[:-1].encode(), end[:-1].encode()
                    with log.open("rb") as lines:
                        matching = hashlib.sha256()
                        for line in lines:
                            if first <= line[:23] < last:
                                matching.update(line)
                    if same != matching.hexdigest():
                        sys.exit(f"{name}, {title}: comparing the text disagrees")
                indexed, scanned = [], []
                for _ in range(REPEATS):  # In turn, so that a slow moment hits both.
                    indexed.append(run(*query, "--stats"))
                    scanned.append(run(*query, "--stats", "--scan"))
                read, total = map(int, re.search(r"read (\d+) of (\d+)", indexed[0][2]).groups())
                a, b = (statistics.median(r[0] for r in x) for x in (indexed, scanned))
                winner = f"index, {b / a:.1f}x" if b > a * 1.05 else f"scan, {a / b:.2f}x" if a > b * 1.05 else "same"
                print(
                    f"| {name} | {title} | {read / total:.2%} | {a:.1f} | {b:.1f} | {winner} | {built[-1][1] + a:.0f}"
                    f" | {max(r[1] for r in indexed):.1f} | {max(r[1] for r in scanned):.1f} |",
                    flush=True,
                )
            log.unlink()
        print("\n| Log | Build ms | Build MB | Index bytes | Share of the log |\n| --- | --- | --- | --- | --- |")
        for name, ms, memory, index, total in built:
            print(f"| {name} | {ms:.0f} | {memory:.1f} | {index:,} | {index / total:.3%} |")


if __name__ == "__main__":
    main()
