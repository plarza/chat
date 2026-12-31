#include "engine.h"
bool crypto_open(Engine *e, bool again, Problem *p) { (void)e, (void)again, (void)p; return true; }
void crypto_close(Engine *e) { (void)e; }
void crypto_decrypt(Engine *e, AzaStr room, Record *rec, AzaArena *arena) {
  (void)e, (void)room;
  if (aza_find(rec->raw, S("\"m.room.encrypted\"")) < 0) return;
  const AzaJson *v = aza_json_read(arena, rec->raw, NULL);
  if (!text_is(str_at(v, "type"), "m.room.encrypted")) return;
  rec->cause = S("Unable to decrypt"), rec->session = str_at(aza_json_get(v, "content"), "session_id");
}
bool crypto_encrypt(Engine *e, AzaArena *arena, AzaStr room, AzaStr kind, AzaStr content, AzaStr *out, Problem *p) { (void)e, (void)arena, (void)room, (void)kind, (void)content, (void)out; return problem(p, CRYPTO, "Not yet"); }
bool crypto_to_device(Engine *e, AzaStr kind, const AzaJson *messages, Problem *p) { (void)e, (void)kind, (void)messages; return problem(p, CRYPTO, "Not yet"); }
bool crypto_sync(Engine *e, const AzaJson *to_device, const AzaJson *e2ee, Problem *p) { (void)e, (void)to_device, (void)e2ee, (void)p; return true; }
void crypto_synced(Engine *e) { (void)e; }
void crypto_track(Engine *e, AzaStr room) { (void)e, (void)room; }
void crypto_retry(Engine *e, AzaStr room, const int64_t *seqs, size_t count) { (void)e, (void)room, (void)seqs, (void)count; }
void crypto_pump(Engine *e) { (void)e; }
bool crypto_catch_up(Engine *e, Problem *p) { (void)e, (void)p; return true; }
bool crypto_ask(Engine *e, AzaArena *arena, AzaStr method, const AzaJson *a, AzaStr *out, bool *mine, Problem *p) { (void)e, (void)arena, (void)method, (void)a, (void)out, (void)mine, (void)p; return true; }
void backup_fetch(Engine *e, const Missing *sessions, size_t count) { (void)e, (void)sessions, (void)count; }
