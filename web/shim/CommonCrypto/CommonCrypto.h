#pragma once
// What SQLCipher asks of Apple's CommonCrypto, by our own SHA-2 and AES (../../worker/cipher.c).
#include <stddef.h>
#include <stdint.h>
enum { kCCSuccess = 0, kCCEncrypt = 0, kCCDecrypt = 1, kCCAlgorithmAES128 = 0, kCCKeySizeAES256 = 32, kCCBlockSizeAES128 = 16, kCCPBKDF2 = 2 };
enum { CC_SHA1_DIGEST_LENGTH = 20, CC_SHA256_DIGEST_LENGTH = 32, CC_SHA512_DIGEST_LENGTH = 64 };
enum { kCCHmacAlgSHA1, kCCHmacAlgSHA256, kCCHmacAlgSHA512, kCCPRFHmacAlgSHA1, kCCPRFHmacAlgSHA256, kCCPRFHmacAlgSHA512 };
typedef int CCOperation;
typedef struct { int kind, count; const void *key; size_t key_length; struct { const void *at; size_t length; } parts[4]; } CCHmacContext;   // what it is given stays where it is until the end
typedef struct WebCryptor { int open; const uint8_t *key, *iv; } *CCCryptorRef;
void CCHmacInit(CCHmacContext *c, int kind, const void *key, size_t length);
void CCHmacUpdate(CCHmacContext *c, const void *data, size_t length);
void CCHmacFinal(CCHmacContext *c, void *out);
int CCKeyDerivationPBKDF(int how, const char *password, size_t length, const uint8_t *salt, size_t salt_length, int kind, unsigned rounds, uint8_t *out, size_t out_length);
int CCCryptorCreate(CCOperation op, int kind, int options, const void *key, size_t key_length, const void *iv, CCCryptorRef *out);
int CCCryptorUpdate(CCCryptorRef c, const void *in, size_t length, void *out, size_t room, size_t *did);
int CCCryptorFinal(CCCryptorRef c, void *out, size_t room, size_t *did);
int CCCryptorRelease(CCCryptorRef c);
