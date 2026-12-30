// What settings.c, looks.c and verify.c share: rows of the menu that are drawn by hand, and what of them can be touched.
#pragma once
#include "app.h"
#include "yours.h"

enum {
  SET_ME = IN_SETTINGS, SET_BANNER, SET_FACE, SET_NAME, SET_SAVE, SET_ID, SET_PART, SET_SWATCH, SET_THEME, SET_ICON, SET_WORD, SET_WORD_ADD, SET_WORD_GONE, SET_UNIGNORE, SET_COPY, SET_SHARE, SET_FOOT, SET_PLAY, SET_READ
};

// Pages of the menu that aren't settings.c's own: every one whose id begins with `page`. All but `rows` may be NULL. Said once, from x_start().
typedef struct {
  const char *page;
  void (*rows)(const char *page);                             // az_menu_rows, please: it was opened, or something it shows changed
  void (*did)(const char *page, const char *row, bool on, const char *text);
  void (*drawn)(const char *page, const char *row, Rect r, float alpha, bool live);
  bool (*holds)(const char *page, bool tried);                // az_menu_holds
} MenuPages;
void menu_pages(const MenuPages *m);                          // copied
void menu_again(void);                                        // what is open is made anew with the next frame

// ---- one of a few, side by side in its row. `group` tells them apart, below 16
enum { PART_MODE, PART_ROWS, PART_GROUPS, PART_DMS, PART_WAY, PARTS };
float parts_high(float w, int group);
void parts_draw(Rect r, int group, int on, bool can, float alpha, bool live);   // on: -1: not known

// ---- colours, eight of them: what there is without choosing, six of the theme's own, and one of one's own
enum { INK_ACCENT, INK_MINE, INK_THEIRS, INK_NAME };
float swatches_high(float w);
void swatches_draw(Rect r, int which, const char *choice, Color without, float alpha, bool live);   // choice: "theme", NULL: without
const char *swatch_choice(int which, int i);                         // "theme", "p:red"; NULL: one's own is to be picked

// ---- themes, each in its colours, with its name
float themes_high(float w, bool dark);
void themes_draw(Rect r, bool dark, float alpha, bool live);

float preview_high(float w);                                  // two messages as they look now
void preview_draw(Rect r, float alpha);
float gestures_high(float w);                                 // the same two, that show what a finger does
void gestures_draw(Rect r, float alpha);
void gestures_play(void);                                     // from its beginning, once

float icons_high(void);
void icons_draw(Rect r, float alpha, bool live);
void icon_pick(int i);
void icons_read(void);                                        // which one it is, from the system again
const char *icon_picture(int i);                              // photo.h's key; 0 is the app's own

bool looks_step(float dt);
AzValue looks_value(int what, int n);
void looks_forget(void);                                      // what was laid out for them
void hex_of(Color c, char out[8]);
const char *app_version(void);                                // "2.0 (214)"
