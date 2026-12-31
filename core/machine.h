// The encryption of one device: its own keys, whom it knows and how far it trusts them, a session with each device, and the keys of every chat. It has no
// network: it says what it wants asked (`Out`) and is told the answer. Everything of it belongs to whoever has the account's turn, and none of it waits
// for more than its own small store (keys.db in the account's folder).
//
// What it decides, it decides as the Rust library did (matrix-sdk-crypto 0.21); core/tests/machine.c has both in the same chats.
#pragma once

#include "../.deps/protocol/c/store/store.h"
#include "map.h"
#include "olm.h"
#include "problem.h"

// ---- whom it knows

typedef enum { TRUST_UNSET, TRUST_VERIFIED, TRUST_BLOCKED } Trust;  // decided here, for one device
typedef struct {
  AzaArena arena;
  AzaStr user, id;
  const AzaJson *keys;          // as published
  uint8_t curve[32], ed[32];
  bool has_curve, has_ed, olm, dehydrated;
  Trust trust;
  bool told_none;               // it was told that no session could be made with it
  uint32_t wedging;             // one more with each new session it began: a key shared before may not have got there
} Device;
typedef enum { OWN_NEW, OWN_VERIFIED, OWN_VIOLATED } OwnState;
typedef struct {
  AzaArena arena;
  AzaStr user;
  const AzaJson *master, *self, *users;            // the last only for our own
  uint8_t master_key[32], self_key[32], users_key[32], pinned[32];
  bool was_verified;            // somebody else's, once
  OwnState own;                 // ours
} Identity;
typedef struct { Map devices; bool loaded, identity_loaded; Identity *identity; } Person;  // id → Device *

// Of a chat's key: who made it, as far as that's known. A higher one is worth more.
typedef enum { FROM_UNKNOWN, FROM_DEVICE, FROM_VIOLATED, FROM_UNVERIFIED, FROM_VERIFIED } From;
typedef struct {
  AzaStr room, id;              // from malloc
  GroupIn in;
  uint8_t sender[32], claimed[32];  // the curve25519 and ed25519 key of whoever made it
  bool has_claimed, imported, backed, shared_history;
  From from;
  bool not_theirs;              // a device said it's its own, and it isn't
  AzaStr user, device;          // from malloc; none while unknown
} Group;

typedef struct { Olm s; AzaStr id; uint8_t peer[32]; uint64_t created, used; bool gone; } Session2;  // times in seconds
typedef struct { Session2 **items; size_t count, room; } Sessions;

typedef enum { SHARED_WITH, WITHHELD_NONE, WITHHELD_BLOCKED, WITHHELD_UNVERIFIED } ShareKind;
typedef struct { ShareKind kind; uint8_t peer[32]; uint32_t index, wedging; } Share;
typedef struct { AzaStr id, type, messages; Map to; } Sharing;  // a request not answered yet; `to`: "user|device" → Share *
typedef struct {
  AzaStr room, id;
  GroupOut out;
  uint64_t made, count, period_ms, period;  // `made` in seconds
  bool over, shared_history;
  AzaStr visibility;
  Map shares;                   // "user|device" → Share *
  AZA_LIST(Sharing *) sharing;
  bool shares_changed;
} Outbound;

typedef struct { uint64_t id; Pair pair; bool published; } OnceKey;
typedef struct {
  Pair curve, ed;
  AZA_LIST(OnceKey) once;
  uint64_t next_once, next_fallback, uploaded, fallback_made;  // the last in ms
  OnceKey fallback[2];          // the newest first
  int fallbacks;
  bool shared;                  // the server has its device's keys
} OwnKeys;

typedef struct { bool has[3]; uint8_t seed[3][32]; Pair pair[3]; } Private;  // 0: master, 1: signs our devices, 2: signs other people

typedef struct { bool dirty; uint64_t at; } Tracked;
typedef struct { uint64_t until; uint32_t times; } Failed;
typedef struct { AzaStr id, name; bool sent; } Wanted;  // a secret asked of our other devices

// ---- what it wants asked

typedef enum { OUT_UPLOAD, OUT_QUERY, OUT_CLAIM, OUT_TO_DEVICE, OUT_SIGNATURES, OUT_ROOM } OutKind;
typedef struct { OutKind kind; const char *method; AzaStr id, path, body; } Out;  // in the arena that was given
typedef AZA_LIST(Out) Outs;
typedef struct { OutKind kind; AzaStr id, type, room, body; } Post;  // to devices, into a room, or signatures; from malloc

typedef struct Flow Flow;       // verify.h

typedef struct Machine {
  AzaStore *store;
  bool ours;                    // else nothing is written: another process has the keys
  AzaStr me, device;            // C strings
  OwnKeys own;
  Private private;
  Map people;                   // user → Person *
  Map groups;                   // "room|session" → Group *
  Map peers;                    // a curve25519 key → Sessions *
  Map rooms;                    // → Outbound *
  Map tracked;                  // user → Tracked *
  uint64_t looks;               // one more each time somebody has to be looked at again
  struct { uint8_t key[32]; bool has, on; AzaStr version; AzaStr told; } backup;  // `told`: a key another device sent, not looked at yet
  Map failed;                   // servers, and "user|device", that failed → Failed *
  Map claims;                   // "user|device" that need a new session, whatever they have
  Map wedged;                   // of those, whom to say something once there's one
  Map asked_claim;              // "user|device" of the claim that's under way
  struct { AzaStr id; uint64_t looks; } queries[8];
  int query_count;
  AZA_LIST(Post) posts;
  AZA_LIST(Wanted) wanted;
  Map asked_us;                 // requests for secrets that wait for a session: "user|device|id" → name, C string
  AZA_LIST(Flow *) flows;
  // What changed, to be stored together.
  struct { bool own, private, backup, wanted; Map devices, identities, groups, sessions, rooms, tracked, withheld, seen, gone; } dirty;
} Machine;

