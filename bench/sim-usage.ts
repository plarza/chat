#!/usr/bin/env bun
// Samples only the given iOS Simulator process on macOS, every quarter second, for `seconds`:
// `bun bench/sim-usage.ts PID SECONDS OUTPUT.json`. No UI automation.
import { dlopen, FFIType } from "bun:ffi";

const [pidArg, secondsArg, output] = Bun.argv.slice(2);
const pid = Number(pidArg);
const seconds = Number(secondsArg);
if (!Number.isInteger(pid) || !(seconds > 0) || !output) {
  console.error("usage: bun bench/sim-usage.ts PID SECONDS OUTPUT.json");
  process.exit(2);
}

const lib = dlopen("/usr/lib/libSystem.B.dylib", {
  mach_timebase_info: { args: [FFIType.ptr], returns: FFIType.i32 },
  proc_pid_rusage: {
    args: [FFIType.i32, FFIType.i32, FFIType.ptr],
    returns: FFIType.i32,
  },
});
const scale = new Uint32Array(2);
if (lib.symbols.mach_timebase_info(scale) !== 0)
  throw new Error("mach_timebase_info");
const tick = scale[0]! / scale[1]! / 1e9;

type Row = { s: number; cpu: number; mb: number; footprint: number };
const rows: Row[] = [];
const start = performance.now();
let identity = 0n;
let initial = 0;
let elapsed = 0;
for (;;) {
  // Darwin's rusage_info_v2 (flavor 2) starts with a UUID followed by 64-bit counters.
  const values = new BigUint64Array(32);
  if (lib.symbols.proc_pid_rusage(pid, 2, values))
    throw new Error(`proc_pid_rusage: no process ${pid}`);
  elapsed = (performance.now() - start) / 1000;
  if (rows.length && values[10] !== identity) throw new Error("app restarted");
  identity = values[10]!;
  const cpu = tick * Number(values[2]! + values[3]!);
  if (!rows.length) initial = cpu;
  rows.push({
    s: elapsed,
    cpu: cpu - initial,
    mb: Number(values[8]) / 1e6,
    footprint: Number(values[9]) / 1e6,
  });
  if (elapsed >= seconds) break;
  await Bun.sleep(250);
}

/** The trapezoid-weighted mean of one column over the run. */
const mean = (key: keyof Row) =>
  rows
    .slice(1)
    .reduce(
      (sum, b, i) => sum + (rows[i]![key] + b[key]) * 0.5 * (b.s - rows[i]!.s),
      0,
    ) /
  (elapsed - rows[0]!.s);

const metrics = {
  seconds: elapsed,
  meanMB: mean("mb"),
  meanFootprintMB: mean("footprint"),
  cpuSeconds: rows[rows.length - 1]!.cpu,
  meanCPUPercent: (rows[rows.length - 1]!.cpu * 100) / elapsed,
};
console.log(metrics);
// Every value is a float, written as Python wrote them: whole numbers keep ".0".
const text = JSON.stringify({ metrics, rows }, null, 2).replace(
  /(?<=": )(-?\d+)(?=,?\n)/g,
  "$1.0",
);
await Bun.write(output, `${text}\n`);
