// Matrix's two ratchets. Olm: between two devices, a new key with every message and new secrets with every answer (spec: olm.md, version 3). Megolm:
// one device to a whole chat, a ratchet that only goes forward (megolm.md, version 3). And the box a key backup seals its keys in (olm's PkEncryption).
//
// Everything here is in memory and touches nothing else. What a function writes counts only when it answers true; a session is changed only then too.
#pragma once

#include "text.h"

typedef struct { uint8_t secret[32], public[32]; } Pair;
void pair_curve(Pair *p);  // new ones
void pair_ed(Pair *p);

// ---- Olm

enum { OLM_SKIPPED = 40, OLM_RECEIVING = 5, OLM_GAP = 2000 };
typedef struct { uint8_t key[32]; uint64_t index; } OlmKey;
typedef struct {
  uint8_t theirs[32];                // the ratchet key it was made with
  OlmKey chain;
  uint32_t count;                    // skipped: their messages may still come
  OlmKey skipped[OLM_SKIPPED];
} OlmReceiving;
typedef struct {
  uint8_t identity[32], base[32], one_time[32];  // of who began it, and whom they began it with
  bool active;                       // `ratchet` is a secret of ours; else theirs, and ours is made with the next message
  uint8_t root[32], ratchet[32];
  OlmKey sending;                    // while active
  uint32_t count;                    // the oldest first
  OlmReceiving receiving[OLM_RECEIVING];
} Olm;

typedef struct { uint8_t ratchet[32]; uint64_t index; AzaStr sealed, mac; } OlmMessage;           // slices of what was read
typedef struct { uint8_t identity[32], base[32], one_time[32]; OlmMessage message; } OlmPreKey;
bool olm_read(AzaStr bytes, OlmMessage *out);
bool olm_read_pre_key(AzaStr bytes, OlmPreKey *out);

AzaStr olm_id(AzaArena *arena, const uint8_t identity[static 32], const uint8_t base[static 32], const uint8_t one_time[static 32]);
bool olm_begin(Olm *s, const Pair *ours, const uint8_t theirs[static 32], const uint8_t one_time[static 32]);
bool olm_accept(Olm *s, const Pair *ours, const Pair *one_time, const OlmPreKey *m, AzaBuf *plain);
bool olm_seal(Olm *s, AzaStr plain, AzaBuf *out, bool *pre_key);
bool olm_open(Olm *s, const OlmMessage *m, AzaBuf *plain);
void olm_pack(AzaBuf *b, const Olm *s);
bool olm_unpack(AzaStr bytes, Olm *s);

// ---- Megolm

typedef struct { uint8_t bytes[128]; uint32_t index; } Ratchet;
void ratchet_to(Ratchet *r, uint32_t index);

typedef struct { Ratchet first, latest; uint8_t signer[32]; } GroupIn;   // `latest` saves going all the way for the next message
typedef struct { Ratchet ratchet; Pair signer; } GroupOut;
enum { GROUP_KEY = 229, GROUP_EXPORT = 165 };
void group_new(GroupOut *g);
void group_key(const GroupOut *g, uint8_t out[static GROUP_KEY]);        // signed, as it's shared
void group_export(const Ratchet *r, const uint8_t signer[static 32], uint8_t out[static GROUP_EXPORT]);
bool group_in(GroupIn *g, AzaStr key);                                   // from either
void group_seal(GroupOut *g, AzaStr plain, AzaBuf *out);
typedef enum { GROUP_OPENED, GROUP_MALFORMED, GROUP_WRONG, GROUP_TOO_EARLY } GroupOpened;  // too early: from before the key we have
GroupOpened group_open(GroupIn *g, AzaStr message, AzaBuf *plain, uint32_t *index);
typedef enum { GROUP_BETTER, GROUP_SAME, GROUP_WORSE, GROUP_APART } GroupOrder;
GroupOrder group_compare(GroupIn *a, GroupIn *b);                        // which knows more: `a` better means from earlier on

// ---- the backup's box

bool box_seal(const uint8_t public[static 32], AzaStr plain, uint8_t ephemeral[static 32], uint8_t mac[static 8], AzaBuf *sealed);
bool box_open(const Pair *ours, const uint8_t ephemeral[static 32], AzaStr mac, AzaStr sealed, AzaBuf *plain);
