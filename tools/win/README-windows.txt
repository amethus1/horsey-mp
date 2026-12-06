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

If the game is not found, point the launcher at it, in a Command Prompt here:
    set HORSEY_GAME_EXE=D:\SteamLibrary\steamapps\common\Horsey Game
    "Play Horsey MP.bat"

Logs and screenshots: run\play\hook.log, run\play\shots\.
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
game's program that have only been worked out for the Mac (Apple silicon) build.
The Windows game is a different program, so the mod checks for it and switches
those parts off rather than touch the wrong memory. hook.log says which are off.
Mapping them for the Windows build is the next step (the memory scanner, "scan" and
"peek" commands in src/scan.c, works on Windows for that).
