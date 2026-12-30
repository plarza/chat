// The signed-in account, in the Keychain: the same items the SwiftUI app had (Shared/Keychain.swift), JSON as they were written. For the app and for the extension that
// fills in its notifications: no group is named, so that it is the first both are entitled to.
#include "host.h"
#import <Foundation/Foundation.h>
#import <Security/Security.h>

static NSDictionary *item(const char *name) {
  return @{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword, (__bridge id)kSecAttrService: @"network.aza.chat", (__bridge id)kSecAttrAccount: @(name)};
}
// Only one that isn't there means "signed out". A phone that is locked, or anything else that goes wrong, must leave the store alone.
static Keychain said(OSStatus s) {
  return s == errSecSuccess ? KEYCHAIN_OK : s == errSecItemNotFound ? KEYCHAIN_NONE : s == errSecInteractionNotAllowed ? KEYCHAIN_LOCKED : KEYCHAIN_FAILED;
}

Keychain keychain_get(const char *name, char **json) {
  *json = NULL;
  @autoreleasepool {
    NSMutableDictionary *q = [item(name) mutableCopy];
    q[(__bridge id)kSecReturnData] = @YES;
    q[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
    CFTypeRef found = NULL;
    Keychain how = said(SecItemCopyMatching((__bridge CFDictionaryRef)q, &found));
    if (how != KEYCHAIN_OK) return how;
    NSData *d = CFBridgingRelease(found);
    if (![d isKindOfClass:NSData.class] || !d.length) return KEYCHAIN_FAILED;
    *json = strndup(d.bytes, d.length);
    return KEYCHAIN_OK;
  }
}

Keychain keychain_set(const char *name, const char *json) {
  @autoreleasepool {
    CFDictionaryRef q = (__bridge CFDictionaryRef)item(name);
    NSData *d = [NSData dataWithBytes:json length:strlen(json)];
    NSDictionary *value = @{(__bridge id)kSecValueData: d};
    Keychain how = said(SecItemUpdate(q, (__bridge CFDictionaryRef)value));
    if (how != KEYCHAIN_NONE) return how;
    NSMutableDictionary *new = [item(name) mutableCopy];
    [new addEntriesFromDictionary:value];
    new[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;   // a notification comes while the phone is locked too
    OSStatus s = SecItemAdd((__bridge CFDictionaryRef)new, NULL);
    return s == errSecDuplicateItem ? said(SecItemUpdate(q, (__bridge CFDictionaryRef)value)) : said(s);
  }
}

Keychain keychain_delete(const char *name) {
  @autoreleasepool {
    Keychain how = said(SecItemDelete((__bridge CFDictionaryRef)item(name)));
    return how == KEYCHAIN_NONE ? KEYCHAIN_OK : how;
  }
}

// Every store is below it.
const char *host_folder(void) {
  static char *folder;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    NSFileManager *m = NSFileManager.defaultManager;
    NSURL *group = [[m containerURLForSecurityApplicationGroupIdentifier:@"group.network.aza.chat"] URLByAppendingPathComponent:@"Library/Application Support"];
    folder = strdup((group ?: [m URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask][0]).fileSystemRepresentation);
  });
  return folder;
}
