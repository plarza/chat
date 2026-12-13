"""Summarize daily.ts, sim-usage.py and CHAT_BENCHMARK probe output."""
import csv
import json
import math
from collections import defaultdict
from pathlib import Path
from statistics import mean, median

base = Path(__file__).resolve().parent
data = base / ".data"


def summary(values):
    ordered = sorted(values)
    return dict(n=len(values), mean=round(mean(values), 2),
                p95=round(ordered[math.ceil(len(values)*0.95)-1], 2),
                worst=round(ordered[-1], 2))


def workload(labels):
    logs = [json.loads((data / (label + ".json")).read_text()) for label in labels]
    metrics = [log["metrics"] for log in logs]
    combined = {key: round(mean(row[key] for row in metrics), 3)
                for key in metrics[0] if all(key in row for row in metrics)}
    result = dict(mean=combined, runs=dict(zip(labels, metrics)))
    if "events" in logs[0]:
        feedback = defaultdict(list)
        ready = defaultdict(list)
        for log in logs:
            for action, event, elapsed in log["events"]:
                feedback[action].append(elapsed)
                feedback["all"].append(elapsed)
            for action, elapsed in log["latency"].items():
                ready[action].append(elapsed)
        result["feedbackMs"] = {name: summary(values) for name, values in feedback.items()}
        result["selectorMs"] = {name: summary(values) for name, values in ready.items()}
        result["mounted"] = [log.get("mounted") for log in logs]
        result["listed"] = [log.get("total") for log in logs]
    return result


def interactions():
    samples = [json.loads(line) for line in (data / "interactions.jsonl").read_text().splitlines()]
    groups = defaultdict(list)
    for sample in samples:
        key = "/".join(sample[field] for field in ("suite", "size", "control", "event"))
        groups[key].append(sample["ms"])
    return dict(overall=summary([sample["ms"] for sample in samples]),
                over100=sum(sample["ms"] > 100 for sample in samples),
                byControl={k: summary(v) for k, v in sorted(groups.items())})


def touch_timings():
    rows = [json.loads(line) for line in (data / "touch.jsonl").read_text().splitlines()]
    groups = defaultdict(list)
    for row in rows:
        for field in ("dispatch", "frame", "ms"):
            if field in row:
                groups[row["event"] + "/" + field].append(row[field])
    return {key: summary(values) for key, values in sorted(groups.items())}


def probe(label):
    with (data / (label + ".csv")).open() as file:
        events = list(csv.DictReader(file))
    samples = defaultdict(list)
    for event in events:
        phase = event["phase"]
        if phase == "messages" and event["gesture"] == "1":
            phase = "firstMessages"
        samples[phase].append(round(float(event["ms"]), 2))
    return samples


if __name__ == "__main__":
    report = {
        "baseline": "a6c34a8",
        "web": {
            "before": workload(["day0", "day01"]),
            "inboxExperiment": workload(["day1", "day11"]),
            "after": workload(["day2", "day21"]),
            "blank": workload(["blank"]),
        },
        "simulator": {
            "before": workload(["ios0", "ios01"]),
            "restoredLoginBefore": workload(["iosref", "iosref1"]),
            "inboxExperiment": workload(["ios1", "ios11"]),
            "after": workload(["ios2", "ios21"]),
            "frameOpportunityMs": {label: probe(label) for label in
                                   ["ios-probe", "ios-probe2", "ios-probe3", "ios-probe4"]},
        }
    }
    report["browserTests"] = interactions()
    report["isolatedTouchMs"] = touch_timings()
    report["resize500BatchesMs"] = json.loads((data / "resize.json").read_text())
    for row in report["resize500BatchesMs"]:
        row["medianRatio"] = round(median(row["before"]) / median(row["after"]), 2)
    (base / "daily-results.json").write_text(json.dumps(report, indent=2) + "\n")
