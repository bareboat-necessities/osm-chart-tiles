"""Compare two preservation reports. Negative counts flag losses for review."""

import argparse
import json
from pathlib import Path

from audit import preservation


def changes(before, after):
    # Check that both inputs independently account for candidates and retained keys.
    result = dict(before=preservation(before), after=preservation(after), regions={})
    for name in sorted(before.keys() | after.keys()):
        if name not in before or name not in after:
            result["regions"][name] = {
                "coverage": "added" if name in after else "removed"
            }
            continue
        a, b = before[name], after[name]
        diff = {k: b[k] - a[k] for k in ("candidates", "retained") if a[k] != b[k]}
        for field in (
            "candidateFamilies",
            "families",
            "mapped",
            "mappedSource",
            "unmappedPreserved",
            "preserved",
            "unknown",
            "missingMandatory",
            "rejections",
            "excluded",
        ):
            if field not in a or field not in b:
                continue
            x, y = a[field], b[field]
            values = {
                k: y.get(k, 0) - x.get(k, 0)
                for k in sorted(x.keys() | y.keys())
                if x.get(k, 0) != y.get(k, 0)
            }
            if values:
                diff[field] = values
        if diff:
            result["regions"][name] = diff
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    opt = p.parse_args()
    print(
        json.dumps(
            changes(
                json.loads(opt.before.read_bytes()), json.loads(opt.after.read_bytes())
            ),
            indent=2,
        )
    )
