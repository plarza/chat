// The account's tables. A step that has shipped can't change by a letter: a store that took it wouldn't open any more.
static const char FIRST_STEP[] =
  "CREATE TABLE meta (k TEXT PRIMARY KEY, v BLOB NOT NULL) STRICT, WITHOUT ROWID;\n"
  "         CREATE TABLE rooms (id TEXT PRIMARY KEY, n INTEGER NOT NULL UNIQUE, v BLOB) STRICT, WITHOUT ROWID;\n"
  "         CREATE TABLE events (\n"
  "             n INTEGER PRIMARY KEY, room INTEGER NOT NULL, seq INTEGER NOT NULL, h INTEGER NOT NULL, utd TEXT,\n"
  "             body TEXT, sender TEXT, ts INTEGER, emotes TEXT, v BLOB NOT NULL\n"
  "         ) STRICT;\n"
  "         CREATE UNIQUE INDEX events_at ON events (room, seq);\n"
  "         CREATE INDEX events_h ON events (h);\n"
  "         CREATE INDEX events_utd ON events (utd) WHERE utd IS NOT NULL;\n"
  "         CREATE TABLE message_links (\n"
  "             room INTEGER NOT NULL, target TEXT NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (room, target, seq)\n"
  "         ) STRICT, WITHOUT ROWID;\n"
  "         CREATE TABLE files (k TEXT PRIMARY KEY, v BLOB NOT NULL) STRICT;\n"
  "         CREATE TABLE import (k TEXT PRIMARY KEY, below INTEGER NOT NULL) STRICT, WITHOUT ROWID;";
static const char PAGES_STEP[] =
  "\n"
  "    CREATE TABLE pages (\n"
  "        room INTEGER NOT NULL, at INTEGER NOT NULL, fresh INTEGER NOT NULL DEFAULT 0, linked INTEGER NOT NULL DEFAULT 1,\n"
  "        rows INTEGER, ts INTEGER, shape BLOB, height REAL, look TEXT, PRIMARY KEY (room, at)\n"
  "    ) STRICT, WITHOUT ROWID;\n"
  "    CREATE INDEX pages_stale ON pages (at, room) WHERE fresh = 0;\n"
  "    CREATE TABLE page_rows (room INTEGER NOT NULL, at INTEGER NOT NULL, first BLOB, last BLOB, v BLOB, PRIMARY KEY (room, at)) STRICT;\n"
  "    CREATE TABLE links (\n"
  "        room INTEGER NOT NULL, target INTEGER NOT NULL, folds INTEGER NOT NULL, seq INTEGER NOT NULL, PRIMARY KEY (room, target, folds, seq)\n"
  "    ) STRICT, WITHOUT ROWID;\n"
  "    INSERT INTO pages (room, at, linked) SELECT DISTINCT room, seq >> 8, 0 FROM events;\n"
  "CREATE TABLE packs (room INTEGER NOT NULL, at INTEGER NOT NULL, v BLOB NOT NULL, PRIMARY KEY (room, at)) STRICT;\n"
  "\n"
  "    CREATE TABLE previews (k INTEGER PRIMARY KEY, v BLOB NOT NULL) STRICT;\n"
  "    CREATE TABLE previewed (room INTEGER NOT NULL, at INTEGER NOT NULL, shape BLOB NOT NULL, PRIMARY KEY (room, at)) STRICT, WITHOUT ROWID;\n"
  "";
static const char MEDIA_STEP[] =
  "CREATE TABLE media (n INTEGER PRIMARY KEY, k TEXT NOT NULL UNIQUE, seen INTEGER NOT NULL, size INTEGER NOT NULL, mime TEXT) STRICT;\n"
  "    CREATE INDEX media_seen ON media (seen, size);\n"
  "    CREATE TABLE bytes (n INTEGER PRIMARY KEY, v BLOB NOT NULL) STRICT;\n"
  "    CREATE TRIGGER media_gone AFTER DELETE ON media BEGIN DELETE FROM bytes WHERE n = old.n; END;";
