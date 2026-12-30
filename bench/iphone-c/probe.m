// Watches one app in a simulator from outside it, so that the same tool measures any build of any app: nothing of it runs inside the app.
//   probe UDID EXECUTABLE BUNDLE-ID OUT        until it gets a TERM
// OUT.jsonl: {"k":"proc","t":start,"pid":…}  {"k":"use","t":…,"mem":bytes,"cpu":s,"wake":…,"wr":bytes,"threads":n}  every 100 ms, from the kernel
// OUT.bin: every frame the simulator's screen shows, by CoreSimulator's own callbacks (those Simulator.app draws from): 8 bytes of time, 1 whether any pixel is another
//   than in the frame before, 1 the kind, 6 of nothing, and the brightness of each cell: 64 x 140 of them, or while OUT.fine is there a picture a sixth as large, 201 x 437.
// All times are seconds of mach_continuous_time since boot; the runner in the simulator reads the same clock. From ~/aza/rebuild/bench/tools/probe.m.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOSurface/IOSurface.h>
#import <libproc.h>
#import <sys/resource.h>
#import <mach/mach_time.h>
#import <sys/sysctl.h>
#import <dlfcn.h>
#import <objc/message.h>

static double now(void) { static mach_timebase_info_data_t b; if (!b.denom) mach_timebase_info(&b); return (double)mach_continuous_time() * b.numer / b.denom / 1e9; }
static double wallToClock(double wall) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return now() - (t.tv_sec + t.tv_nsec / 1e9 - wall); }
static FILE *out; static dispatch_queue_t outq;
static void emit(NSString *s) { dispatch_async(outq, ^{ fputs(s.UTF8String, out); fputc('\n', out); fflush(out); }); }

enum { W = 64, H = 140, FW = 201, FH = 437 };
static FILE *bin; static NSString *fine; static double looked; static BOOL isFine;
/// Whether anything at all changed since the last frame: every fourth row, whole.
static BOOL differs(const uint8_t *px, size_t w, size_t h, size_t row) {
    static uint64_t was; uint64_t x = 1469598103934665603ull;
    for (size_t y = 0; y < h; y += 4) { const uint64_t *p = (const uint64_t *)(px + y * row); for (size_t i = 0; i < w / 2; i++) x = (x ^ p[i]) * 1099511628211ull; }
    BOOL d = x != was; was = x; return d;
}
static void frame(double t, const uint8_t *px, size_t w, size_t h, size_t row) {
    if (t - looked > .02) looked = t, isFine = access(fine.fileSystemRepresentation, F_OK) == 0;
    int gw = isFine ? FW : W, gh = isFine ? FH : H, n = isFine ? 3 : 6;
    size_t size = 16 + (size_t)gw * gh; uint8_t *g = calloc(1, size);
    memcpy(g, &t, 8); g[8] = differs(px, w, h, row); g[9] = isFine;
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) {
        unsigned s = 0;
        for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {
            const uint8_t *p = px + (size_t)((y + (j + .5) / n) * h / gh) * row + (size_t)((x + (i + .5) / n) * w / gw) * 4;
            s += (p[0] * 29 + p[1] * 150 + p[2] * 77) >> 8;
        }
        g[16 + y * gw + x] = s / (n * n);
    }
    dispatch_async(outq, ^{ fwrite(g, 1, size, bin); free(g); });
}

