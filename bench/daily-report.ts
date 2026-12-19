#!/usr/bin/env bun
// Summarizes daily.ts, sim-usage.ts and CHAT_BENCHMARK probe output into daily-results.json.
// Numbers follow Python's rules, which the report was first written with: a mean is exact and then
// rounded once, round() breaks exact ties to even, and a whole number stays an int unless it came
// from a float (2.0).
import { join } from "node:path";

/** A float whose value is a whole number: printed with ".0". Other floats are plain numbers. */
class Float {
  constructor(readonly v: number) {}
  valueOf() {
    return this.v;
  }
}
type Num = number | Float;
const val = (x: Num) => +x;
/** True for a Python float: any non-integer number, or a Float. */
const isFloat = (x: Num) => x instanceof Float || !Number.isInteger(x);
const float = (v: number): Num => (Number.isInteger(v) ? new Float(v) : v);

const base = import.meta.dir;
const data = join(base, ".data");
const readJson = async (path: string): Promise<any> =>
  JSON.parse(await Bun.file(path).text(), (_k, v, ctx?: { source?: string }) =>
    typeof v === "number" && /[.eE]/.test(ctx?.source ?? "") ? float(v) : v,
  );

/** A double as an exact ratio m / 2^k. */
function exact(x: number): [bigint, bigint] {
  const view = new DataView(new ArrayBuffer(8));
  view.setFloat64(0, x);
  const bits = view.getBigUint64(0);
  const sign = bits >> 63n ? -1n : 1n;
  const e = Number((bits >> 52n) & 0x7ffn);
  const frac = bits & ((1n << 52n) - 1n);
  const m = e === 0 ? frac : frac | (1n << 52n);
  const shift = BigInt(1075 - (e === 0 ? 1 : e)); // x = m * 2^(e - 1075)
  return [sign * m, 1n << shift];
}

/** The double nearest num / den, ties to even. */
function ratioToDouble(num: bigint, den: bigint): number {
  if (num === 0n) return 0;
  const neg = num < 0n !== den < 0n;
  let [n, d] = [num < 0n ? -num : num, den < 0n ? -den : den];
  // Scale so the quotient has 54 bits: 53 kept and one to round with, plus the remainder.
  let shift = n.toString(2).length - d.toString(2).length - 54;
  if (shift > 0) d <<= BigInt(shift);
  else n <<= BigInt(-shift);
  let q = n / d;
  while (q >= 1n << 54n) {
    d <<= 1n;
    shift++;
    q = n / d;
  }
  while (q < 1n << 53n) {
    n <<= 1n;
    shift--;
    q = n / d;
  }
  const rest = n % d !== 0n;
  let m = q >> 1n;
  if (q & 1n && (rest || m & 1n)) m++;
  const out = Number(m) * 2 ** (shift + 1);
  return neg ? -out : out;
}

/** Python's statistics.mean: exact, rounded once; an int when every value is and the mean is whole. */
function mean(values: Num[]): Num {
  let [num, den] = [0n, 1n];
  for (const x of values) {
    const [n, d] = exact(val(x));
    [num, den] = [num * d + n * den, den * d];
  }
  den *= BigInt(values.length);
  if (values.every((x) => !isFloat(x)) && num % den === 0n)
    return Number(num / den);
  return float(ratioToDouble(num, den));
}

/** Python's round(x, digits) for a float: the exact value, exact ties to even. An int stays an int. */
function round(x: Num, digits: number): Num {
  if (!isFloat(x)) return x;
  const v = val(x);
  const exactDigits = v.toFixed(100);
  const point = exactDigits.indexOf(".");
  const rest = exactDigits.slice(point + 1 + digits);
  if (/^50*$/.test(rest)) {
    const kept = exactDigits.slice(0, point + 1 + digits);
    const last = Number(kept[kept.length - 1]);
    const down = Number(kept);
    return float(
      last % 2 === 0
        ? down
        : Number((Math.abs(down) + 10 ** -digits).toFixed(digits)) *
            Math.sign(v),
    );
  }
  return float(Number(v.toFixed(digits)));
}

/** Python's statistics.median. */
function median(values: Num[]): Num {
  const s = [...values].sort((a, b) => val(a) - val(b));
  const n = s.length;
  return n % 2
    ? s[(n - 1) / 2]!
    : float((val(s[n / 2 - 1]!) + val(s[n / 2]!)) / 2);
}

function summary(values: Num[]) {
  const ordered = [...values].sort((a, b) => val(a) - val(b));
  return {
    n: values.length,
    mean: round(mean(values), 2),
    p95: round(ordered[Math.ceil(values.length * 0.95) - 1]!, 2),
    worst: round(ordered[ordered.length - 1]!, 2),
  };
}

const groupBy = () => new Map<string, Num[]>();
const push = (m: Map<string, Num[]>, k: string, v: Num) =>
  (m.get(k) ?? m.set(k, []).get(k)!).push(v);
const mapValues = <T>(
  m: Map<string, Num[]>,
  f: (v: Num[]) => T,
  sorted = false,
) =>
  Object.fromEntries(
    (sorted
      ? [...m].sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
      : [...m]
    ).map(([k, v]) => [k, f(v)]),
  );

