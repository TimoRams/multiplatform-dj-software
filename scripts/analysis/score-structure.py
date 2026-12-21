#!/usr/bin/env python3
"""Score BrockDJ --structure-analysis JSON against source-timeline annotations."""

import argparse
import json
import math
import re
import statistics
from pathlib import Path


def ratios(matches, predicted, reference):
    return {
        "precision": matches / predicted if predicted else None,
        "recall": matches / reference if reference else None,
        "f1": 2 * matches / (predicted + reference) if predicted + reference else None,
    }


def match_times(reference, predicted, tolerance):
    if any(not math.isfinite(t) or t < 0 for t in reference + predicted):
        raise ValueError("Invalid source timestamp")
    reference, predicted = sorted(set(reference)), sorted(set(predicted))
    i = j = run = longest = 0
    errors = []
    while i < len(reference) and j < len(predicted):
        difference = predicted[j] - reference[i]
        if abs(difference) <= tolerance:
            i += 1
            j += 1
            run += 1
            longest = max(longest, run)
            errors.append(difference)
        else:
            if difference < 0:
                j += 1
            else:
                i += 1
            run = 0
    absolute = sorted(abs(x)*1000 for x in errors)
    return {
        "extra": len(predicted)-len(errors),
        "missing": len(reference)-len(errors),
        "medianMs": statistics.median(absolute) if errors else None,
        "p95Ms": absolute[math.ceil(.95*len(errors))-1] if errors else None,
        "matchedDriftMs": (errors[-1]-errors[0])*1000 if len(errors)>1 else None,
        **ratios(len(errors), len(predicted), len(reference)),
        "rmsMs": 1000 * math.sqrt(sum(x * x for x in errors) / len(errors)) if errors else None,
        "longestContinuousCoverage": longest / len(reference) if reference else None,
    }


def intervals(sections):
    result = []
    for section in sorted(sections, key=lambda section: section["start"]):
        start, end = section["start"], section["end"]
        if (not math.isfinite(start) or not math.isfinite(end) or start < 0 or start >= end
                or (result and start < result[-1][1] - 1e-5)):
            raise ValueError("Section intervals must be finite, positive and non-overlapping")
        # Adjacent edges can differ by less than the output precision.
        start = max(start, result[-1][1]) if result else start
        result.append((start, end, section["label"].casefold()))
    return result


def score_labels(reference, predicted):
    reference, predicted = intervals(reference), intervals(predicted)
    labels = sorted({label for _, _, label in reference + predicted})
    expected = dict.fromkeys(labels, 0.0)
    actual, correct = expected.copy(), expected.copy()
    for start, end, label in reference:
        expected[label] += end - start
    for start, end, label in predicted:
        actual[label] += end - start
    i = j = 0
    while i < len(reference) and j < len(predicted):
        start, end, label = reference[i]
        other_start, other_end, other_label = predicted[j]
        if label == other_label:
            correct[label] += max(0.0, min(end, other_end) - max(start, other_start))
        if end <= other_end:
            i += 1
        if other_end <= end:
            j += 1
    return {
        "accuracy": sum(correct.values()) / sum(expected.values()) if sum(expected.values()) else None,
        "perClass": {label: ratios(correct[label], actual[label], expected[label]) for label in labels},
    }


def boundaries(sections):
    return [start for start, _, _ in intervals(sections)[1:]]


def parse_key(value):
    """Camelot or a note name and mode as used by the GiantSteps key annotations."""
    token = value.strip().lower().replace("♭", "b").replace("♯", "#")
    if token in ("", "unknown", "none", "n"):
        return None
    wheel = re.fullmatch(r"(1[0-2]|[1-9])([ab])", token)
    if wheel:
        minor = wheel[2] == "a"
        return ((8 if minor else 11) + (int(wheel[1])-1)*7) % 12, minor
    match = re.fullmatch(r"([a-g])([b#]?)[ :]*(m|minor|min|major|maj)?", token)
    if not match:
        raise ValueError(f"Unknown key notation {value!r}")
    pitch = dict(zip("cdefgab", (0, 2, 4, 5, 7, 9, 11)))[match[1]]
    return (pitch + {"": 0, "#": 1, "b": -1}[match[2]]) % 12, match[3] in ("m","minor","min")


def score_key(reference, predicted):
    return key_relation(parse_key(reference), parse_key(predicted))


def key_relation(actual, estimate):
    relation, weight = "other", 0.
    if actual == estimate:
        relation, weight = "exact", 1.
    elif actual is None or estimate is None:
        relation = "unknown"
    elif actual[1] == estimate[1] and (estimate[0] - actual[0]) % 12 == 7:
        relation, weight = "fifth", .5
    elif actual[1] != estimate[1]:
        if (estimate[0] - actual[0]) % 12 == (3 if actual[1] else 9):
            relation, weight = "relative", .3
        elif actual[0] == estimate[0]:
            relation, weight = "parallel", .2
    return {"relation": relation, "exact": actual == estimate, "weighted": weight}


def key_intervals(rows, *, model):
    result = []
    for row in sorted(rows, key=lambda x: x["start"]):
        start, end = row["start"], row["end"]
        if not (math.isfinite(start) and math.isfinite(end) and 0 <= start < end):
            raise ValueError("Invalid key interval")
        if result and result[-1][1] > start:
            raise ValueError("Overlapping key intervals")
        if model:
            if type(row["root"]) is not int or not 0 <= row["root"] < 12 or type(row["minor"]) is not bool:
                raise ValueError("Expected root 0..11 and a boolean minor field")
            key = row["root"], row["minor"]
        else:
            key = parse_key(row["key"])
        result.append((start, end, key))
    return result


