Horsey MP for Windows
=====================

Play
----
1. Install Horsey Game with Steam as usual.
2. Put this HorseyMP folder anywhere (Documents, say).
3. Double-click "Play Horsey MP.bat".
4. In the game press Tab for the multiplayer panel: host a game, or type a room
   code and Join.

The launcher (hmp_launch.exe) finds the game in your Steam libraries, starts it,
and loads the mod (hmp.dll) into it. Steam's files are never changed. The Steam
game has SDL built into Horsey.exe, so the mod hands the game's SDL over to the
SDL3.dll in this folder (keep SDL3.dll and libiconv-2.dll next to hmp.dll). The mod
plays on its own copy of your save, in run\play\save (a copy of the game's
save\save1.dat made on the first start), so your real ranch is never written to.

Updates
-------
Each time you start it, "Play Horsey MP.bat" first checks GitHub for a newer Windows
build (the windows-latest release of amethus1/horsey-mp, made on every change) and
brings this folder up to it before the game starts. Your run folder (your ranch in
the mod, settings, logs) is kept. With no internet it simply starts the version you
have. To skip the check, set HMP_NO_UPDATE=1 first.

If the game is not found, point the launcher at it, in a Command Prompt here:
    set HORSEY_GAME_EXE=D:\SteamLibrary\steamapps\common\Horsey Game
    "Play Horsey MP.bat"

Logs and screenshots: run\play\hook.log, run\play\shots\.
Backups: each start keeps a copy of the mod's save in run\play\backups (the last five
different ones). To go back to one, with the game closed, copy it over
run\play\save\save1.dat.
Another copy on the same PC (for testing): set PLAY_AS=p2 before starting it.

Relay
-----
To meet friends with a four-letter room code, everyone uses the same relay server.
Put its address (HOST:PORT) on the first line of relay\default.txt, or set HMP_RELAY.
relay.exe is the relay server itself (default UDP port 47900; allow it through the
Windows firewall).

What works on Windows
---------------------
The mod's own parts work: the panel, hosting and joining (by address or room code,
through the relay), chat, the line-up and the shared race view, the record book.
Windows and Mac players can be in the same session.

The parts that reach into the game itself (reading your own race screen, entering
your horses, the map and trucks, money, bets and trading) use addresses inside the
game's program. They have been worked out for the Steam build of the Windows game
(build 27098912) as well as the Mac one: racing on the main track and the Old
track, the Paddock, other players' trucks on the map, money, and trading animals
and tools all work. The mod checks that the game is that build, and on any other
build it switches those parts off rather than touch the wrong memory (hook.log
says so). After a game update they need mapping again (the memory scanner, "scan"
and "peek" commands in src/scan.c, works on Windows for that).
