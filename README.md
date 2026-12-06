# Horsey MP

A multiplayer mod for Horsey Game: friends race their horses against each other
live, and anyone can watch and bet game money without racing. Each player keeps their
own game, ranch and save.

Status: **live horse races work.** Tested on one Mac with three copies (two racers
and a spectator) over many races: synced start, the shared race on every screen,
finish times, results and the betting pool, with a player's own horse (found by
itself) racing against a test copy's, and three players racing three horses each at
the Old Abandoned Track (8 at a time). Players in a session also see each other's
trucks on the map, with what each is doing, and can trade money, tools and any
animal riding in their trailer (tested both ways between two copies). Not yet tested
between two Macs.

## Ground rules

- The Steam install is never modified. The mod runs in a private copy
  (`build/HorseyMP-dev.app`) made from your own installed game.
- Your real save is never touched. Each running copy gets its own save folder under
  `build/run/NAME/save/`, seeded with a copy of your save on first launch.
- `build/` contains the game's own files. Keep it on your machine and never share it.
  Only `src/`, `tools/`, `parked/`, `build.sh` and this README are the mod (and
  `.gitignore` keeps `build/` out of the repository).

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

Drive a running copy from a terminal (each command waits until the game has run it):

```bash
tools/cmd.sh p1 "key right 30; wait 30; shot after"   # screenshot in build/run/p1/shots/
tools/cmd.sh p1 "watch Crispr+1202e8,2f8,28 f32 truck_x"
tools/cmd.sh p1 quit
```

The full command list is at the top of `src/hook.c` and `src/scan.c`.

## Race with friends

Everyone runs their own copy of the game with the mod. One player hosts and the
others join by address. Each player sets their name:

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
the host also forwards UDP 47800 on their router. `HMP_BIND=127.0.0.1` keeps a test
session on one Mac.

In the game, **Tab** shows or hides the multiplayer panel (or its *Hide* button; the
small *MP* tag left when it is hidden brings it back). The panel is written in the
game's own font and is laid out top to bottom:

- **What now**: one line saying what to do or wait for (*Pick a track below*,
  *Putting your horses out (2 of 3)*, *Ready! Waiting for Rider to start the race*),
  with a hint under it. With the panel hidden, the *MP* tag shows the same line.
- **I want to: Race / Watch**, then *Horses: 1 2 3 4* at the old track and *Go to:
  Old track / Race track* on the map.
- **See the line-up**: a view of every racer's horses on their start lines, live,
  as they are put out (all players see each other's). Click a horse (or its row in
  the panel) to inspect it: a card with the horse drawn large, its name, owner and
  lane, its age (and the age it is too old to race at), its record this session
  (races, wins, best time), where it is now, and *Back it*. *Back to my game* (or
  Escape) closes the line-up. The card also works during a race, smaller, at the
  bottom right.
- **Line-up / Race**: every horse with its colour, name, owner, state (ready,
  coming out of the trailer, lane, place), the money on it and a *Back* button.
  Racers with no horse out yet, and who is watching, are listed under it.
- **My bet**: - / + (5 at a time), +25, All. *Back* on a horse sets $5 if no amount
  is chosen yet.
- The host's **Start race** (with how many racers and horses are ready) and *End
  race*.