Machine *machine_open(const char *folder, const uint8_t key[static 32], AzaStr me, AzaStr device, bool ours, Problem *p);
void machine_close(Machine *m);
void machine_save(Machine *m);  // everything that changed, as one
void machine_forget(Machine *m);
void machine_upload_again(Machine *m);

// ---- its days

typedef struct { AzaStr json; bool sealed; } Heard;  // a message to this device, opened
typedef struct { Texts rooms, sessions; AZA_LIST(Heard) heard; bool changed; } News;  // keys that came: a room and a session each
void news_free(News *n);        // the lists; what's in them is in the arena
typedef struct { const AzaJson *to_device, *changed, *left, *counts, *fallback; } Came;
void machine_receive(Machine *m, AzaArena *arena, const Came *came, News *news);
void machine_outgoing(Machine *m, AzaArena *arena, Outs *out);
void machine_sent(Machine *m, AzaArena *arena, OutKind kind, AzaStr id, const AzaJson *answer);
void machine_track(Machine *m, const Texts *users);
bool machine_query(Machine *m, AzaArena *arena, const Texts *users, Out *out);  // of these, whether or not they changed

// Sending to a chat: whoever has no session with us is claimed first, then the key is shared, then it's sealed.
bool machine_claim(Machine *m, AzaArena *arena, const Texts *users, Out *out);  // false: there's nobody to claim
typedef struct { AzaStr visibility; uint64_t period_ms, period; } Rules2;
void machine_share(Machine *m, AzaArena *arena, AzaStr room, const Texts *users, const Rules2 *rules, Outs *out);
AzaStr machine_seal(Machine *m, AzaArena *arena, AzaStr room, AzaStr type, const AzaJson *content);
void machine_seal_for(Machine *m, AzaArena *arena, AzaStr type, const AzaJson *messages, Outs *out);  // {user: {device or "*": content}}

typedef struct { AzaStr clear, shield, cause, session; bool red; } Read;  // `clear` none: `cause` says why
void machine_open_event(Machine *m, AzaArena *arena, AzaStr room, const AzaJson *event, Read *out);

// ---- who's who

Person *person_of(Machine *m, AzaStr user);           // with their devices; never NULL
Device *device_of(Machine *m, AzaStr user, AzaStr id);
Device *device_by_key(Machine *m, AzaStr user, const uint8_t curve[static 32]);
Identity *identity_of(Machine *m, AzaStr user);       // NULL: they have none
void device_changed(Machine *m, const Device *d);
void identity_changed(Machine *m, const Identity *i);
bool identity_signs(const Identity *i, const Device *d);
bool identity_verified(Machine *m, const Identity *i);
bool device_verified(Machine *m, const Device *d);
bool device_own(const Machine *m, const Device *d);
bool json_signed(const AzaJson *v, AzaStr user, AzaStr key_id, const uint8_t key[static 32]);
AzaStr ed_id(AzaArena *arena, AzaStr of);             // "ed25519:…"
AzaStr key64(AzaArena *arena, const uint8_t key[static 32]);

// ---- our identity

const AzaJson *machine_make_identity(Machine *m, AzaArena *arena, bool anew, Outs *after);  // the body for the server to have its public keys, and what goes after
bool machine_take_identity(Machine *m, const uint8_t *const seeds[static 3], Problem *p);    // NULL where there is none
bool machine_sign_device(Machine *m, AzaArena *arena, const Device *d, Out *out);
bool machine_sign_user(Machine *m, AzaArena *arena, const Identity *i, Out *out);
void machine_want_secrets(Machine *m);                // of our other devices, what we lack
void machine_post(Machine *m, AzaStr type, AzaStr room, AzaStr body, AzaStr id);  // to go out with the rest; `id` none: a new one
void machine_post_out(Machine *m, const Out *out);    // the same of signatures
void machine_told_secret(Machine *m, AzaStr name, AzaStr secret);

// ---- the backup

void machine_backup_set(Machine *m, const uint8_t key[static 32], AzaStr version);
void machine_backup_off(Machine *m);                  // none of our keys is in it any more
bool machine_backup_some(Machine *m, AzaArena *arena, AzaStr *body, Texts *rooms, Texts *sessions);  // false: all of them are
void machine_backed_up(Machine *m, const Texts *rooms, const Texts *sessions);
void machine_backup_count(Machine *m, uint64_t *all, uint64_t *backed);
AzaStr machine_backup_info(Machine *m, AzaArena *arena, const uint8_t key[static 32]);  // the body that makes one
bool machine_take_key(Machine *m, AzaStr room, AzaStr session, const AzaJson *backed, bool from_backup);  // of a chat; true: it's worth something

// ---- verifying (verify.c)

void flows_hear(Machine *m, AzaStr type, AzaStr sender, const AzaJson *content);
void flows_tidy(Machine *m);
void flows_sent(Machine *m, AzaStr id);
void flow_free(Flow *f);
