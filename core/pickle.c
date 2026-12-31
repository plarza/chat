#include "pickle.h"

bool pickle_bytes(const AzaJson *v, void *out, size_t length) {
  if (aza_json_is(v, AZA_OBJECT)) v = aza_json_get(v, "key");
  if (aza_json_is(v, AZA_STRING)) return v->text.length == length && memcpy(out, v->text.at, length);
  if (!aza_json_is(v, AZA_LISTED) || v->count != length) return false;
  uint8_t *to = out;
  AZA_EACH(n, v) {
    int64_t byte = aza_json_int(n, -1);
    if (byte < 0 || byte > 255) return false;
    *to++ = (uint8_t)byte;
  }
  return true;
}

static bool numbered(const AzaJson *v, OlmKey *out) { return pickle_bytes(aza_json_get(v, "key"), out->key, 32) && json_uint(aza_json_get(v, "index"), &out->index); }

bool pickle_olm(const AzaJson *v, Olm *out) {
  *out = (Olm){0};
  const AzaJson *keys = aza_json_get(v, "session_keys"), *sending = aza_json_get(v, "sending_ratchet"), *chains = aza_json_get(aza_json_get(v, "receiving_chains"), "inner"), *ratchet = aza_json_get(sending, "active_ratchet");
  bool good = pickle_bytes(aza_json_get(keys, "identity_key"), out->identity, 32) && pickle_bytes(aza_json_get(keys, "base_key"), out->base, 32) && pickle_bytes(aza_json_get(keys, "one_time_key"), out->one_time, 32);
  out->active = ratchet != NULL;
  if (!ratchet) ratchet = sending;
  good = good && pickle_bytes(aza_json_get(ratchet, "root_key"), out->root, 32) && pickle_bytes(aza_json_get(ratchet, "ratchet_key"), out->ratchet, 32);
  if (out->active) good = good && numbered(aza_json_get(sending, "symmetric_key_ratchet"), &out->sending);
  if (good && aza_json_is(chains, AZA_LISTED)) AZA_EACH(c, chains) {
    if (out->count == OLM_RECEIVING) return false;
    OlmReceiving *r = &out->receiving[out->count++];
    good = good && pickle_bytes(aza_json_get(c, "ratchet_key"), r->theirs, 32) && numbered(aza_json_get(c, "hkdf_ratchet"), &r->chain);
    const AzaJson *skipped = aza_json_get(aza_json_get(c, "skipped_message_keys"), "inner");
    if (aza_json_is(skipped, AZA_LISTED)) AZA_EACH(k, skipped) good = good && r->count < OLM_SKIPPED && numbered(k, &r->skipped[r->count++]);
  }
  return good;
}

bool pickle_group(const AzaJson *v, GroupIn *out) {
  const AzaJson *first = aza_json_get(v, "initial_ratchet");
  uint64_t index;
  *out = (GroupIn){0};
  if (!pickle_bytes(aza_json_get(first, "inner"), out->first.bytes, 128) || !json_uint(aza_json_get(first, "counter"), &index) || !pickle_bytes(aza_json_get(v, "signing_key"), out->signer, 32)) return false;
  out->first.index = (uint32_t)index, out->latest = out->first;
  return true;
}
