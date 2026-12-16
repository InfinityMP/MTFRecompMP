# Changelog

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