async function workload(labels: string[]) {
  const logs = await Promise.all(
    labels.map((label) => readJson(join(data, `${label}.json`))),
  );
  const metrics: Record<string, Num>[] = logs.map((log) => log.metrics);
  const combined = Object.fromEntries(
    Object.keys(metrics[0]!)
      .filter((key) => metrics.every((row) => key in row))
      .map((key) => [key, round(mean(metrics.map((row) => row[key]!)), 3)]),
  );
  const result: Record<string, unknown> = {
    mean: combined,
    runs: Object.fromEntries(labels.map((label, i) => [label, metrics[i]])),
  };
  if ("events" in logs[0]) {
    const feedback = groupBy();
    const ready = groupBy();
    for (const log of logs) {
      for (const [action, , elapsed] of log.events) {
        push(feedback, action, elapsed);
        push(feedback, "all", elapsed);
      }
      for (const [action, elapsed] of Object.entries(log.latency))
        push(ready, action, elapsed as Num);
    }
    result.feedbackMs = mapValues(feedback, summary);
    result.selectorMs = mapValues(ready, summary);
    result.mounted = logs.map((log) => log.mounted ?? null);
    result.listed = logs.map((log) => log.total ?? null);
  }
  return result;
}

const lines = async (path: string) =>
  (await Bun.file(path).text())
    .split(/\r?\n/)
    .filter((line, i, all) => line !== "" || i < all.length - 1)
    .map((line) =>
      JSON.parse(line, (_k, v, ctx?: { source?: string }) =>
        typeof v === "number" && /[.eE]/.test(ctx?.source ?? "") ? float(v) : v,
      ),
    );

async function interactions() {
  const samples = await lines(join(data, "interactions.jsonl"));
  const groups = groupBy();
  for (const sample of samples)
    push(
      groups,
      ["suite", "size", "control", "event"]
        .map((field) => sample[field])
        .join("/"),
      sample.ms,
    );
  return {
    overall: summary(samples.map((sample) => sample.ms)),
    over100: samples.filter((sample) => val(sample.ms) > 100).length,
    byControl: mapValues(groups, summary, true),
  };
}

async function touchTimings() {
  const rows = await lines(join(data, "touch.jsonl"));
  const groups = groupBy();
  for (const row of rows)
    for (const field of ["dispatch", "frame", "ms"])
      if (field in row) push(groups, `${row.event}/${field}`, row[field]);
  return mapValues(groups, summary, true);
}

/** A CSV with a header row, as Python's csv.DictReader reads the simple files the probe writes. */
async function probe(label: string) {
  const [header, ...rows] = (await Bun.file(join(data, `${label}.csv`)).text())
    .split(/\r?\n/)
    .filter((line) => line !== "")
    .map((line) => line.split(","));
  const samples = groupBy();
  for (const row of rows) {
    const event = Object.fromEntries(header!.map((h, i) => [h, row[i] ?? ""]));
    let phase = event.phase!;
    if (phase === "messages" && event.gesture === "1") phase = "firstMessages";
    push(samples, phase, round(float(Number(event.ms)), 2));
  }
  return Object.fromEntries(samples);
}

/** Python's json.dumps(x, indent=2): floats keep ".0", and a float's repr switches to exponents at 1e16. */
function dumps(x: unknown, level = 0): string {
  const pad = (l: number) => " ".repeat(2 * l);
  if (x === null || x === undefined) return "null";
  if (x instanceof Float || typeof x === "number") {
    const v = val(x as Num);
    if (!isFloat(x as Num)) return String(v);
    const [mantissa, exp] = v.toExponential().split("e") as [string, string];
    const e = Number(exp);
    if (e < -4 || e >= 16)
      return `${mantissa}e${e < 0 ? "-" : "+"}${String(Math.abs(e)).padStart(2, "0")}`;
    const s = String(v);
    return s.includes(".") ? s : `${s}.0`;
  }
  if (typeof x === "boolean") return String(x);
  if (typeof x === "string") return JSON.stringify(x);
  const entries = Array.isArray(x)
    ? x.map((v) => dumps(v, level + 1))
    : Object.entries(x as object).map(
        ([k, v]) => `${JSON.stringify(k)}: ${dumps(v, level + 1)}`,
      );
  const [open, close] = Array.isArray(x) ? ["[", "]"] : ["{", "}"];
  return entries.length
    ? `${open}\n${pad(level + 1)}${entries.join(`,\n${pad(level + 1)}`)}\n${pad(level)}${close}`
    : open + close;
}

const report: Record<string, any> = {
  baseline: "a6c34a8",
  web: {
    before: await workload(["day0", "day01"]),
    inboxExperiment: await workload(["day1", "day11"]),
    after: await workload(["day2", "day21"]),
    blank: await workload(["blank"]),
  },
  simulator: {
    before: await workload(["ios0", "ios01"]),
    restoredLoginBefore: await workload(["iosref", "iosref1"]),
    inboxExperiment: await workload(["ios1", "ios11"]),
    after: await workload(["ios2", "ios21"]),
    frameOpportunityMs: Object.fromEntries(
      await Promise.all(
        ["ios-probe", "ios-probe2", "ios-probe3", "ios-probe4"].map(
          async (label) => [label, await probe(label)],
        ),
      ),
    ),
  },
};
report.browserTests = await interactions();
report.isolatedTouchMs = await touchTimings();
report.resize500BatchesMs = await readJson(join(data, "resize.json"));
for (const row of report.resize500BatchesMs)
  row.medianRatio = round(
    float(val(median(row.before)) / val(median(row.after))),
    2,
  );
await Bun.write(join(base, "daily-results.json"), `${dumps(report)}\n`);
