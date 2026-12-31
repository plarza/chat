// What can go wrong, sorted once where it happens.
#pragma once

#include "text.h"

typedef enum {
  FINE,
  NO_NETWORK,     // no answer: offline, refused, or it took too long. Worth trying again
  SERVER,         // the server answered with an error
  CRYPTO,
  STORE,
  FULL,           // no room on the device
  INVALID,
  NOT_SIGNED_IN,
  SIGNED_OUT,     // the session was revoked, or has run out for good
  CANCELLED,
} Trouble;

// Zeroed, it's fine. The first to fail is kept; whoever has it lets go of it.
typedef struct {
  Trouble is;
  int status;                // HTTP's
  bool soft;                 // SIGNED_OUT: the account is still there, and can go on with a new session
  bool timed_out;
  Count retry_ms;            // the server says to wait so long
  char code[64];             // the server's, "M_FORBIDDEN"
  char message[256];         // for people
  char *body;                // the server's answer, JSON; NULL when there was none
} Problem;

bool problem(Problem *p, Trouble is, const char *format, ...) __attribute__((format(printf, 3, 4)));  // always false
void problem_free(Problem *p);         // and fine again
Problem problem_copy(const Problem *p);
bool problem_of(Problem *p, const AzaError *error);  // the store's, or the system's
bool problem_answer(Problem *p, int status, AzaStr body, const char *retry_after);  // an answer that isn't 2xx
bool problem_passes(const Problem *p);  // worth trying again later: no answer, the server's own trouble, or too many requests
