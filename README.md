# Horsey MP

A multiplayer mod for Horsey Game: friends race their horses against each other
live, and anyone can watch and bet game money without racing. Each player keeps their
own game, ranch and save.

Status: **live horse races work.** Tested on one Mac with three copies (two racers
and a spectator) over many races: synced start, the shared race on every screen,
finish times, results and the betting pool, with a player's own horse (found by
itself) racing against a test copy's, and three players racing three horses each at
the Old Abandoned Track (8 at a time). Players in a session also see each other's
trucks on the map, with what each is doing, can trade money, tools and any
animal riding in their trailer (or lend a horse, say a stud for breeding), and chat.
Every copy keeps a record book of the races it saw (wins, places, best times, who
won and lost at betting), and the panel shows live odds. Friends meet with a
four-letter room code through a small relay server, so nobody opens router ports.
Tested with several copies on one Mac, directly and through the relay; not yet
tested between two Macs.

## Ground rules

- The Steam install is never modified. The mod runs in a private copy
  (`build/HorseyMP-dev.app`) made from your own installed game.
- Your real save is never touched. Each running copy gets its own save folder under
  `build/run/NAME/save/`, seeded with a copy of your save on first launch.
- `build/` contains the game's own files. Keep it on your machine and never share it.
  Only `src/`, `tools/` (with the relay server in `tools/relay/`), `parked/`,
  `build.sh`, `Play Horsey MP.command` and this README are the mod (and `.gitignore`
  keeps `build/` out of the repository).

## Run it

```bash
tools/make_dev_copy.sh      # once, and again after the game updates
./build.sh                  # builds build/libhorseymp.dylib
tools/launch.sh p1          # starts a copy named p1 (MUTE=1 for no sound)
```

`make_dev_copy.sh` looks for the game in Steam's default library. If yours is in
another library, point it at the app: `HORSEY_GAME_APP=/path/to/Crispr.app
tools/make_dev_copy.sh` (Steam > Horsey Game > Manage > Browse local files).

Steam does not need to be running: the game only logs that Steam is unavailable.

**Or double-click `Play Horsey MP.command`** in Finder: it checks for Apple's command
line tools, makes the dev copy the first time, builds the mod when its sources
changed, and starts your copy (named `play`; `PLAY_AS=NAME` for another). Host or
join from the panel in the game (below). It uses the relay named in
`tools/relay/default.txt`, if there is one.

**It keeps itself up to date.** In a copy cloned with git, the launcher first takes
the newest version from GitHub (`git fetch`, then a fast-forward), then rebuilds.
It leaves a copy alone when files in it were changed by hand or it has commits of its
own, and plays the version it has when GitHub does not answer within 15 seconds.
`HMP_UPDATE=0` skips it. Everyone in a session needs the same version: when they
differ, the game says whose mod is older.

**Your save is backed up.** Each copy plays its own save, `build/run/NAME/save/`,
copied from your real one the first time; your real save is never written. Every
launch first keeps a copy of it in `build/run/NAME/backups/` (the last five, dated;
none when nothing changed). To start again from your real save (after playing
without the mod, say), double-click **`Refresh Horsey MP Save.command`**: with the
game closed, it shows what it will copy where, asks, backs up the copy's save and
replaces it with the real one (`PLAY_AS=NAME` for a copy other than `play`).

The mod works with the Apple-silicon game (the build in the table below). On an
Intel Mac, or after a game update it does not know, it checks the game's code first
and switches racing, the map, trading and money off rather than touch the wrong
memory; `launch.sh` says so, and says when Steam has updated the game since the dev
copy was made.

Drive a running copy from a terminal (each command waits until the game has run it):

```bash
tools/cmd.sh p1 "key right 30; wait 30; shot after"   # screenshot in build/run/p1/shots/
tools/cmd.sh p1 "watch Crispr+1202e8,2f8,28 f32 truck_x"
tools/cmd.sh p1 quit
```

The full command list is at the top of `src/hook.c` and `src/scan.c`.

## Run it on Windows

The mod also builds for Windows: a DLL (`hmp.dll`) and a launcher (`hmp_launch.exe`)
that starts the game from your Steam install with the mod loaded. Nothing in the
Steam folder is changed, and no dev copy is needed.

**Get it:** download the `HorseyMP-windows` package from the latest run of the
*tests* workflow (GitHub > Actions), or build it with MinGW-w64 on Linux, macOS or
MSYS2:

```bash
./build-windows.sh          # -> build/windows/HorseyMP/ (and a .zip of it)
```

