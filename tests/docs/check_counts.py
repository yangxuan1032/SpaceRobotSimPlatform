#!/usr/bin/env python3
"""Cross-check documentation test-count claims against the ctest total.

Used by tools/ci/release_gate.ps1 after `ctest -N` has produced the total.
Keeping this in one script stops README, docs/01 and docs/11 from drifting
apart while the ctest count grows.

Exit code 0 when every claim matches and the docs/07 B list is complete.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ctest_total", type=int, help="value reported by ctest -N")
    args = parser.parse_args()
    total = args.ctest_total
    errors: list[str] = []

    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    readme_counts = {int(match) for match in re.findall(r"\*\*(\d+)/\d+\*\*", readme)}
    if not readme_counts:
        errors.append("README has no bold N/N test count")
    for value in sorted(readme_counts):
        if value != total:
            errors.append(f"README bold count {value} != ctest {total}")

    docs01 = (ROOT / "docs" / "01-architecture.md").read_text(encoding="utf-8")
    match = re.search(r"(\d+)/\d+ 测试", docs01)
    docs01_count = int(match.group(1)) if match else None
    if not match:
        errors.append("docs/01 has no 'N/N 测试' evidence line")
    elif docs01_count != total:
        errors.append(f"docs/01 count {docs01_count} != ctest {total}")

    docs11 = (ROOT / "docs" / "11-module-overview.md").read_text(encoding="utf-8")
    match = re.search(r"## 5\. 测试覆盖（当前 (\d+) 项）", docs11)
    docs11_count = int(match.group(1)) if match else None
    if not match:
        errors.append("docs/11 has no '当前 N 项' test-coverage heading")
    elif docs11_count != total:
        errors.append(f"docs/11 count {docs11_count} != ctest {total}")

    docs07 = (ROOT / "docs" / "07-roadmap-risks.md").read_text(encoding="utf-8")
    b_ids = sorted(int(value) for value in re.findall(r"^\| B(\d+) \|", docs07, re.MULTILINE))
    expected = list(range(1, 17))
    if b_ids != expected:
        errors.append(f"docs/07 B list ids {b_ids} != {expected}")

    if errors:
        for error in errors:
            print(f"counts: {error}", file=sys.stderr)
        return 1
    print(
        f"counts: ctest={total} readme={sorted(readme_counts)[0]} "
        f"docs01={docs01_count} docs11={docs11_count} B_rows={len(b_ids)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
