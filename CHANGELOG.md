# Changelog

## 0.3.0

- Sign in with your Infinity account: through the Infinity Launcher you are signed in already, and without it once with
  Discord on the Account page. It is the same gamertag as before, with its friends, ratings and rankings.
- Invite friends to the server you play on, and join them on theirs, from the Friends page.
- A new player gets the nearest server that answers, and can choose another one at any time.
- Servers that keep gamertags and PINs of their own work as before. A PIN is only ever sent to the server it is for.
- Needs nothing new from a server, and 0.2.2 can still be used: both play together. After going back to 0.2.2, its
  account is where it was.
- The mod's folder has a new file, infinity.dll (Linux: libinfinity.so): Infinity's library.
- After this update from 0.2.2 the game stays closed: start it again yourself, this once.
- Server: built on npln-protocol, and it takes an Infinity sign-in only when it was made for this game.

## 0.2.2

- Server: accepts sign-ins from Infinity's identity service under its new address, https://id.infinitymp.dev, as well
  as the old one (`[identity] also_issuer`).
- The mod is the same as 0.2.1's.

## 0.2.1

- Infinity moves to infinitymp.dev: the server list comes from https://beholder.infinitymp.dev by default. A directory
  set by hand, beholder.anarqz.dev too, is kept, and the anarqz.dev names keep working.
- An Infinity account saved under https://id.anarqz.dev is the same account under https://id.infinitymp.dev, so a
  server that names the new address keeps you signed in.
- Server (Docker): an announced server lists itself on https://beholder.infinitymp.dev unless `MTFMP_BEHOLDER` says
  otherwise.
- The license changed to AGPL-3.0-or-later.
- A new About page in the mod's menu: the version, credits and links to the source.
- Server: `--version` names the release first ("MTFRecompMP server 0.2.1").

## 0.2.0

- Ranked Match works: searches in the four modes and with Search All Modes, the rating after a match, Repeat Search,
  Rankings and Past Rankings. The server keeps the ratings and decides every result: who leaves a match loses it.
- Server: ratings and rankings are kept in `ranked.db` in the data directory. Back it up with the rest.
- Server: a ranked search that finds nobody ends, usually within 90 seconds, so that the game can try another mode or ask.
- Tested with singles on Windows. Doubles in Ranked Match is untested.
- The mod itself is the same as 0.1.0's, which also works with a 0.2.0 server.

## 0.1.0

- First release: online play for mtf-recompiled through the game's own menus, with Infinity accounts, friends and the
  server list.
- Online Room works: a room can be created, found in the list and joined, and a match played in it. Rooms hold the
  players of their match type, and private rooms and rooms in a match stay out of the list.
- Needs InfinityMP's mtf-recompiled 1.1.0 or newer, which loads mods.
- Tested with singles on Windows. Doubles, Special Match, Hosted Match, Room ID, invites, Ranked Match and Linux are
  untested.
- Server: the list of live lobbies shows public, friends and private rooms, and which are in a match.