static pid_t root; static double rootStart; static pid_t (*responsible)(pid_t);
static BOOL bsd(pid_t p, struct proc_bsdinfo *i) { return proc_pidinfo(p, PROC_PIDTBSDINFO, 0, i, sizeof *i) == sizeof *i; }
static BOOL belongs(pid_t p, pid_t ppid) {
    if (p == root) return YES;
    char name[256] = {0}; proc_name(p, name, sizeof name);
    if (strncmp(name, "com.apple.WebKi", 15)) return NO;
    if (responsible && responsible(p) == root) return YES;
    // In the simulator nothing is held responsible: they're the ones its launchd started since the app did.
    struct proc_bsdinfo i; return ppid > 1 && bsd(p, &i) && i.pbi_ppid == ppid && i.pbi_start_tvsec + i.pbi_start_tvusec / 1e6 >= rootStart - .01;
}
typedef struct { double mem, cpu, ins, nj, wake, wr, rd; int n, threads; } Use;
/// Processes come and go (a web page's, most of all). What an ended one had used stays in the sum, so it never goes down.
typedef struct { pid_t pid; double cpu, ins, nj, wake, wr, rd; } Past;
static Past past[256]; static int npast; static Use gone;
static void add(Use *u, Past p) { u->cpu += p.cpu; u->ins += p.ins; u->nj += p.nj; u->wake += p.wake; u->wr += p.wr; u->rd += p.rd; }
static Use use(void) {
    Use u = {0}; struct proc_bsdinfo me; if (!root || !bsd(root, &me)) return u;
    static mach_timebase_info_data_t b; if (!b.denom) mach_timebase_info(&b);
    static pid_t owner; if (owner != root) { owner = root; npast = 0; gone = (Use){0}; }
    Past next[256]; int m = 0;
    pid_t pids[8192]; int c = proc_listallpids(pids, sizeof pids);
    for (int k = 0; k < c; k++) if (belongs(pids[k], me.pbi_ppid)) {
        struct rusage_info_v6 r; if (proc_pid_rusage(pids[k], RUSAGE_INFO_V6, (rusage_info_t *)&r) || m == 256) continue;
        Past p = { pids[k], (double)(r.ri_user_time + r.ri_system_time) * b.numer / b.denom / 1e9, r.ri_instructions, r.ri_energy_nj, r.ri_pkg_idle_wkups + r.ri_interrupt_wkups, r.ri_diskio_byteswritten, r.ri_diskio_bytesread };
        struct proc_taskinfo ti; if (proc_pidinfo(pids[k], PROC_PIDTASKINFO, 0, &ti, sizeof ti) == sizeof ti) u.threads += ti.pti_threadnum;
        next[m++] = p; add(&u, p); u.n++; u.mem += r.ri_phys_footprint;
    }
    for (int i = 0; i < npast; i++) { BOOL alive = NO; for (int j = 0; j < m; j++) if (next[j].pid == past[i].pid) alive = YES; if (!alive) add(&gone, past[i]); }
    memcpy(past, next, sizeof next); npast = m; double mem = u.mem; int n = u.n; add(&u, (Past){0, gone.cpu, gone.ins, gone.nj, gone.wake, gone.wr, gone.rd}); u.mem = mem; u.n = n;
    return u;
}
static NSString *line(Use u) { return [NSString stringWithFormat:@"{\"k\":\"use\",\"t\":%.4f,\"mem\":%.0f,\"cpu\":%.5f,\"ins\":%.0f,\"nj\":%.0f,\"wake\":%.0f,\"wr\":%.0f,\"rd\":%.0f,\"n\":%d,\"threads\":%d}", now(), u.mem, u.cpu, u.ins, u.nj, u.wake, u.wr, u.rd, u.n, u.threads]; }

static NSString *wanted;
/// The newest process whose executable is `what` (a full path) or ends in /what.app/what, for this simulator when given.
static pid_t find(NSString *what, NSString *udid) {
    static pid_t pids[8192]; int c = proc_listallpids(pids, sizeof pids); pid_t best = 0; double newest = 0;
    for (int k = 0; k < c; k++) {
        char path[PROC_PIDPATHINFO_MAXSIZE] = {0}; if (proc_pidpath(pids[k], path, sizeof path) <= 0) continue;
        NSString *p = @(path);
        BOOL hit = [what hasPrefix:@"/"] ? [p isEqual:what] : ([p hasSuffix:[NSString stringWithFormat:@"/%@.app/%@", what, what]] && (!udid || [p containsString:udid]));
        static NSMutableDictionary *ids; ids = ids ?: [NSMutableDictionary new];   // both apps are Chat.app/Chat
        if (hit && !ids[p]) ids[p] = [NSDictionary dictionaryWithContentsOfFile:[p.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"Info.plist"]][@"CFBundleIdentifier"] ?: @"";
        if (hit && ![ids[p] isEqual:wanted]) continue;
        struct proc_bsdinfo i; if (!hit || !bsd(pids[k], &i)) continue;
        double s = i.pbi_start_tvsec + i.pbi_start_tvusec / 1e6; if (s > newest) { newest = s; best = pids[k]; }
    }
    return best;
}
static void track(NSString *what, NSString *udid) {
    [NSThread detachNewThreadWithBlock:^{
        int tick = 0;
        for (;;) { @autoreleasepool {
            pid_t p = root; struct proc_bsdinfo i;
            // Looking through every process costs about a millisecond, so it's done often only until the app is there.
            if (!p || !bsd(p, &i) || tick % 5 == 0) p = find(what, udid);
            if (p && p != root && bsd(p, &i)) {
                root = p; rootStart = i.pbi_start_tvsec + i.pbi_start_tvusec / 1e6;
                emit([NSString stringWithFormat:@"{\"k\":\"proc\",\"t\":%.5f,\"pid\":%d}", wallToClock(rootStart), p]);
            }
            if (root && bsd(root, &i)) emit(line(use())); else if (root) { emit([NSString stringWithFormat:@"{\"k\":\"exit\",\"t\":%.4f}", now()]); root = 0; }
            tick++; usleep(root ? 100000 : 10000);
        } }
    }];
}

