-- 账号的昵称和头像（src/profile.js）。可重复执行。
CREATE TABLE IF NOT EXISTS profiles (
  user TEXT PRIMARY KEY,              -- the account's login name
  name TEXT NOT NULL DEFAULT '',      -- '': the login name is shown
  name_key TEXT UNIQUE,               -- the name without width, case and spaces: no two accounts look the same
  avatar TEXT NOT NULL DEFAULT '',    -- R2 avatars/<avatar>; '': none
  updated_at INTEGER NOT NULL
);
