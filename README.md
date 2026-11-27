# Alice: Madness Returns — ReDecked

A Steam Deck edition of [MadnessPatch](https://github.com/Wemino/MadnessPatch) for the Steam version of
*Alice: Madness Returns*, with an extra layer of Deck-focused features (AliceMod).

## Features

- **Steam Deck button prompts** (default): the Xbox prompts redrawn with Deck shoulder labels and View/Menu glyphs, and a
  Steam Deck drawing on the Controls page. Built on your Deck from your own copy of the game.
- **PC Settings overlay**: press **L3 + R3** (or **F1**) in game.
- **Fast title screen**: the title animation plays quickly, so "Press START" works almost at once.
- **Skippable intro logos**: one press per logo, and each still shows briefly.
- **Punchier intro movies**: brighter, more vivid logos, and an inverted Cheshire Cat in the EA intro (adjustable).
- **Hold B to fast-forward** any scene.
- **Field of view and bloom** settings, plus the game's own FOV in cutscenes.
- **Achievement popups**: several styles (Steam, Xbox 360, Xbox One/Series, PS3/PS4/PS5, Alice) and an achievements list.
- **Rumble**: on unlocks, Hysteria and deaths, and menu ratchet ticks.
- **Performance and loading fixes**: shorter loading-screen freezes, fewer in-game hitches, resolution and frame cap
  matched to the screen.
- **The ReDecked nameplate** on the title screen.

## Install (Steam Deck / Linux, Proton)

1. Install *Alice: Madness Returns* from Steam and start it once, then quit.
2. Download `ReDecked.zip` from the [Releases](../../releases) page and extract it anywhere.
3. In Desktop Mode, run **Install ReDecked** (or `./install.sh` in a terminal).

The installer finds the game in any Steam library, including the SD card. It then:
- backs up everything it replaces to `Binaries/Win32/ReDecked-backup-<date>/`;
- builds the button prompts from your game files;
- tells Proton to load the mod. No launch options are needed.

To remove everything, run `./uninstall.sh`.

> No game files are included. The button prompts, the wordmark and the Steam achievement sound are made on your Deck from
> your own game and Steam install.

## Building

Linux, with clang-cl + lld-link and the Windows SDK/CRT from [xwin](https://github.com/Jake-Shadle/xwin):

```
./build-linux.sh /path/to/tools     # the folder holding LLVM-*/ and winsdk/
```

The Windows build uses `MadnessPatch/MadnessPatch.sln` (Visual Studio), as in MadnessPatch.

## Credits and licences

- **MadnessPatch** by [Wemino](https://github.com/Wemino/MadnessPatch), GPL-2.0. ReDecked is a fork and keeps the
  same licence (see `LICENSE`). MadnessPatch's original readme is in `README-MadnessPatch.md`.
- The Controls-page Steam Deck drawing is measured from Valve's
  [Steam Deck CAD files](https://gitlab.steamos.cloud/SteamHardware/SteamDeck) (CC BY-NC-SA 4.0).
- Achievement popups use [Open Sans](https://fonts.google.com/specimen/Open+Sans) (Apache-2.0, licence included).
- The ReDecked nameplate artwork is AI-generated, made for this project by its author.
- *Alice: Madness Returns* © 2011 Spicy Horse International / Electronic Arts. This is an unofficial fan project, not
  affiliated with them.
