#!/usr/bin/env python3
"""Write the README's badges as files for shields.io's "endpoint" badge:

    tools/badges.py GCOVR_JSON PYTHON_COVERAGE API_REPORT OUT

GCOVR_JSON is gcovr's --json-summary, PYTHON_COVERAGE the text pytest --cov
prints and API_REPORT what tools/api_report.sh prints. CI puts the files on the
branch "badges"; see docs/BUILDING.md, "Checks".
"""

import json
import re
import sys
from pathlib import Path


def colour(percent):
    steps = ((80, "brightgreen"), (65, "green"), (50, "yellow"), (0, "orange"))
    return next(c for least, c in steps if percent >= least)


def coverage(gcovr, pytest):
    cpp = round(json.loads(gcovr)["line_percent"])
    total = re.search(r"^TOTAL\s.*?(\d+)%\s*$", pytest, re.MULTILINE)
    if not total:
        sys.exit("no TOTAL line in the Python coverage")
    python = int(total[1])
    return {"label": "coverage", "message": f"C++ {cpp}% | Python {python}%", "color": colour(min(cpp, python))}


def api(report):
    """What the latest change to main did to the three interfaces."""
    parts = re.split(r"^### (.+)$", report, flags=re.MULTILINE)
    sections = dict(zip(parts[1::2], parts[2::2]))
    names = {"Protocol": "protocol", "Python API": "Python", "Plugin API": "plugins"}
    if set(sections) != set(names):
        sys.exit(f"unexpected sections in the API report: {sorted(sections)}")
    broken = [names[s] for s in names if "**Breaking" in sections[s]]
    unknown = [names[s] for s in names if re.search(r"^(Could not be|Not) compared|^There is no data", sections[s],
                                                    re.MULTILINE)]
    if broken:
        message, shade = "breaking: " + ", ".join(broken), "orange"
    elif unknown:
        message, shade = "not compared: " + ", ".join(unknown), "lightgrey"
    else:
        message, shade = "compatible", "brightgreen"
    return {"label": "API, latest change", "message": message, "color": shade}


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    gcovr, pytest, report = (Path(p).read_text(encoding="utf-8") for p in sys.argv[1:4])
    out = Path(sys.argv[4])
    out.mkdir(parents=True, exist_ok=True)
    for name, badge in (("coverage", coverage(gcovr, pytest)), ("api", api(report))):
        (out / f"{name}.json").write_text(json.dumps({"schemaVersion": 1, **badge}) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
