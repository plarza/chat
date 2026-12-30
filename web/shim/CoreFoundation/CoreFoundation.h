#pragma once
// The little of it that the app asks for its words, answered by Chrome's Intl. Everything is one kind of thing: text, or a list of texts.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef const struct WebCF *CFTypeRef, *CFStringRef, *CFArrayRef, *CFLocaleRef, *CFDateFormatterRef, *CFCalendarRef, *CFBundleRef, *CFURLRef, *CFDictionaryRef, *CFNotificationCenterRef, *CFNotificationName;
typedef struct WebCF *CFMutableStringRef;
typedef long CFIndex;
typedef struct { CFIndex location, length; } CFRange;
typedef uint8_t UInt8;
typedef int CFTypeID;
enum { kCFStringEncodingUTF8 };
enum { kCFDateFormatterNoStyle, kCFDateFormatterShortStyle, kCFDateFormatterVeryShortStandaloneWeekdaySymbols, kCFLocaleDecimalSeparator, CFNotificationSuspensionBehaviorDeliverImmediately };
#define kCFAbsoluteTimeIntervalSince1970 0.0
#define kCFLocaleCurrentLocaleDidChangeNotification ((CFNotificationName)0)
#define kCFTimeZoneSystemTimeZoneDidChangeNotification ((CFNotificationName)0)
#define kCFURLIsExcludedFromBackupKey ((CFStringRef)0)
#define kCFBooleanTrue ((CFTypeRef)0)
#define CFSTR(s) ((CFStringRef)0)
void CFRelease(CFTypeRef t);
CFStringRef CFStringCreateWithCString(void *a, const char *s, int e);
bool CFStringGetCString(CFStringRef s, char *to, CFIndex size, int e);
CFIndex CFStringGetLength(CFStringRef s);
CFRange CFStringGetRangeOfComposedCharactersAtIndex(CFStringRef s, CFIndex at);   // in bytes, here and in the next
CFStringRef CFStringCreateWithSubstring(void *a, CFStringRef s, CFRange r);
CFMutableStringRef CFStringCreateMutable(void *a, CFIndex most);
void CFStringAppend(CFMutableStringRef s, CFStringRef more);
void CFStringUppercase(CFMutableStringRef s, CFLocaleRef l);
#define CFGetTypeID(t) 1
#define CFStringGetTypeID() 1
CFArrayRef CFLocaleCopyPreferredLanguages(void);
CFIndex CFArrayGetCount(CFArrayRef a);
CFStringRef CFArrayGetValueAtIndex(CFArrayRef a, CFIndex i);
CFLocaleRef CFLocaleCopyCurrent(void);
CFStringRef CFLocaleGetValue(CFLocaleRef l, int which);
CFCalendarRef CFCalendarCopyCurrent(void);
int CFCalendarGetFirstWeekday(CFCalendarRef c);               // 1: Sunday
CFDateFormatterRef CFDateFormatterCreate(void *a, CFLocaleRef l, int day, int time);
CFStringRef CFDateFormatterCreateDateFormatFromTemplate(void *a, CFStringRef want, int o, CFLocaleRef l);
void CFDateFormatterSetFormat(CFDateFormatterRef f, CFStringRef how);
CFStringRef CFDateFormatterCreateStringWithAbsoluteTime(void *a, CFDateFormatterRef f, double at);
CFArrayRef CFDateFormatterCopyProperty(CFDateFormatterRef f, int which);
#define CFNotificationCenterGetLocalCenter() ((CFNotificationCenterRef)0)
#define CFNotificationCenterAddObserver(c, o, f, ...) ((void)(c), (void)(f))
#define CFBundleGetMainBundle() ((CFBundleRef)0)
#define CFBundleCopyResourceURL(...) ((CFURLRef)0)
#define CFBundleGetValueForInfoDictionaryKey(...) ((CFTypeRef)0)
#define CFURLGetFileSystemRepresentation(u, r, to, n) ((void)(to), false)
#define CFURLCreateFromFileSystemRepresentation(...) ((CFURLRef)0)
#define CFURLSetResourcePropertyForKey(...) ((void)0)
