# Alice: Madness Returns — ReDecked

*Your favorite game modified to be a smooth experience for Steam Decks, with quality of life improvements that are meant to enhance the original artistic vision of the game.*

A Steam Deck edition of [MadnessPatch](https://github.com/Wemino/MadnessPatch) for the Steam version of
*Alice: Madness Returns*, with an extra layer of Deck-focused features (AliceMod).

## Install on a Steam Deck (easy steps)

You only do this once. It takes about 5 minutes.

1. **Play Alice once.** In Steam, start *Alice: Madness Returns*, wait for the title screen, then quit the game.
2. **Go to Desktop Mode.** Press the **STEAM** button, choose **Power**, then **Switch to Desktop**.
3. **Download ReDecked.** Open the web browser, go to this page's **[Releases](../../releases)**, and click
   **ReDecked.zip**. It goes into your **Downloads** folder.
4. **Unzip it.** Open **Dolphin** (the blue folder icon on the bottom bar), click **Downloads**, then right-click
   **ReDecked.zip** and choose **Extract → Extract archive here**.
5. **Run the installer.** Open the new **ReDecked** folder and double-click **Install ReDecked**.
   If a box asks whether you trust it, click **Continue** (or **Execute**).
6. **Wait.** A window shows the progress. When it says **Done!**, close it.
7. **Go back and play.** Double-click **Return to Gaming Mode** on the desktop and start Alice as usual.

In the game, press **L3 + R3** (click both sticks) to open the ReDecked settings.

**To remove it:** in Desktop Mode, open the ReDecked folder again and double-click **Uninstall ReDecked**.
Your game goes back to how it was.

## Docked or handheld, it just works

Dock your Steam Deck and play on the TV, and ReDecked adapts the game like a console would. Every time the game
starts it picks up the screen you're playing on and matches that screen's resolution and refresh rate:
sharp and smooth on the Deck's own display, and filling the TV properly when docked. You never have to open a
graphics menu or change settings when you switch between the two.

This isn't something the original game or MadnessPatch does. It's a quality-of-life addition made for ReDecked.
You can turn it off in the settings (**Display → Match the display**) if you'd rather set things yourself.

## Everything ReDecked adds

These come on top of everything [MadnessPatch](README-MadnessPatch.md) already does.

**Steam Deck look**
- Steam Deck button prompts by default: L1/R1/L2/R2 instead of LB/RB/LT/RT, plus the Deck's View and Menu buttons.
- A Steam Deck drawing on the Controls page instead of the Xbox 360 controller.
- Prompt choice in the settings: Auto, Xbox 360, PlayStation 3 or Steam Deck, switched at once in game (the
  Controls page drawing changes the next time that page opens).
- The look-at hint says L2 with PlayStation and Steam Deck prompts (the PS3 version said L1).
- The ReDecked nameplate on the title screen, under the game's logo.

**Settings menu (L3 + R3, or F1 on a keyboard)**
- An in-game settings overlay in the game's own style, which works with the controller.
- Display: field of view, the game's own FOV in cutscenes, button prompts, match the screen's resolution and refresh
  rate, output resolution, 3D render scale, NVIDIA PhysX effects level, and bloom strength.
- Achievements: an achievements list, wipe achievements, popup style, popup position, unlock sound, unlock vibration, and
  a test popup.
- Vibration: menu ratchet ticks, Hysteria rumble and death rumble.
- Speed: hold B to fast-forward, and the fast-forward speed.
- Startup: skip intros with a press, fast title screen, intro movie brightness and colour, and the inverted Cheshire Cat.

**Starting the game**
- Each intro logo can be skipped with one press (every logo still shows briefly).
- The title screen's animation plays fast, so Press START works almost at once.
- Brighter, more colourful intro logo movies.
- The Cheshire Cat in the EA intro has inverted colours, and the background stays black.
- No white flash while the game window opens: it stays black until the first picture.
- Faster start-up: the game no longer looks for thousands of language files that don't exist.
- About 4 seconds less before the game even starts: Steam no longer re-runs the game's one-time install check
  (DirectX and language settings) on every launch. Uninstalling, or Steam's **Verify integrity**, brings it back.

**Achievements**
- Achievement popups in different styles: Steam, Xbox 360, Xbox One / Series, PS3, PS4, PS5, or Alice.
- Real gamerscore values and PlayStation trophy grades in the popups and the achievements list.
- Unlock sound and vibration (full or a light tap).

**Rumble**
- Ratchet "ticks" while moving through the pause menu.
- A big rumble when Alice goes into Hysteria.
- A heavy rumble when Alice dies.

**Smoother play**
- Full-resolution textures all the time without running out of memory (the game is 32-bit; texture memory is budgeted).
- Shorter freezes on loading screens and fewer hitches in game (better video-memory settings for Proton/DXVK).
- No one-second freeze after pressing Start in the menu (an old profiler tool left on in the game is switched off).
- Loading movies keep playing smoothly while the game loads.
- Achievement pictures are prepared in the background, so the menu doesn't stutter.
- Resolution and frame cap follow your screen, the Deck's or a TV's (see "Docked or handheld" above).

**Fast-forward**
- Hold B for 2 seconds to speed up any scene, including long talks you can't skip. Let go to return to normal.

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
