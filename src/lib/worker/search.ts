// Message search on this device: the engine reads each chat's history into its store and
// searches what it holds (the server can't search encrypted chats). rooms.ts passes the
// requests on; results of a room's search arrive on `search:<id>`.
export {};
