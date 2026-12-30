// clang -DTEST_FORMAT …: what format.c writes, held against Foundation's own.
#ifdef TEST_FORMAT
#define Rect MacRect
#import <Foundation/Foundation.h>
#undef Rect
#include "chat.h"
#include <pthread.h>
static int bad, checks;
static void same(const char *is, NSString *want, long long of) {
  checks++;
  if (strcmp(is, want.UTF8String)) bad++, printf("%lld: \"%s\", not \"%s\"\n", of, is, want.UTF8String);
}
void az_say_wrong(const char *s) { printf("%zu: %s\n", strlen(s), s); }
void az_wake(void) {}
void az_copy_text(char *to, size_t room, const char *s) { snprintf(to, room, "%s", s); }
static void *many(void *of) {
  for (int i = 0; i < 20000; i++) {
    const char *a = time_of(i * 3600000LL + (intptr_t)of), *b = say("%d", i), *c = day_of(i * 86400000LL);
    if (atoi(b) != i || !*a || !*c) bad++;
  }
  return NULL;
}
int main(void) {
  @autoreleasepool {
    format_start();
    NSByteCountFormatter *f = [NSByteCountFormatter new];
    long long n[] = {0, 1, 2, 999, 1000, 1001, 1499, 1500, 1501, 9999, 99499, 99500, 999499, 999500, 999999, 1000000, 1049999, 1050000, 1234567, 9950000, 99950000, 999949999, 999950000, 1000000000, 1234567890, 1005000000, 12345678901, 999994999999, 999995000000, 1234567890123};
    for (size_t i = 0; i < sizeof n / sizeof *n; i++) same(size_of(n[i]), [f stringFromByteCount:n[i]], n[i]);
    srand(1);
    for (int i = 0; i < 4096; i++) {
      long long x = (long long)exp(rand() / (double)RAND_MAX * 27);
      same(size_of(x), [f stringFromByteCount:x], x);
    }
    NSCalendar *cal = NSCalendar.currentCalendar;
    NSDate *now = [cal dateFromComponents:({ NSDateComponents *c = [NSDateComponents new]; c.year = 2026, c.month = 12, c.day = 30, c.hour = 15, c.minute = 4; c; })];
    format_now = (int64_t)(now.timeIntervalSince1970 * 1000);
    NSDateFormatter *(^with)(NSString *) = ^(NSString *t) { NSDateFormatter *d = [NSDateFormatter new]; [d setLocalizedDateFormatFromTemplate:t]; return d; };
    NSDateFormatter *shorts = [NSDateFormatter new], *wd = with(@"EEE"), *dm = with(@"dMMM"), *dmy = with(@"dMMMyy"), *ld = with(@"EEEEdMMMM"), *ldy = with(@"dMMMMy");
    shorts.timeStyle = NSDateFormatterShortStyle, shorts.dateStyle = NSDateFormatterNoStyle;
    for (int i = -40; i < 2400 * 3; i++) {
      int64_t at = format_now - i * 3 * 3600000LL - (i % 60) * 60000;
      NSDate *d = [NSDate dateWithTimeIntervalSince1970:at / 1000.0];
      bool today = [cal isDate:d inSameDayAsDate:now], yesterday = [cal isDate:d inSameDayAsDate:[now dateByAddingTimeInterval:-86400]], year = [cal isDate:d equalToDate:now toUnitGranularity:NSCalendarUnitYear];
      long days = [cal components:NSCalendarUnitDay fromDate:d toDate:now options:0].day;
      same(time_of(at), [shorts stringFromDate:d], i);
      same(list_time(at), today ? [shorts stringFromDate:d] : yesterday ? @"Yesterday" : days < 7 ? [wd stringFromDate:d] : year ? [dm stringFromDate:d] : [dmy stringFromDate:d], i);
      same(day_of(at), today ? @"Today" : yesterday ? @"Yesterday" : year ? [ld stringFromDate:d] : [ldy stringFromDate:d], i);
      if (day_starts(at) != (int64_t)([cal startOfDayForDate:d].timeIntervalSince1970 * 1000)) bad++, printf("day_starts %d\n", i);
    }
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < 1 << 16; i++) list_time(format_now - (i & 63) * 7200000LL);
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%s | %s | %s | %s | %s | %s | %s | %s; one list_time: %.0f ns\n", time_of(format_now), day_of(format_now - 5 * 86400000LL), list_time(format_now - 400 * 86400000LL), when_of(format_now - 86400000), moment_of(format_now), month_of(format_now), lasts_of(64000), lasts_of(3723000),
           ((b.tv_sec - a.tv_sec) * 1e9 + b.tv_nsec - a.tv_nsec) / (1 << 16));
    pthread_t t[8];
    for (intptr_t i = 0; i < 8; i++) pthread_create(t + i, NULL, many, (void *)i);
    for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
    say_problem("Too many requests. Try again in a moment.\nsecond line");
    say_problem("äääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääääää");
    printf("%d checks, %d wrong\n", checks, bad);
  }
  return bad > 0;
}
#endif
