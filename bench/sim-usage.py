"""Sample only the specified iOS Simulator process on macOS. No UI automation."""
import ctypes as c
import json
import sys
import time
from pathlib import Path

pid, seconds, output = int(sys.argv[1]), float(sys.argv[2]), Path(sys.argv[3])
lib = c.CDLL(None, use_errno=True)
scale = (c.c_uint32 * 2)()
assert lib.mach_timebase_info(c.byref(scale)) == 0
tick = scale[0] / scale[1] / 1e9
rows = []
start = time.monotonic()
while True:
    # Darwin rusage_info_v2 starts with a UUID followed by 64-bit counters.
    values = (c.c_uint64 * 32)()
    if lib.proc_pid_rusage(pid, 2, c.byref(values)):
        raise OSError(c.get_errno(), 'proc_pid_rusage')
    elapsed = time.monotonic() - start
    if rows and values[10] != identity:
        raise RuntimeError('app restarted')
    identity = values[10]
    cpu = tick * (values[2] + values[3])
    if not rows:
        initial = cpu
    rows.append(dict(s=elapsed, cpu=cpu-initial, mb=values[8]/1e6, footprint=values[9]/1e6))
    if elapsed >= seconds:
        break
    time.sleep(0.25)

def mean(key):
    return sum((a[key]+b[key])*.5*(b['s']-a['s']) for a,b in zip(rows,rows[1:]))/(elapsed-rows[0]['s'])

metrics = dict(seconds=elapsed, meanMB=mean('mb'), meanFootprintMB=mean('footprint'),
               cpuSeconds=rows[-1]['cpu'], meanCPUPercent=rows[-1]['cpu']*100/elapsed)
print(metrics)
output.write_text(json.dumps(dict(metrics=metrics, rows=rows), indent=2)+'\n')
