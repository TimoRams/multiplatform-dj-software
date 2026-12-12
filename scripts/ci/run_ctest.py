"""Run a platform preset and classify only known presentation assertions as warnings."""
import os
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

ADVISORY = {"ui_layout", "ui_scale", "waveform_visual_style"}


def classify(report, code, strict):
    cases = report.findall("testcase")
    if not cases or len(cases) != int(report.get("tests", "-1")):
        raise ValueError("Empty or incomplete CTest report")
    warnings, errors = [], []
    for case in cases:
        name = case.attrib["name"]
        failure = case.find("failure")
        if case.find("error") is not None:
            errors.append(name)
        elif failure is not None:
            # CTest reports timeouts, missing binaries and process crashes separately.
            assertion = any(line.startswith("FAIL: ") for line in
                            case.findtext("system-out", "").splitlines())
            if (not strict and name in ADVISORY and failure.get("message") == "Failed"
                    and assertion):
                warnings.append(name)
            else:
                errors.append(name)
        elif case.get("status") not in ("run", "passed") and case.find("skipped") is None:
            errors.append(name)
    if code and not (code == 8 and warnings and not errors
                     and int(report.get("failures", "-1")) == len(warnings)):
        errors.append(f"CTest exit {code}")
    return warnings, errors


def main(preset, *filters):
    directory = Path(os.environ["CI_BUILD_DIR"]).resolve()
    report = directory / "Testing" / "platform.xml"
    report.parent.mkdir(exist_ok=True, parents=True)
    report.unlink(missing_ok=True)
    result = subprocess.run(["ctest", "--preset", preset, "--no-tests=error",
                             "--output-junit", str(report), *filters])
    strict = os.getenv("GITHUB_REF", "").startswith("refs/tags/")
    warnings, errors = classify(ET.parse(report).getroot(), result.returncode, strict)
    for name in warnings:
        print(f"::warning title=Presentation check::{name} failed. See platform.xml.")
    for name in errors:
        print(f"::error title=Required check::{name}")
    if warnings or errors:
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
            print("diagnostics=true", file=output)
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            for label, names in [("Warnings", warnings), ("Required failures", errors)]:
                if names:
                    print(f"**{label}** — {', '.join(names)}\n", file=summary)
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
