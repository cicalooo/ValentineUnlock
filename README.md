# ValentineUnlock

An uncapped 120 Hz mode, a 60 FPS mode and adaptive triggers for **Red Dead Redemption 2
v1.32** (the PS4 version) on a PS5, with a settings menu and a stats card inside the game.

![The stats card in RDR2 at 1080p in the 120 Hz mode, showing 117 FPS](docs/stats-card.png)

## Features

- **60 FPS mode** at 60 Hz or 120 Hz, with or without HDR and VRR.
- **120 Hz mode** without the 60 FPS cap: about 100 to 120 FPS at 1080p in testing. It isn't a
  locked 120.
- **Resolutions**: 4K checkerboard, 1080p, or the game's own.
- **Adaptive triggers**: on a DualSense, L2 and R2 feel like the weapon in your hand, for 53
  weapons. Story mode only.
- **Quicksave** in the menu: saves where you are, in the autosave slot.
- **In-game menu** on **R1 + touchpad click**. Settings are saved for the next launch.
- **Stats card**: the time in the game, FPS, 1% low, frame time and graph, CPU, GPU, memory,
  power and fan.
- **No timer**: it waits in the background, so start RDR2 whenever and as often as you like.
- **Launch protection**: if RDR2 closes while starting, the next start uses safer settings.
- **Nothing permanent**: it only patches memory. The game's files are never changed.

## Install

1. Install RDR2 with a **clean 1.32 update**. An update with a 60 FPS patch built in can
   crash the console at launch, and this tool can't prevent that.
2. Remove other RDR2 60 FPS payloads from autoload, and don't run other overlays in the
   system UI (Common FPS, DualSense overlay, nexHEN) next to it.