/// What a method with no arguments answers. The screens are remote proxies, which know nothing of key-value coding.
static id get(id o, const char *m) { return ((id (*)(id, SEL))objc_msgSend)(o, sel_registerName(m)); }

static int sim(NSString *udid, NSString *exe) {
    dlopen("/Library/Developer/PrivateFrameworks/CoreSimulator.framework/CoreSimulator", RTLD_NOW);
    NSError *e = nil; id (*m1)(id, SEL, id, NSError **) = (void *)objc_msgSend;
    id ctx = m1(NSClassFromString(@"SimServiceContext"), sel_registerName("sharedServiceContextForDeveloperDir:error:"), @"/Applications/Xcode.app/Contents/Developer", &e);
    id set = ((id (*)(id, SEL, NSError **))objc_msgSend)(ctx, sel_registerName("defaultDeviceSetWithError:"), &e);
    id dev = nil; for (id d in [set valueForKey:@"devices"]) if ([[[d valueForKey:@"UDID"] UUIDString] isEqual:udid]) dev = d;
    if (!dev) { fprintf(stderr, "no simulator %s: %s\n", udid.UTF8String, e.description.UTF8String); return 1; }
    id io = get(dev, "io"); dispatch_queue_t q = dispatch_queue_create("frames", dispatch_queue_attr_make_with_qos_class(NULL, QOS_CLASS_USER_INTERACTIVE, 0));
    int found = 0;
    for (id port in get(io, "ioPorts")) {
        id d = get(port, "descriptor");
        if (![d respondsToSelector:sel_registerName("registerScreenCallbacksWithUUID:callbackQueue:frameCallback:surfacesChangedCallback:propertiesChangedCallback:")]) continue;
        // A device has several screens; the phone's own is the only one that is ever given a surface.
        found++; __block IOSurfaceRef surface = NULL;
        id fb = [d respondsToSelector:sel_registerName("framebufferSurface")] ? get(d, "framebufferSurface") : nil;
        if (fb) surface = (__bridge_retained IOSurfaceRef)fb;
        void (^shown)(void) = ^{
            double t = now(); IOSurfaceRef s = surface; if (!s) return;
            IOSurfaceLock(s, kIOSurfaceLockReadOnly, NULL);
            frame(t, IOSurfaceGetBaseAddress(s), IOSurfaceGetWidth(s), IOSurfaceGetHeight(s), IOSurfaceGetBytesPerRow(s));
            IOSurfaceUnlock(s, kIOSurfaceLockReadOnly, NULL);
        };
        void (^changed)(id, id) = ^(id a, id b) { if (a) surface = (__bridge_retained IOSurfaceRef)a; shown(); };
        void (^props)(id) = ^(id p) {};
        ((void (*)(id, SEL, id, id, id, id, id))objc_msgSend)(d, sel_registerName("registerScreenCallbacksWithUUID:callbackQueue:frameCallback:surfacesChangedCallback:propertiesChangedCallback:"), [NSUUID UUID], q, shown, changed, props);
    }
    if (!found) { fprintf(stderr, "no screen\n"); return 1; }
    track(exe, udid); return 0;
}

int main(int argc, char **argv) { @autoreleasepool {
    if (argc != 5) { fprintf(stderr, "usage: see the top of probe.m\n"); return 2; }
    outq = dispatch_queue_create("out", 0); wanted = @(argv[3]); fine = [@(argv[4]) stringByAppendingString:@".fine"];
    responsible = dlsym(RTLD_DEFAULT, "responsibility_get_pid_responsible_for_pid");
    out = fopen([@(argv[4]) stringByAppendingString:@".jsonl"].fileSystemRepresentation, "w"); bin = fopen([@(argv[4]) stringByAppendingString:@".bin"].fileSystemRepresentation, "w");
    if (!out || !bin || sim(@(argv[1]), @(argv[2]))) return 1;
    signal(SIGTERM, SIG_IGN);
    static dispatch_source_t ends; ends = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(ends, ^{ dispatch_sync(outq, ^{ fclose(out), fclose(bin); }); exit(0); });
    dispatch_resume(ends);
    [[NSRunLoop mainRunLoop] run];
} return 0; }