def score_key_regions(reference, predicted):
    """Duration-weighted scores on annotated intervals only. Gaps are abstentions."""
    truth = key_intervals(reference, model=False)
    found = key_intervals(predicted, model=True)
    total = known = exact = weighted = covered = unknown_correct = 0.
    changes, guesses = [], []
    cursor = 0
    for i, (start, end, key) in enumerate(truth):
        total += end - start
        if key is not None:
            known += end - start
        if (i and truth[i-1][1] == start and key is not None and
                truth[i-1][2] is not None and key != truth[i-1][2]):
            changes.append(start)
        pos = start
        while cursor < len(found) and found[cursor][1] <= start:
            cursor += 1
        j = cursor
        while j < len(found) and found[j][0] < end:
            left, right, estimate = found[j]
            if (j and start <= left and found[j-1][1] == left and estimate != found[j-1][2]
                    and (left > start or (i and truth[i-1][1] == start))):
                guesses.append(left)
            seconds = min(end, right) - max(left, start)
            if key is None:
                unknown_correct += max(0., left - pos)
            else:
                result = key_relation(key, estimate)
                covered += seconds
                exact += seconds * result["exact"]
                weighted += seconds * result["weighted"]
            pos = min(end, right)
            j += 1
        if key is None:
            unknown_correct += end - pos
    return {
        "annotatedSeconds": total,
        "knownSeconds": known,
        "knownCoverage": covered / known if known else None,
        "exact": exact / known if known else None,
        "weighted": weighted / known if known else None,
        "unknownAccuracy": unknown_correct / (total - known) if total > known else None,
        "directChanges": {str(t): match_times(changes, guesses, t) for t in (1., 4.)},
    }


def score(reference, predicted):
    result = {}
    if "keyRegions" in reference:
        result["keyRegions"] = score_key_regions(reference["keyRegions"],
                                                  predicted.get("keyEvidence", {}).get("regions", []))
    if "key" in reference:
        result["key"] = score_key(reference["key"], predicted["key"])
    for key, tolerances in (("beats", (.005, .020, .070)), ("downbeats", (.070,))):
        if key in reference:
            result[key] = {str(t): match_times(reference[key], predicted[key], t) for t in tolerances}
    if reference.get("bpm", 0) > 0:
        bpm_ratio = predicted["bpm"] / reference["bpm"]
        result["relativeTempoError"] = abs(1 - bpm_ratio)
        result["bpmError"] = predicted["bpm"] - reference["bpm"]
        result["tempoOctaveError"] = min(abs(bpm_ratio / octave - 1) for octave in (.5, 2)) <= .04
    if "sections" in reference:
        truth, found = boundaries(reference["sections"]), boundaries(predicted["sections"])
        result["sectionBoundaries"] = {str(t): match_times(truth, found, t) for t in (.5, 3.0)}
        result["sectionLabels"] = score_labels(reference["sections"], predicted["sections"])
    if "phraseStarts" in reference:
        found = [position for section in predicted["sections"] for position in section.get("phraseStarts", [])]
        result["withinSectionPhraseBoundaries"] = {
            str(t): match_times(reference["phraseStarts"], found, t) for t in (.5, 2.0)
        }
    return result


def score_vocal_conflicts(reference, predicted):
    vocal_intervals = [(start, end) for start, end, label in intervals(reference) if label == "sing"]
    vocal_seconds_as_instrumental = 0.0
    sustained_mistakes = low_vocal_changes = 0
    for section in predicted:
        start, end = section["start"], section["end"]
        voiced = sum(max(0.0, min(b, end) - max(a, start)) for a, b in vocal_intervals)
        fraction = voiced / (end - start)
        actual = section["label"].casefold()
        evidence = section.get("evidence", {}).get("classification", {})
        original = evidence.get("originalLabel", actual).casefold()
        if actual == "instrumental":
            vocal_seconds_as_instrumental += voiced
            sustained_mistakes += fraction >= .70
        elif original == "instrumental" and fraction <= .15:
            low_vocal_changes += 1
    return {
        "annotatedVocalSecondsLabelledInstrumental": vocal_seconds_as_instrumental,
        "instrumentalSectionsAtLeast70PercentVocals": sustained_mistakes,
        "relabelledInstrumentalSectionsAtMost15PercentVocals": low_vocal_changes,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path)
    parser.add_argument("predictions", type=Path, nargs="+")
    parser.add_argument("--giantsteps", choices=("key", "tempo"),
                        help="Reference is a single GiantSteps .key or .bpm annotation")
    parser.add_argument("--jamendo-vocals", action="store_true",
                        help="Use Jamendo sing/nosing interval annotations in the reference .lab file")
    arguments = parser.parse_args()
    annotation = arguments.reference.read_text(encoding="utf-8")
    if arguments.giantsteps:
        if arguments.jamendo_vocals:
            parser.error("Select one annotation format")
        reference = ({"key": annotation.strip()} if arguments.giantsteps == "key"
                     else {"bpm": float(annotation.strip())})
    elif arguments.jamendo_vocals:
        labels = (line.split() for line in annotation.splitlines() if line.strip())
        reference = [{"start": float(a), "end": float(b), "label": label} for a, b, label in labels]
    else:
        reference = json.loads(annotation)
    reports = {}
    for path in arguments.predictions:
        predicted = json.loads(path.read_text(encoding="utf-8"))
        reports[str(path)] = {
            "beatEngine": predicted.get("beatEngine"),
            "structureSources": sorted({x.get("source", "") for x in predicted["sections"]}),
            "seconds": predicted.get("seconds"),
            **(score_vocal_conflicts(reference, predicted["sections"]) if arguments.jamendo_vocals
               else score(reference, predicted)),
        }
    print(json.dumps(reports, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