- **Options**: *Keep horses: fed / rested / young* and a test lane (racing one of the
  game's own horses).

**On the map** you see the other players' trucks where they are, facing the way
they drive, with a label: their name, and *driving*, *stopped*, *at the Old track,
3 horses out*, *putting horses out*, *at the race track*, *racing in race 4*, a bet
they have on the race, or *off the map*. A truck whose player has left the map stays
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
  kind and age.

You see the other side's offer live, animals with their kind and age. When you both
press *Accept* on the same two offers the trade happens; any change to either offer
takes both *Accept*s back. Money and tools change at once. Each animal you give is
packed by the game's own save code, leaves your trailer, and is rebuilt in the other
player's trailer by the game's own load code, with its name, genes, age and results
(not its parents, who stay in the giver's game). If their game does not confirm it
within a minute (they left, say), it comes back into your trailer. Animals standing
out at a track are not in the trailer: drive off (they climb back in) to trade them.

How racing works:

- **Racers** enter their own horse in the game as usual: catch one, drive to the
  Paddock beside the race track, drag it into the corral (the game's $25 entry
  fee) and go to the Track. The mod finds your horse's lane by itself (the game
  marks it with a blue *Win* flag), counts you as a racer unless you chose
  *Watch*, and shows you as *ready*.
- **Or race at the Old Abandoned Track** (the game's practice track): on the map,
  open the panel and press *Go to: Old track*. The mod moves your truck, with the
  horses in its trailer, to the track and drives in. There the mod puts your horses
  on the start line itself (no entry fee, no dragging), one below the other, and
  again after every race. *Horses to race: 1 2 3 4* in the panel says how many
  (or `HMP_HORSES=3` at launch, `mp horses 3`); horses you drag out yourself race
  too. Each horse on the start line gets its own lane in the shared race. Racers at
  the two tracks race each other. *Go to: Race track* takes you to the main track
  the same way.
- Without a horse of your own you can still race one of the game's horses: in the
  panel choose *Race*, then *Options*, *Test: race lane* (or set `HMP_RACE=3` before
  launching).
- **Spectators** choose *Watch*. Anyone can bet: press *Back* next to a horse.
- Horses go by the names their players gave them, read off the game's own name
  labels (a horse whose name is not known yet shows as *Rider #2*).
- The **host** presses *Start race*. Up to 8 horses go in: every ready racer's first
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
  the whole pool. If no horse finished, the horse that got furthest wins.
- **Back to my game** (top right of the race screen, or Escape) leaves the race or
  its results for your own game, at any time; *Watch the race* / *See the results* in
  the panel goes back to it.
- After the results the mod clicks your race on, so your game goes back to the
  betting booth (at the old track: *Restart*, and your horses go out again). Your horse is then no longer entered: enter it again in the
  Paddock for the next race. If your horse wins in your own game, the game pays
  its own prize as usual.

**Horse care** (optional, for anyone, also without multiplayer): in the panel,
*Keep horses: fed / rested / young*. While a switch is on, the mod keeps every horse
the game draws (on the ranch, in the Paddock, at a track) from being hungry, tired or
too old to race, so it can race again straight away. The game only lets a tired
horse sleep, and sleeping is what moves its days on: turn *rested* off for a night.
Without the panel: `HMP_CARE=all` (or `food,rest,age`) at launch, or the command
`care all|none|food,rest,age`.

The same actions as commands (`tools/cmd.sh` or `HMP_SCRIPT`): `mp host [PORT]`,
`mp join HOST:PORT`, `mp name NAME`, `mp race` (my own horse), `mp race LANE` (the
game's horse in that lane), `mp horses N` (old track: horses to put out), `mp watch`,
`mp bet NAME AMOUNT` (or `NAME#2` for a racer's second horse), `mp bet none`, `mp start`,
`mp end`, `mp go track|old`, `mp panel 0|1`, `mp lineup 0|1`, `mp view 0|1` (the race view on or off), `mp pick N` (inspect
horse N on screen, 0 none), `mp options 0|1`. Trading: `mp trade NAME` (ask),
`mp trade none`, `mp yes`, `mp no`, `mp offer CASH LASSOS`, `mp item I N` (offer N of
tool I: 0 lasso, 1 shovel, 2 gun shots, 3 fence, 4 balloon), `mp give N` (offer, or not,
animal N of your trailer), `mp accept`, `mp cargo` (log what is in your truck). Tests:
`mp clone N` makes a copy of animal N in your own trailer through the same pack and
rebuild a trade uses; `mp drop N` takes it out; `mp deaf 1` ignores animals sent to you.

**Test on one Mac:** `tools/race_test.sh` starts three copies (Alice hosts and
races, Bob races, Carol watches and bets on Bob, Alice bets on herself), runs one
race and leaves screenshots in `build/run/r1..r3/shots/`. `tools/race_test.sh again`
runs another race, `tools/race_test.sh quit` closes them. The copies' saves are
seeded from the copy `build/run/dev` (`SEED=dev`), which is parked beside the race
track; use `SEED=NAME` for another copy parked there.

### Limits

- At the main track each racer enters their horse in the Paddock by hand before
  every race (the mod's drag does not work there yet; at the old track it does).
- *Go to* places the truck at positions measured in one save: the tracks are at
  the same place on every map as far as we know, but this is not yet checked.
- When racing one of the game's horses, the *Win?* bet the mod makes on that lane
  is paid or lost in your game as usual.
- Each racer sends 1 to 2 KB per pose, 30 times a second, and the host passes every
  pose on to every other player. Over the internet a pose travels as two IP fragments.
- At most 8 players and 8 horses per race (a racer can race up to 4, at the old
  track). The shared race's cloth numbers go up to 5 (the game's font has no
  higher ones); horses in lanes 6 to 8 keep their own number.
- Racing several horses sends a pose for each.
- Trading moves animals in the trailer only. A traded animal's old game object is
  kept, unused (a few hundred bytes), in case anything in the game still points at it.
- New tools show in the tool bar after the next change of scene (leaving the map,
  say); they are yours at once.
- If a delivery confirmation is lost for a whole minute while the animal did arrive,
  both games end up with it (the giver gets it back rather than losing it).
- Truck trading works with the arm64 game only, and checks the game build first.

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

| Files | What they do |
|---|---|
| `src/race.c` | reads the race screen: lanes, horses, finishes, buttons |
| `src/mp.c` | session, synced start, results, betting pool, the panel |
| `src/view.c` | draws the shared race and the panel |
| `src/font.c` | the game's UI font: draws the mod's text and reads the game's name labels |
| `src/map.c` | the other players' trucks on the map |
| `src/cargo.c` | what is inside the truck: the trailer's animals and the tools, packing and rebuilding animals |
| `src/net.c` | UDP sockets |

`src/scan.c` is a memory scanner that runs inside the game. It snapshots the game's
memory and narrows candidates with filters (unchanged, increased, delta…) while the
truck is driven with injected keys.

## What we know about the game (build 27098912)

- Renders at 60 fps with Metal. The world is pixel art at a 320×180 view, scaled to
  the window (4.5× in a 1440×810 window). Everything is drawn with
  `SDL_RenderGeometryRaw`: map tiles are 32 px (a 256×512 atlas), and objects, UI
  and the custom cursor come from a 512×512 sheet.
- Map tiles and buildings are only drawn while on screen.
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
   players accepting (`src/cargo.c`, the trade section of `src/mp.c`).
4. Optional: ranch visits.
