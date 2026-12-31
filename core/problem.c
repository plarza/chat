#include "problem.h"

#include <stdio.h>
#include <stdlib.h>

bool problem(Problem *p, Trouble is, const char *format, ...) {
  if (!p || p->is) return false;
  p->is = is;
  va_list args;
  va_start(args, format);
  vsnprintf(p->message, sizeof p->message, format, args);
  va_end(args);
  return false;
}

void problem_free(Problem *p) { free(p->body), *p = (Problem){0}; }

Problem problem_copy(const Problem *p) {
  Problem c = *p;
  if (p->body) c.body = aza_text(aza_str(p->body));
  return c;
}

bool problem_of(Problem *p, const AzaError *e) {
  if (e->problem == AZA_CANCELLED || e->problem == AZA_CLOSED) return problem(p, CANCELLED, "Cancelled");
  if (e->problem == AZA_FULL) return problem(p, FULL, "This device has no room left");
  if (e->problem == AZA_NO_NETWORK) return problem(p, NO_NETWORK, "%s", e->message);
  return problem(p, STORE, "%s", e->message);
}

bool problem_answer(Problem *p, int status, AzaStr body, const char *retry_after) {
  if (!p || p->is) return false;
  AzaArena arena = {0};
  const AzaJson *v = aza_json_read(&arena, body, NULL);
  AzaStr code = str_at(v, "errcode"), said = str_at(v, "error"), more = str_at(v, "error_description");
  // An account server's `error` is the code, and its words are in `error_description` (RFC 6749, 5.2); a homeserver's are in `error`.
  if (!code.at && said.at && (more.at || aza_find(said, S(" ")) < 0)) code = said, said = more;
  else said = text_or(said, more);
  said = aza_trim(text_or(said, S("")));
  while (aza_ends(said, S("."))) said.length--;
  if (said.length) problem(p, SERVER, "%.*s", AZA_ARG(said));
  else if (code.length) problem(p, SERVER, "%.*s", AZA_ARG(code));
  else problem(p, SERVER, "Request failed (%d)", status);
  p->status = status;
  snprintf(p->code, sizeof p->code, "%.*s", AZA_ARG(code));
  uint64_t n;
  if (json_uint(aza_json_get(v, "retry_after_ms"), &n)) p->retry_ms = (Count){true, n};
  else if (retry_after && aza_uint(aza_trim(aza_str(retry_after)), &n) && n < 1ull << 32) p->retry_ms = (Count){true, n * 1000};
  if (v) p->body = aza_text(json_text(&arena, v));
  aza_arena_free(&arena);
  return false;
}

bool problem_passes(const Problem *p) {
  return p->is == NO_NETWORK || (p->is == SERVER && (p->status >= 500 || p->status == 429 || p->status == 408 || !strcmp(p->code, "M_LIMIT_EXCEEDED")));
}
