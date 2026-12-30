// Loaded into an app as it starts, the same into both: writes down when the loader is through and the program itself begins. In the simulator the loader works through
// every library of the system one by one, some seconds of processor time, which a phone has done ahead of time; what comes after it is the app's own.
#include <fcntl.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
__attribute__((constructor)) static void begin(void) {
  const char *file = getenv("BEGIN_FILE");
  mach_timebase_info_data_t b;
  mach_timebase_info(&b);
  char line[64];
  int n = snprintf(line, sizeof line, "%d %.6f\n", getpid(), (double)mach_continuous_time() * b.numer / b.denom / 1e9), f = file ? open(file, O_WRONLY | O_APPEND | O_CREAT, 0644) : -1;
  if (f >= 0) write(f, line, (size_t)n), close(f);
}
