// A picture for a face, a banner or an emoji: made small, turned upright, and only its pixels: where and when it was taken stays on this phone.
#define Rect AzRect                                           // Apple has one of its own
#include "yours.h"
#undef Rect
#include "engine.h"
#include "make.h"
#include "session.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct {
  char *path;
  int side;
  void (*done)(void *, const char *, const char *);           // one of the two
  void (*told)(void *, const char *, const PictureSent *);
  void *of;
  PictureSent is;
} Job;

static void ends(Job *j, const char *problem, const char *address) {   // with the lock
  j->is.address = address;
  if (j->told) j->told(j->of, problem, problem ? NULL : &j->is);
  else j->done(j->of, problem, address);
  free(j);
}
static void sent(void *of, const char *problem, const AzaJson *answer) {
  AzaStr address = aza_json_str(answer);
  ends(of, problem ? problem : address.length ? NULL : "Your server didn’t take that picture", address.length ? address.at : NULL);
}
static void read_out(void *of) {
  unmapped(*(Mapped *)of);
  free(of);
}
static void work(void *of) {
  Job *j = of;
  char to[1100];
  int w = 0, h = 0;
  snprintf(to, sizeof to, "%s.small", j->path);
  Mapped *file = AZA_NEW(Mapped);
  if (picture_make(j->path, j->side, MADE_AVIF, AVIF_QUALITY, to, &w, &h)) *file = mapped(to);
  unlink(to);                                                 // what is mapped stays readable until it was sent
  unlink(j->path);
  free(j->path);
  j->is = (PictureSent){.mime = "image/avif", .w = w, .h = h, .bytes = (int64_t)file->length};
  az_lock();
  if (file->at) ask_upload((ChatGiven){file->at, file->length, read_out, file}, j->is.mime, sent, j);
  else {
    free(file);
    ends(j, "Couldn’t read that photo", NULL);
  }
  az_unlock();
}
void picture_send(const char *path, int side, void (*done)(void *, const char *, const char *), void *of) {
  Job *j = AZA_NEW(Job);
  *j = (Job){.path = aza_text(aza_str(path)), .side = side, .done = done, .of = of};
  run_aside(work, j);
}
void picture_send_told(const char *path, int side, void (*told)(void *, const char *, const PictureSent *), void *of) {
  Job *j = AZA_NEW(Job);
  *j = (Job){.path = aza_text(aza_str(path)), .side = side, .told = told, .of = of};
  run_aside(work, j);
}