**Play:** copy the `HorseyMP` folder to the Windows PC and double-click
`Play Horsey MP.bat`. The launcher finds the game in your Steam libraries (or set
`HORSEY_GAME_EXE` to its .exe or folder), seeds `run\play\save\` with a copy of
`%APPDATA%\CaptainGames\Horse\save1.dat`, starts the game paused, loads `hmp.dll`
into it and lets it run. The same environment variables as `tools/launch.sh` work
(`PLAY_AS`, `SEED`, `MUTE`, `WIN`, `HMP_*`, `FOREGROUND`). The log is
`run\play\hook.log`. `relay.exe` is the relay server, for a Windows host.

**What works on Windows:** the same as on the Mac (Steam build 27098912 of
Horsey.exe; the mod checks the exe's link time stamp and size and switches the game
parts off on any other build, rather than touch the wrong memory): the panel, hosting
and joining, chat, your race screen, entering horses, *Go to*, the map's trucks, money,
bets, trading, horse cards, places and genes, the world map, the wider map view, wild
animal cards and radar, horse codes and sharing them in chat, ranches and backups.
Windows and Mac players can share a session. The memory scanner (`scan`, `peek`,
`watch`) and `dump` work on Windows too.

How it loads: `hmp_launch.exe` creates the game's process suspended and has it call
`LoadLibraryW` on `hmp.dll`. By then Windows has loaded `SDL3.dll` and filled in the
game's import table; `DllMain` points the game's entries for the hooked SDL
functions at the mod's (the Windows counterpart of dyld interposing), and the mod
starts at the first hooked call. Draw calls are traced with
`RtlCaptureStackBackTrace`, since Windows code need not keep frame pointers.
`tools/win/test/` holds a stand-in SDL3 "game" that CI starts through the launcher on
a Windows runner, to check the whole path with SDL's own `SDL3.dll`.

## Race with friends

Everyone runs their own copy of the game with the mod. One player hosts and the
others join.

**From the game:** press **Tab**. Outside a session the panel has your name, *Host a
game*, and a box to type a room code (or an address) with *Join*. With a relay set
(below), hosting gives a four-letter **room code** (*Room code KQXB, give it to
friends*); friends type it and press Join. Without one, hosting shows your address
for players on the same network, always in full. *Leave* in the panel ends the
session. Offline the panel keeps its *Records* and *Options* tabs. Your name, relay
(set it in *Options*), the last address or code you joined and every choice in
*Options* (horse care, entering horses, Race or Watch, chimes, sound, starting races,
the bookie's tips) are kept in `build/run/NAME/mp.cfg`, and come back next time.
If the host goes quiet for 8 seconds the panel says *Lost touch with the host* and
offers **Rejoin**, which joins the same game again in one click.

**Games nearby:** on the same network (or the same computer) there is nothing to
type. A host tells the network it is there once a second, and the *Play* tab lists
the games it hears under *Games nearby* (*Alice's game, 2 players, lobby*) with
**Join**. A game hosted through a relay is joined with its room code through that
relay (taken from the host if you have none set); one hosted without is joined at
its address. Only the *Play* tab listens, and only outside a session.

**The relay** (`tools/relay/relay.c`) lets friends meet across the internet without
opening router ports: every player talks to it, and it passes packets on inside a
room. It never looks inside them. Run it on any computer with a public address (a
small cloud server is plenty):

```bash
cc -O2 -o relay tools/relay/relay.c && ./relay 47900          # ./relay 47900 127.0.0.1: this machine only
```

Then each player points the mod at it once: `HMP_RELAY=your.server:47900` at launch,
`mp relay your.server:47900`, or a line `relay=your.server:47900` in `mp.cfg`
(`tools/relay/default.txt` sets it for the double-click launcher). The relay uses UDP
port 47900; rooms close after 30 seconds without the host. So that one address cannot
take it over, it allows 4 rooms hosted and 24 places in rooms per IP address, which
is enough for a whole LAN party behind one router. It drops packets over 1400 bytes;
the mod keeps all of its packets under 1200.

**From a terminal**, by address. Each player sets their name:

```bash
HMP_HOST=47800 HMP_NAME=Alice tools/launch.sh p1                # host
```

```bash
HMP_JOIN=192.168.1.20:47800 HMP_NAME=Bob tools/launch.sh p1     # joins
```

```bash
HMP_JOIN=192.168.1.20:47800 HMP_NAME=Carol tools/launch.sh p1              # joins, watches
```

The host's Mac must accept UDP on port 47800 (macOS may ask once). Over the internet
without the relay, the host also forwards UDP 47800 on their router. `HMP_BIND=127.0.0.1`
keeps a test session on one Mac. `HMP_HOST=relay` hosts through the relay and
`HMP_JOIN=KQXB` joins a room code. A host (or relay) given by name, like
`HMP_JOIN=my.host.name:47800`, is looked up in the background, so a slow DNS does not
freeze the game. `HMP_LOSS=20` drops 20% of the packets a copy sends, to try a bad network.

Players are only heard from where they joined: the host ignores packets that claim to
be a player from any other address, and players hear only their host. Everything
read off the network is checked (lengths, counts, names, numbers) before use.

In the game, **Tab** shows or hides the multiplayer panel (or its *Hide* button; the
small *MP* tag left when it is hidden brings it back). The panel is written in the
game's own font, in the style of the game's menus (flat colours, the game's blue for
what is picked, its green for the main button). At the top, on every tab:

- your name, how you are connected (*hosting*, *joined*) and your money; how friends
  join (the **room code**, or your address for players nearby) with **Copy**, and
  **Leave**;
- **What now**: a coloured note saying what to do or wait for (*Pick a track below*,
  *Putting your horses out (2 of 3)*, *Ready! Waiting for Rider to start the race*),
  with a hint under it. With the panel hidden, the *MP* tag shows the same line;
- three tabs: **Race**, **Records** and **Options**.

**Race** (the usual tab):

- **I want to: Race / Watch**, then *Horses: 1 2 3 4* at the old track and *Go to:
  Old track / Race track* on the map, which takes you straight in through the
  game's own way into a place (as reaching it by truck does). *More...* opens every
  other place your save knows (Lasso-Mart, the Saloon, the farms...), and works
  offline too, from the *Play* tab.
- **See the line-up**: a view of every racer's horses on their start lines, live,
  as they are put out (all players see each other's). Click a horse (or its row in
  the panel) to inspect it: a card with the horse drawn large on a patch of track,
  its name, owner, age (and the age it is too old to race at), its **genes** (what
  stands out: *Speed x1.33, Long legs, Narcolepsy*; hover for all), its record in your
  record book (races, wins, top 3, best time), where it is now, the money on it and
  what it pays, *Back it* and *Trade with* its owner; **<** and **>** (or the arrow
  keys) go through the other horses. *Back to
  my game* (or Escape) closes the line-up. The card also works during a race,
  smaller, at the bottom right.
- **Line-up / Race**: every horse with its colour, name, owner, state (a coloured
  label: ready, coming, busy; then lane and place), the money on it, its **live
  odds** (what a winning bet gets back, *2.7x*, from the pool as it stands; hover
  them for what that means) and a *Back* button. Racers with no horse out yet, and
  who is watching, are listed under it.
- **Trade with**: a button for each other player, to open a trade with them.
- **My bet**: - / + (5 at a time), +25, All, 0. *Back* on a horse sets $5 if no amount
  is chosen yet. Under it: *If it wins now: about $16 back*.
- The host's **Start race** (with how many racers and horses are ready) and *End
  race*.

**Records** is the **record book**, in four parts: *Horses* (the best horses this
copy has seen race: wins, top 3 places, best time, by owner and horse name, kept from
one session to the next in `records.txt`), *Bettors* (bets won, money up or down),
*Loans* (with *Give back* / *Ask back* / *Take back*) and *Trades* (your last trades;
hover one for all of it; every one is in `trades.txt`).

**Options**: *Keep horses: fed / rested / young*, *Relay* (type a server; it is kept
on Return or when you click away), *Enter horses: I do it myself / the mod does it*
(off unless you turn it on), and a test lane (racing one of the game's own horses). Hover a button for
what it does.

When the panel is taller than the window, its tab scrolls (mouse wheel, or drag the
scrollbar).

**During a race** the board at the top left shows each lane by number with how far
its horse has got (yours ringed); click a row to inspect that horse. The start is
counted down in big numbers, then *GO!*.

**Chat**: press **T** (or *Chat* on the panel or the race board) for the Say bar: type
a line and press Return (or *Send*), or click a quick shout (*Go go go!*, *Nice
horse!*, *Rematch?*, *Ha ha!*, *Good race!*). Lines show at the bottom of the screen
for a while, and over the speaker's truck on the map. A line is sent again until every
player has it, so a dropped packet does not lose it (loan calls work the same way).

**Notices** pop up at the top of the screen for a few seconds: players joining and
leaving, a race starting, who won, and anything that went wrong.

**Typing** in the mod's boxes (name, join code, chat) takes any keyboard layout.
Cmd+V (or Ctrl+V) pastes, Cmd+A selects all, Cmd+Backspace clears. **Escape** closes
the mod's topmost box (the trade box, then the horse card, then the line-up or race
view); with none open, the game gets it as usual.

**On the map** you see the other players' trucks where they are, facing the way
they drive, with a label: their name, and *driving*, *stopped*, *at the Old track,
3 horses out*, *putting horses out*, *at the race track*, *racing in race 4*, a bet
they have on the race, or the place they are in, by the game's own name (*at
Lasso-Mart*, *at the Saloon*, *at Bob's Farm*, *at home*). The line-up lists racers
who are elsewhere the same way. A truck whose player has left the map stays
where they left it, see-through. Players off screen get a label at the window's
edge pointing their way, with how far they are in map tiles.

**Trading.** Click another player's truck on the map to ask them to trade. They
get a box with *Trade* and *No thanks*. Once they agree, each of you fills in what
you give:

- **Cash** (from your game money),
- **tools**: lassos, shovels, gun shots, fences and the balloon (only the ones you
  have are listed, with how many),
- **animals from your trailer**: one button per animal riding in it (horses, and any
  other kind the game lets you carry), up to 4 per trade. Hover a button to see its
  kind, age and genes. The other side sees each animal you offer with its genes
  under it (*Speed x1.00, Strong legs*), so the deal can be judged.

Each animal you pick can be **given** or **lent** (*GIVE* in amber / *LEND* in teal
under the buttons; their side shows *GIVEN* or *LENT TO YOU* the same way).
A lent animal goes to the other player like a given one, but it is a loan: they can
breed from it, race it and so on, and then *Give back* in their record book sends it
home. You can *Ask back* (their mod sends it back as soon as it is in their trailer).
If they are not around to give it back, *Take back* rebuilds it in your trailer from
the copy your mod kept when it left (theirs stays in their game). Loans are kept in
`loans.dat` on both sides, so they last over restarts.

You see the other side's offer live, animals with their kind and age. When you both
press *Accept* on the same two offers the trade happens; any change to either offer
takes both *Accept*s back. Money and tools change at once. Each animal you give is
packed by the game's own save code, leaves your trailer, and is rebuilt in the other
player's trailer by the game's own load code, with its name, genes, age and results
(not its parents, who stay in the giver's game). If their game does not confirm it
within a minute (they left, say), it comes back into your trailer. It is kept on disk
(`parcels.bin` in the copy's folder) until it arrives. If your game closes first, it
goes back into your trailer the next time your truck is on the map, unless the save
still has it because the game was not saved after the trade. Animals standing
out at a track are not in the trailer: drive off (they climb back in) to trade them.

How racing works:

- **Racers** at the race track enter their horse as in the game: drive to the
  Paddock, drag a horse from your trailer into the corral, and go to the Track. The
  mod never moves a horse or your truck by itself. The mod finds your horse's lane
  by itself (the game marks it with a blue *Win* flag), counts you as a racer unless
  you chose *Watch*, and shows you as *ready*. With *Options: Enter horses: the mod
  does it* (or `HMP_AUTOENTER=1`), a racer who arrives at the track with no horse
  entered is taken to the Paddock. The mod drags a horse from the trailer into the
  corral (the game's $25 entry fee, as you would) and goes back to the Track. If the
  game turns a horse away (hungry or tired), it tries the next one and says so when
  none will do; *Keep horses: rested* helps.
- **Or race at the Old Abandoned Track** (the game's practice track): on the map,
  open the panel and press *Go to: Old track*. The mod moves your truck, with the
  horses in its trailer, to the track and drives in. There you drag your horses from
  the trailer onto the start line, with no entry fee. With *Enter horses: the mod
  does it*, the mod puts them out itself, one below the other, and again after every
  race. *Horses: 1 2 3 4* in the panel says how many (or `HMP_HORSES=3` at launch,
  `mp horses 3`). Each horse on the start line gets its own lane in the shared race. Racers at
  the two tracks race each other. *Go to: Race track* takes you to the main track
  the same way.
- Without a horse of your own you can still race one of the game's horses: in the
  panel choose *Race*, then *Options*, *Test: race lane* (or set `HMP_RACE=3` before
  launching).
- **Spectators** choose *Watch*. Anyone can bet: press *Back* next to a horse.
  After a race, **Repeat: $X on NAME** puts the same bet on the same horse again.
- Horses go by the names their players gave them, read off the game's own name
  labels (a horse whose name is not known yet shows as *Rider #2*).
- The **host** presses *Start race*, or chooses *Options: Start races: when all are
  ready*: once every racer is ready the race starts by itself 10 seconds later
  (time to bet; the panel counts down), and stops counting if anyone is no longer
  ready. Up to 8 horses go in: every ready racer's first
  horse, then their second, and so on. A racer still putting horses out is not
  ready until they are all out. With more than 4 horses the lanes are closer
  together.
  After a 5 second countdown the mod starts every racer's own race at the same
  moment: it clicks *Race!*. (Racing one of the game's horses, it first chooses
  the game's *Win?* bet on that lane, the game's usual $5 bet, which it needs
  before it shows *Race!*, and clicks through any tip from the bookie.)
- Every screen then shows **the shared race**: each racer's horse, copied from their
  own screen every other frame, falls and all. The camera follows the leader, and a
  name tag shows `<` when its horse has dropped behind the camera.
- The race ends when every racer has finished, 30 seconds after the first finish,
  once each horse still out has gained less than a tenth of the track in 15
  seconds (fallen, or on its back kicking itself along), when the host presses
  *End race* (top right of the race screen), or after 3 minutes. Finishers are ranked by their finish time in
  their own game, the rest by how far they got.
- Races run 4 to 8 furlongs (the old track's sign changes its distance when
  clicked), so finish times are scaled to 8 furlongs before they are compared.
- **Bets** are taken from game money when the race starts and go into one pool. The
  pool is shared by those who backed the winner, in proportion to their stakes. A
  losing bet is lost: when nobody backed the winner, the winning horse's owner takes
  the whole pool. If no horse finished, the horse that got furthest wins. Shares are
  whole dollars; the dollars left by rounding go to the largest fractions, so the
  whole pool is always paid out.
- During the race a small **race board** at the top left shows every horse's
  progress (the ones off screen too; yours ringed in gold), your bet and *Chat*. Your
  own horses' name tags are tinted blue on the track, and the horse you bet on has a
  gold *$* by its name.
- **Back to my game** (top right of the race screen, or Escape) leaves the race or
  its results for your own game, at any time; *Watch the race* / *See the results* in
  the panel goes back to it.
- The results stay up for 15 seconds; the host's **Next race** (in the panel and at
  the bottom right of the race view) ends them after 3.
- After the results the mod clicks your race on, so your game goes back to the
  betting booth (at the old track: *Restart*, and your horses go out again). Your
  horse is then no longer entered: enter one again for the next race (or the mod
  does, if you asked it to). If your horse wins in your own game, the game pays its own prize as usual.

**Horse care** (optional, for anyone, also without multiplayer): in the panel,
*Keep horses: fed / rested / young*. While a switch is on, the mod keeps every horse
the game draws (on the ranch, in the Paddock, at a track), and every horse in the
trailer and in the place you are in, drawn or not, from being hungry, tired or too
old to race, so it can race again straight away. The game only lets a tired
horse sleep, and sleeping is what moves its days on: turn *rested* off for a night.
Without the panel: `HMP_CARE=all` (or `food,rest,age`) at launch, or the command
`care all|none|food,rest,age`. *Options: Feed & rest now* does it once, straight away,
for the horses in the trailer and in the place you are in. A red line in the panel
warns when a horse in your trailer has 2 days or fewer left (*Getting old: Jackie, 2
days left*).

**More, for anyone:**

- **Horse cards**: hold the mouse over any horse the game draws (on the ranch, in the
  Paddock, in the trailer, at a track) and a card beside it shows its name, its age
  and days left, whether it is hungry or tired, and its genes. Press **B** over a
  horse to pick it as a parent: every other horse's card then adds what a foal of
  the two might get (*Speed x1.00 to x1.33, Long legs 25%*), worked out as if a foal
  takes one of each parent's two alleles of each gene at random. B over it again
  unpicks it. *Options: Horse cards* turns the cards off.
- **Records: Mine** lists your horses: the ones in your trailer and the ones you left
  in a place no one lives in (the Old Abandoned Track, say), with where they are,
  their age (red when 2 days or fewer are left), their speed gene and their best time
  in your record book; hover a row for all its genes. The neighbours' horses and the
  Race Track's runners are left out.
- **Chimes**: a soft chime when a race counts down and starts, when someone asks you
  to trade, and for chat (*Options: Chimes*). **Sound** in the panel's header mutes
  the game and the mod at once.
- **Options: Bookie's tips: skip them**: once you pick a bet at the race track, the
  mod clicks through what the bookie has to say, so *Race!* shows at once.
- **The world map (M)**: the whole island on one screen, drawn from the game's own
  tiles (sea, sand, grass, roads, trees), with every place, your truck and the other
  players' trucks. Click a place to go straight in (from the map; leaving it puts your
  truck at its door), right-click to pin a waypoint (right-click it again to drop it):
  an arrow at the edge of the map view then points to it, with the distance in tiles,
  until you get there. The wheel zooms the world map; M or Esc closes it.
- **A wider map view**: the wheel over the map (or *Options: Map view*) shows up to
  twice as much of the world around the truck (normal, 1.5x, 2x). Clicking to drive
  works as before.
- **Wild animals**: hold the mouse over a wild animal on the map for its card (the same
  card as your own horses', B included, so you can see what a foal with a wild horse
  might get). *Options: Wild radar* (on by default) rings the rare ones on the map with
  a word for what makes them rare (a moose, a giraffe, an alligator, or a horse with
  an unusual gene: *Long legs*, *Two legs*, *Spastic*, real speed), shows an arrow for
  the nearest three within 40 tiles, and marks them gold on the world map. The common
  wild-horse genes (strong, weak or short legs, small) do not count.
- **Horse codes**: *Records > Mine > Share a horse*, then *Copy* by a horse: its code
  (`HORSE1:...`, about 420 characters) goes to the clipboard and into a `.horse` file in
  `build/run/NAME/horses/`. *Paste a code* adds a horse from a code someone sent you to
  your trailer; *Files* lists the `.horse` files in that folder to add. Every code is
  checked against what the game's loader handles safely before the game sees it.
  *Options: Horse codes: off* hides all of it.
- **Horses in the chat**: in a game, *Chat* by a horse (next to *Copy*), or pasting a
  horse code into the Say bar, shares that horse with everyone. Its line reads
  "Alice shared Hippie (Speed x1.00, Weak legs)" with *Copy* (its code) and *Add* (a
  horse born from it joins your trailer); the mouse over its name shows all its genes.
  It travels as `PK_SHARE`, the name and the game's save of the horse, and every player,
  the host too, checks that save before keeping it or passing it on.
- **Ranches**: *Options: Ranch* keeps more than one save. *Main* is the copy's own save;
  *New* makes another ranch (a copy of this one, or empty: the game then starts a new
  ranch), and *Play next* picks the one the next start plays (*Quit game* is there too).
  Each ranch keeps its last five backups; *Go back* by a backup restores it at the next
  start, after backing up the save it replaces (*Undo* changes your mind).
- **Panel size** (*Options*): *Auto* (by the window's height), or 1x, 2x, 3x for the
  mod's panel, cards and boxes.

The same actions as commands (`tools/cmd.sh` or `HMP_SCRIPT`): `mp host [PORT]`,
`mp join HOST:PORT`, `mp name NAME`, `mp race` (my own horse), `mp race LANE` (the
game's horse in that lane), `mp horses N` (old track: horses to put out), `mp watch`,
`mp bet NAME AMOUNT` (or `NAME#2` for a racer's second horse), `mp bet none`, `mp start`,
`mp end`, `mp go track|old`, `mp scene` (log where I am and the game's places),
`mp enter N` (go into place N, from the map), `mp autoenter 0|1`, `mp next` (host: end the
results), `mp autostart 0|1`, `mp mute 0|1`, `mp chime N` (play chime N), `mp skiptips 0|1`,
`mp rejoin`, `mp roster` (log every animal and where it is), `mp nearby` (log the games
nearby) and `mp nearby N` (join the Nth), `mp cards 0|1`, `mp hover X Y` (tests: put the mod's
mouse there, as cards need: injected moves do not reach the mod) and `mp parent` (as B), `mp leave`, `mp relay HOST:PORT|none`,
`mp say TEXT`, `mp chat` (open the Say bar), `mp key C` (a letter key, M say, as the mod sees it),
`mp tap X Y [right]` (a click, as the mod sees it), `mp wild` (log the wild animals on screen),
`mp packs` (check that every animal's save would make a horse code), `mp type TEXT|enter|escape|backspace|paste|selectall` (into the focused text box), `mp esc` (the Escape key), `mp move X Y`, `mp wheel DY`, `mp tab race|records|options [horses|bettors|loans|trades|mine]`, `mp panel 0|1`, `mp lineup 0|1`, `mp view 0|1` (the race view on or off), `mp pick N` (inspect
horse N on screen, 0 none), `mp options 0|1`. Trading: `mp trade NAME` (ask),
`mp trade none`, `mp yes`, `mp no`, `mp offer CASH LASSOS`, `mp item I N` (offer N of
tool I: 0 lasso, 1 shovel, 2 gun shots, 3 fence, 4 balloon), `mp give N` (offer, or not,
animal N of your trailer), `mp lend N` (offered animal N is lent, not given; `mp lend
0` gives all), `mp accept`, `mp cargo` (log what is in your truck), `mp loans` (log
them), `mp loans back N` (give back, ask back or take back loan N). Tests:
`mp tool I N` adds N of tool I to your truck (`N` 0 takes it away);
`mp clone N` makes a copy of animal N in your own trailer through the same pack and
rebuild a trade uses; `mp drop N` takes it out; `mp deaf 1` ignores animals sent to you.

**Test on one Mac:** `tools/race_test.sh` starts three copies (Alice hosts and
races, Bob races, Carol watches and bets on Bob, Alice bets on herself), runs one
race and leaves screenshots in `build/run/r1..r3/shots/`. `tools/race_test.sh again`
runs another race, `tools/race_test.sh quit` closes them. The copies' saves are
seeded from the copy `build/run/dev` (`SEED=dev`), which is parked beside the race
track; use `SEED=NAME` for another copy parked there.

**Unit tests:** `make test` builds and runs the tests in `tests/` (codecs, the session on
the wire, trades, the betting pool, and a fuzz loop over every decoder) with AddressSanitizer
and UBSan; no game or SDL needed, and CI runs them on every push.

### Limits

- The Paddock entry drags at fixed spots (the corral, the signs), measured on a
  1440x810 window; other sizes scale with it, but this is checked in one save only.
- When racing one of the game's horses, the *Win?* bet the mod makes on that lane
  is paid or lost in your game as usual.
- Each racing horse sends a pose of about 550 bytes (a plain horse) to 800 (a big
  spotted one), 30 times a second, and the host passes every pose on to every other
  player: about 17 to 25 KB a second for each horse, to each player.
- The session state goes out ten times a second. Each player's details travel as the
  changes since a copy both sides keep (sent whole when it changes a lot, every few
  seconds and when someone joins): about 370 bytes for three players, under 500 for
  eight racing.
- At most 8 players and 8 horses per race (a racer can race up to 4, at the old
  track). The game's cloth font has the numbers 1 to 5; lanes 6 to 8 get theirs in
  the game's UI font.
- Racing several horses sends a pose for each.
- Trading moves animals in the trailer only. A traded animal's old game object is
  kept, unused (a few hundred bytes), in case anything in the game still points at it.
- Loans are honour-based: a borrower's mod gives the animal back when asked, but a
  borrower who quits for good keeps theirs (the lender takes back a copy).
- If a delivery confirmation is lost for a whole minute while the animal did arrive,
  both games end up with it (the giver gets it back rather than losing it). The same
  goes for a game that closes while an animal is on its way.
- *Games nearby* uses multicast (239.255.72.77, port 47799, one hop). A network that
  drops multicast (some guest or office Wi-Fi) lists nothing: type the code or address.
- The foal preview is a guess at how the game passes genes on (one allele from each
  parent), not read from its code.
- *Mine* tells your horses from the neighbours' by where they are: a horse you leave
  in a place where someone lives is not listed.

## How it works

The game is a native C++ program on SDL3 with no mod support. `make_dev_copy.sh`
re-signs a copy without the hardened runtime so macOS lets it load our library
(`DYLD_INSERT_LIBRARIES`). The library replaces a few SDL3 functions the game
imports (dyld interposing):

| SDL function | What the mod does there |
|---|---|
| `SDL_GetPrefPath` | hands the game the copy's own save folder |
| `SDL_RenderPresent` | once per frame: runs commands, the network and race logic, draws the mod's screens, takes screenshots |
| `SDL_PollEvent` | logs real input and adds injected key and mouse events; the panel and the shared race keep their clicks |
| `SDL_RenderGeometryRaw` and others | reads the race screen (`src/race.c`) and hides the game's drawing while the shared race shows; `dump` records one frame's draw calls |
| `SDL_CreateTexture*` | numbers textures and hashes sprite sheets (the same on every Mac) |

**Reading the race screen.** The game keeps frame pointers, so for each draw call the
mod walks the call stack and keeps the return addresses inside the game. Those say
which piece of game code drew it: the lane lines, the finish post, a horse, the
place labels, the bet ticket and so on (table below). A horse is a few hundred
triangles: the mod copies them relative to the horse, so other players can draw it
in their own lane. Each horse is told apart by the game's own object for it.

**On the wire.** Every packet stays under about 1200 bytes, which travel whole on any
path, so no packet is split on the way and lost whole when one piece goes missing.
The host's state packet sends each player's details as the changes since a copy both
sides keep. A newcomer, or someone with too many changes, gets the whole copy (about
300 bytes). With eight players and four trades under way, not everyone fits in one
packet, so they take turns, and nobody waits more than a few tenths of a second. A
traded animal (packed, a few hundred bytes, up to 4 KB) goes in pieces of 1000
bytes that the other game puts together (`src/proto.c`, `animal_piece`).

**Places and genes** (Mac and Windows builds; found with the scanner and by reading
the game's code, `src/cargo.c` and `src/genes.h` have the details). The game object's
+0x254 (Windows +0x264) is the place you are in (-1 the map); +0x448 (Windows +0x458)
points at the game's places, each with its
name ("Lasso-Mart") and spot on the map; the function that takes you into one when
the truck reaches it can be called directly, and a place's animals are a list like
the trailer's. An animal carries its 240 genes twice (two copies of 240 bytes), and
the game works a gene out from the lower and higher of its two alleles, weighted by
the gene's `m` in `genes.xml`. The mod reads `genes.xml` from the game's folder and
does the same.

| Files | What they do |
|---|---|
| `src/race.c` | reads the race screen: lanes, horses, finishes, buttons |
| `src/mp.c` | the race: this player's horses, synced start, results, travel, the Paddock entry; the frame and the `mp` commands |
| `src/proto.c` | the packets (`src/proto.h`, with `PROTO_VERSION`): packing the session, checking what comes off the network |
| `src/session.c` | hosting, joining, the relay, the roster, clock pings, receiving, animals on their way (parcels) |
| `src/trade.c` | trades: offers, the handshake, the trade box, loans (`loans.dat`), the trade history (`trades.txt`) |
| `src/records.c` | the record book (`records.txt`), stakes and odds, how the pool is split |
| `src/panel.c` | the panel and its tabs, the race and line-up view, the race board, chat, notices, typing, which box a click or key goes to |
| `src/view.c` | draws the shared race, and the UI toolkit (boxes, buttons, labels, text cut to fit, clipping, tooltips) |
| `src/font.c` | the game's UI font: draws the mod's text and reads the game's name labels |
| `src/map.c` | the other players' trucks on the map |
| `src/cargo.c` | what is inside the truck: the trailer's animals and the tools, packing and rebuilding animals; the game's places (where you are, going in) |
| `src/genes.c` | horse genes: reads the game's `genes.xml` at run time (never shipped) and works out what a horse's genes make of it, as the game does |
| `src/net.c` | UDP sockets (BSD or Winsock), and the relay client |
| `src/plat.c` | what the mod needs from macOS or Windows: clock, files, reading memory |
| `src/sound.c` | the chimes (made up as the mod plays them), and muting the game's sound |
| `tools/backup_save.sh` | keeps the last five saves of a copy (`launch.sh` runs it) |
| `tools/win/` | Windows: the launcher (`hmp_launch.c`), `SDL3.def`, the .bat, the CI test |
| `tools/relay/relay.c` | the relay server: rooms with codes, passes packets on |
| `tests/` | unit tests and fuzzing of the pure logic (`make test`) |

`src/scan.c` is a memory scanner that runs inside the game. It snapshots the game's
memory and narrows candidates with filters (unchanged, increased, delta…) while the
truck is driven with injected keys.

## What we know about the game (build 27098912)

- Renders at 60 fps with Metal. The world is pixel art at a 320×180 view, scaled to
  the window (4.5× in a 1440×810 window). Everything is drawn with
  `SDL_RenderGeometryRaw`: map tiles are 32 px (a 256×512 atlas), and objects, UI
  and the custom cursor come from a 512×512 sheet.
- Map tiles and buildings are only drawn while on screen.
- **The map's memory** (`src/worldmap.c` checks the instructions that use each of these
  first): the game object's +0x268 points to the tile grid (+0x270 width 400, +0x274
  height 225, in 32 px tiles), 0x28 bytes a tile with its kind at +0 and its sprite at +8.
  Its +0xa8 is a list of the things on the map: +8 their kind (0 a wild animal, 1 the
  truck, 2 a building, whose +0xc is the place's index), +0x28 their x, y. A wild
  animal's +0x80 points to its Animal, the same kind of object as a trailer's, genes
  and all (about 330 of them roam the island: mostly horses, then giraffes, alligators
  and moose).
- **The map's zoom** is a float at the game object's +0x104: each update sets it from a
  table by view (1 on the ground, 0.5 from the balloon), and the map's drawing
  (Crispr+0x44d24) works out the camera from it (truck − (160, 90) / zoom), as do clicks.
  Writing it as the map is drawn (when it clears the screen) gives a wider view.
  The update must find its own zoom back (the balloon goes up or down only when the zoom
  is exactly the table's), and it reads the mouse as mouse / zoom + the camera of the last
  drawing (+0xfc). The mouse comes from the events as window px (`Crispr+0x11fbf4` x,
  `+0x11fc14` y, ints), which each frame (+0x14c68) become the game's 320 × 180 units at
  `+0x11fc34` / `+0x11fc54`: px × (2 × border + 320) / window width − border (the border
  at `+0x11f2fc` / `+0x11f300`, the window's size at `+0x11805c` / `+0x118060`). So the
  wider view scales the window px after the events and puts them back for the drawing.
- **The map on Windows** (Horsey.exe, the same build): the game object has 16 more bytes
  before these fields: tiles at +0x278 (+0x280 width, +0x284 height), things at +0xb8,
  zoom at +0x114, camera at +0x10c; a tile and a thing are laid out as on the Mac, a wild
  animal's class is `Horsey+0x351410`, its kind string at the Animal's +0x188. The map's
  drawing is +0x14ec90 (its screen clear +0x7eb80 calls SDL_RenderClear); the frame's
  mouse conversion is +0xaa100: window px at `+0x45a0f8` / `+0x45a118`, the game's units
  at `+0x45a0b8` / `+0x45a0d8`, the border at `+0x45a1a8` / `+0x45a1ac`, the window's
  size at `+0x428068` / `+0x42806c`.
- The player drives a truck with a horse trailer. The arrow keys and WASD steer it at
  1 world pixel per frame, and the camera stays centred on it.
- **Truck position:** `Crispr+0x1202e8` holds a pointer to the main game object. At
  +0x2f8 that object points to the truck, and the truck has x at +0x28, y at +0x2c and
  size (26, 12) at +0x30. In mod notation that is `Crispr+1202e8,2f8,28` and `…,2c`.
  This was confirmed across restarts, with new memory addresses each time.
- The camera's left and right edges are at `Crispr+0x119908` / `+0x11990c`, and the
  view is 320 world px wide. The camera's top-left corner is also at game+0xfc / +0x100
  (`Crispr+1202e8,fc`), which `src/map.c` uses.
- The truck is drawn by one function, called (a virtual call) from 0x450c8: two
  draws from the 512×512 sheet, its body (with the trailer) and its wheels, each a
  quad. Facing left, the same quads are flipped by their vertices. The truck's
  position is the centre of the body.
- Saves go through `SDL_GetPrefPath` (`save1.dat`, `settings.xml`). The game writes
  its save when it quits.

- **Money:** the player's money is an int32 at `Crispr+1202e8,314`. Writing it changes
  the money the game shows and saves.
- **Items:** six item slots start at `Crispr+1202e8,328`, 8 bytes each: an int32 count, then
  flag bytes (the HUD shows the count when bit 0 of the byte at +4 is set). Slot 1 is the
  lasso, so `poke Crispr+1202e8,330 i32 5` gives 5 lassos (the HUD and save follow).
- **The race screen** is a 320×180 view. Races have 4, 5 or 6 lanes between world
  y 32 and 152, with the start line at track x 192 and the finish post at 592.
  The pieces are drawn from these places (return addresses, offsets from the
  game's Mach-O header; `src/race.c` checks each follows a `BL` instruction and
  turns racing off on any other build):

  | Offset | Draws |
  |---|---|
  | 0x8310 / 0x8428 / 0x84ec | lane lines / start line / finish post |
  | 0x8738 | the loop over the horses, top lane first |
  | 0x3240c, 0x32450 | a horse's body; the horse object is at the body function's frame pointer − 8 |
  | 0x31e78 / 0x321a0 / 0x321fc | its coat squares (spotted horses) / saddle cloth / lane digit |
  | 0x9288 | *Win?* buttons (blue once chosen); with your own horse entered, one blue *Win* flag on its lane |
  | 0x95a8 | *1st*, *2nd*, *3rd* by the post as horses finish (later places get no label) |
  | 0x9b98 | the bet ticket: below the screen until a bet is chosen |
  | 0x9e0c | *Prize $500* box: only in a race with your own horse; slides to the bottom when it starts |
  | 0x9ff0 | the betting booth: only before a race |
  | 0xa570 | *Race!*: drawn 1000 units to the right while hidden (the same code draws the money box and the *Paddock* sign) |
  | 0x55c14 | the mouse cursor |

- **Your own horse:** in the Paddock (left of the race track) you drag a caught
  horse into the corral and pay the $25 entry fee. Its race has no betting booth
  and no ticket: one blue *Win* flag marks your horse's lane, a *Prize $500* box
  slides to the bottom when the race starts, and *Race!* shows straight away.
  After the race the game goes back to the booth with your horse no longer
  entered.
- **The Paddock** is its own scene: its corral fence is drawn from Crispr+0x234bc,
  and its horses by the same code as the old track's (0x603f4). The corral is world
  x 16 to 116, y 32 to 104; the *Track* sign is at about (282, 49), and the race
  screen's *Paddock* sign at (35, 165). A horse is picked up by pressing on it and
  holding (about a second) before moving: a quick press-and-move does nothing, a
  click opens its name tag.
- **The tool bar** is rebuilt from the item slots by Crispr+0x3ecc0 (a leaf function,
  the game object in x0); the game calls it from nine places, and on a change of
  scene. The mod calls it after changing tools.
- **Quitting:** the game saves, shuts Steam and SDL down (`SDL_Quit`) and returns
  from `main`; C++ then tears down its globals, and one of them (a list, 0x92a88)
  sometimes crashes there. macOS then asks at the next start whether to reopen the
  windows, which holds the game at its first frame. The mod ends the process right
  after `SDL_Quit` (the game has saved by then), and `launch.sh` passes
  `-ApplePersistenceIgnoreState YES`.
- **A horse** is a game object (the horse code keeps it at its frame pointer − 8).
  At +0x180 is its kind ("Horse"), not the name its player gave it, followed by
  bytes of 1 to 3 that differ between horses (genes, likely; `genes.xml` in the
  game's Resources lists them). Its age in days (one per sleep) is at +0x1ec and
  the age it is too old to race at, +0x1f0. The byte at +0x1f5 is set when it wakes
  up (hungry until it eats hay) and the one at +0x1f6 when it has raced (tired
  until it sleeps, and only a tired horse can sleep). Floats at +0x24c / +0x250
  (a maximum and a current value, perhaps energy) are not used yet.
- **The game's UI font** is `capy_bold.png` with `capy_bold.crf` in Resources: a
  12-byte header (byte 4: glyph count), then 8 bytes a glyph (char low byte, x, y,
  w, h, char high byte, y offset from the baseline, advance), then kerning triples.
  Lowercase letters are small capitals. Name labels (old track: 0x12218) are drawn
  one letter at a time from it, so a glyph's place in the texture gives its letter:
  that is how the mod reads horse names.
- **The Old Abandoned Track** is drawn by its own code (table below): no lane
  lines, no bookie. Drag a horse from the trailer onto the outline (the game picks
  it up only after the cursor has rested on it), click *Race!*; *Restart* (bottom
  left) appears about 4 s after the click and sends the horses back to the trailer.
  The sign by the post sets 4 to 8 furlongs. Several horses can race: the game
  leaves each where it is dropped (no slots; dropped on a taken spot, it stands on
  top of the other), so the mod drops each next one a row below the lowest (a horse
  dropped at world y stands on about y + 34). All the name labels are drawn first,
  left of the start, then the horses; a horse's hooves are 15.7 world units below
  the bottom of its label, which is how the mod pairs them. The game shows *1st*
  by the post here too. For one frame after *Restart* the finished race is drawn
  again.

  | Offset | Draws (old track) |
  |---|---|
  | 0x11fc8 / 0x1203c | start line / finish post |
  | 0x603f4 | the horses on the track, and one in the trailer |
  | 0x604dc | other horses in the trailer |
  | 0x12218 | a horse's name, only while it is on the track |
  | 0x12388 (+ 0x5b69c) | its buttons: *Race!*, *Restart*, *MAP* (0x5b69c: a button's body) |
  | 0x45488 | (the map's ground tiles: the player is on the map) |

- **Truck positions** beside the race track (3190, 3718) and the old track (4246,
  4038); the entrance is then at world (153, 71) and (162, 64) on screen.
- A race of the game's horses needs a *Win?* bet before *Race!* shows. When the game unlocks a new bet
  type (*Place* around race 14) the bookie gives a tip first, and *Race!* stays
  hidden until it is clicked through. A finished race waits for a click on the
  ticket, but sometimes goes back to the booth by itself.
- A horse finishes when its nose is about 0.7 world units short of the post. The
  game labels only 1st to 3rd, so the mod times later horses itself; in tests that
  matched the game's own finish to within 2 frames.

- **The trailer** is a location object of its own (`Crispr+0x11f2c8`, class `Trailer`),
  like the tracks: the animals in it are a `vector<Animal*>` at +0x120. Every kind of
  animal is one 0x480-byte object (its kind's name at +0x180, its record at +0x1e8, age
  at +0x1ec, the age it dies at +0x1f0). The game saves and loads one through a save
  stream at `Crispr+0x11f2d0`, which the mod points at its own buffer to pack or
  rebuild an animal. Names live in a register of 0x78-byte records
  (`Crispr+0x126658`). The tools are six slots at game+0x328 (`{count, unlimited,
  owned}`): the hand, lasso, shovel, gun, fence, balloon. `src/cargo.c` has the
  details and the functions it calls.

The offsets above belong to this exact game build. A game update will likely move
them, so a later milestone will find them by matching code patterns instead.

## Milestones

0. **Feasibility** (done): injection, per-frame hook, overlay, screenshots, input,
   save isolation, player position.
1. **Live races** (working, see above): synced start, the shared race on every
   screen, finish order from each game's own race, betting for anyone, each
   racer's own horse found by itself.
2. **Presence** (working): the other players' trucks on your map, with what each is
   doing (`src/map.c`, from the earlier start in `parked/truck_presence.c`).
3. **Trading** (working): cash, tools and anything riding in the trailer, both
   players accepting (`src/cargo.c`, `src/trade.c`); loans.
3½. **Playing together** (working): room codes through the relay, joining from the
   panel, chat, the record book and odds, the Paddock entry, the double-click launcher.
4. Optional: ranch visits.

## License

The mod's own code is under the MIT License (see `LICENSE`). It covers only this
repository: Horsey Game itself, its binary and its art belong to its makers and
are not included or licensed here. You need your own copy of the game.
