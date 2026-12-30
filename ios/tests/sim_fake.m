// The made-up account (fake.c) as the engine's framework in a simulator: tests/sim_fake.sh. Here only what an app that was never signed in to lacks: an account in the
// Keychain, for the app and its extension to find.
#import <Foundation/Foundation.h>
#import <Security/Security.h>

__attribute__((constructor)) static void sign_in(int argc, char **argv) {
  setenv("FAKE_WORLD", FAKE_HERE "/tests/world.json", 0);
  setenv("FAKE_IMAGES", FAKE_HERE "/../src/lib/demo/img", 0);
  @autoreleasepool {
    NSString *json = [NSString stringWithFormat:@"{\"folder\":\"chat\\/00000000-0000-4000-8000-000000000000\",\"key\":\"%@\"}", [[NSMutableData dataWithLength:32] base64EncodedStringWithOptions:0]];
    NSData *item = [json dataUsingEncoding:NSUTF8StringEncoding];
    if (argc > 1 && !strcmp(argv[1], "-forget")) {           // when through: only what was made here goes
      NSDictionary *ours = @{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword, (__bridge id)kSecAttrService: @"network.aza.chat", (__bridge id)kSecAttrAccount: @"account"};
      NSMutableDictionary *q = [ours mutableCopy];
      q[(__bridge id)kSecReturnData] = @YES;
      CFTypeRef found = NULL;
      if (!SecItemCopyMatching((__bridge CFDictionaryRef)q, &found) && [CFBridgingRelease(found) isEqual:item]) SecItemDelete((__bridge CFDictionaryRef)ours);
      exit(0);
    }
    SecItemAdd((__bridge CFDictionaryRef)@{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword, (__bridge id)kSecAttrService: @"network.aza.chat", (__bridge id)kSecAttrAccount: @"account",
      (__bridge id)kSecAttrAccessible: (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly, (__bridge id)kSecValueData: item}, NULL);
  }
}