3. Download `ValentineUnlock.elf` from
   [Releases](https://github.com/cicalooo/ValentineUnlock/releases/latest).
4. Add it to PLDMGR and turn on autoload, or send it to your ELF loader (port 9021).
5. Wait for the "ready" message, then start RDR2. About 30 seconds in, a message says the
   menu is ready.

**Updating:** replace the ELF, then restart the PS5 once. The old version keeps running until then.

## Settings

**R1 + touchpad click** opens and closes the menu; Circle closes it too. Changes are saved at
once and used the next time RDR2 starts. Triggers and Stats turn on and off right away.

| Setting | Values |
|---|---|
| Frame rate | **60 FPS**, 120 Hz, game default (30) |
| Resolution | **4K checkerboard**, 1080p native, game default |
| Triggers | off, **on** |
| Stats | **off**, on |
| Quicksave | press Cross. Not during missions |
| Safe mode | **off**, 60 FPS only, no patches |

The PS5 may not reach 60 everywhere at 4K checkerboard; 1080p helps. If a tool
forces the game itself to 120 Hz, the 60 FPS mode holds frames for two refreshes to stay at 60.

**If RDR2 closes within 45 seconds of starting**, the next start uses 60 FPS only. If that
closes too, the one after it isn't patched. Quitting that early yourself counts as well. Set
Safe mode back to Off in the menu.

**The triggers and Quicksave** start 45 seconds after RDR2 does. If RDR2 closes within the
minute after that twice in a row, or the PS5 goes down, the triggers are turned off.

**Quicksave** asks the game for an autosave, so the next autosave replaces it. It isn't a save
in a slot of its own: keep using the pause menu for those. Close to camp, you load at the camp.

## Tested on

Firmware 12.70 with CUSA03041, on a PS5 set to HDR, 120 Hz and VRR: 60 FPS, the game's own 30,
4K checkerboard, 1080p, 120 Hz at 1080p, the triggers, Quicksave, the menu and the stats card.
120 Hz at 4K checkerboard was only tried briefly. **Not tried on a console yet**: other
firmwares and other title IDs.

1440p and 1620p checkerboard, in 0.2.2, are gone: the game draws them misaligned.

## 120 Hz

The PS5's 120 Hz setting only allows 120 Hz. A game also has to ask for it, and the
PS5 has to agree for that game; RDR2 never asks. With 120 Hz picked, three things happen:

1. While no game runs, SceShellCore (system software) is changed in memory so it agrees
   for RDR2's title IDs. This lasts until the PS5 restarts. Nothing is changed if the
   code isn't found where it belongs, or if you never pick 120 Hz.
2. At launch, RDR2's video calls also ask for a 120 Hz output.
3. 217 places where the game sleeps for 10 ms stop doing that (the public "120fps" patch).

So pick it, close RDR2 and start it again. If the TV or the PS5 says no, you get 60 FPS.
Use 1080p, with VRR on: step 1 also marks RDR2 as supporting it. If the PS5 goes down
during step 1, the setting goes back to 60 FPS by itself.

## Stats

The time in RDR2's world, FPS, 1% low (the slowest hundredth of the last 10 seconds),
average frame time, CPU load and temperature, GPU clock and temperature, the game's memory,
the chip's power, the fan, and the last 6 seconds of frame times. There's no GPU load: the
PS5 doesn't report one to a tool like this. `--` means the firmware didn't give a value.

## Titles

CUSA03041 (US), CUSA08519 (EU) and CUSA08568 (JP). CUSA15698 is recognised, but
the public update lists end at 1.14 for it, so there may be no 1.32 to install.
Any other version gets a message and is left alone.

## Files on the console

`/data/ValentineUnlock/`: `settings.txt` (can be edited; read at each RDR2 start),
`log.txt`, `log.old.txt` (the run before) and `overlay.log` (the menu loading).

**Something wrong?** Open an [issue](https://github.com/cicalooo/ValentineUnlock/issues) with
`log.txt`, `log.old.txt`, your firmware and the title ID.

To try the menu without RDR2, set `menu_in_any_game=1` and start any game. The
game will also react to the buttons, as the input block is only for RDR2.

## Build

Needs [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) (built with v0.43),
clang, lld, LLVM tools and Python 3.

    export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
    make          # build/ValentineUnlock.elf
    make test     # on the PC, no console or game needed

## Tests

`make test` puts the published 1.32 code bytes at their real addresses, patches them with
the same code the console runs, and executes the result: frame rate, every resolution, the
input block, the triggers, Quicksave, the 120 Hz calls and the loop patch. It checks that
nothing is written when the code is different and that a failed write is undone. The
SceShellCore change runs on a small imitation of it. The renderer runs on an imitation of
the system UI, opening and closing both cards, changing scenes and losing the payload.

## Credits

- 60 FPS patch: Jao. "120fps" loop patch: Criminal, Joey85 and Jao.
- Resolution patches and memory access:
  [armanate](https://github.com/armanate/rdr2-60fps-runtime-patcher), after KurohaXR.
- 120 Hz: [nexHEN](https://github.com/ItsJokerZz/nexHEN) (the permission),
  [ps-patch-system](https://github.com/illusionyy/ps-patch-system) (the calls) and
  [ps5-force-120hz](https://github.com/dsancalm/ps5-force-120hz) (finding imports).
- Adaptive triggers: [rdr2-dualsense](https://github.com/OldKrab/rdr2-dualsense) by OldKrab
  (how each weapon feels) and [RDR2-PS5-PORT](https://github.com/theghostonline1/RDR2-PS5-PORT)
  by theghostonline (the 1.32 script functions).
- Quicksave: Halen84's [script research](https://github.com/Halen84/RDR3-Decompiled-Scripts) and
  [cowboy-menu](https://github.com/ricardoofnl/cowboy-menu) by ricardoofnl (how the game asks for
  an autosave, and where 1.32 keeps that).
- Drawing in the system UI:
  [ps5-dualsense-overlay](https://github.com/erickdavestech/ps5-dualsense-overlay), based on
  [Common FPS for PS5](https://github.com/porhe911/Common-FPS-for-PS5) by porhe911.
- Card design and sensors: [FloridaPerf](https://github.com/cicalooo/FloridaPerf), after
  [PrefBar](https://github.com/X1NONs/PrefBar).
- ELF loader and tracing code: John Törnblom's shsrv.

## Licence

[GPL-3.0](LICENSE). `src/import_slots.*` is Apache-2.0. The notices for work by others are in
[NOTICE.md](NOTICE.md).

Not affiliated with Rockstar Games or Sony. No game files are included.
