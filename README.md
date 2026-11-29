# Alice: Madness Returns — ReDecked

**ReDecked is a fork of [MadnessPatch](https://github.com/Wemino/MadnessPatch) by Wemino.** It exists for one
reason: to make the Steam version of *Alice: Madness Returns* look and play as if it had been made specifically for
the **Steam Deck OLED**.

MadnessPatch does the heavy lifting: it fixes and modernises the PC version, and all of that is still here.
ReDecked takes it as the base and adds a layer built only for the Deck: Deck button prompts, Deck rumble, a
controller-friendly settings menu, and tuning so the game runs smoothly on the Deck's hardware, display and Proton.
If you're not playing on a Steam Deck, the original [MadnessPatch](https://github.com/Wemino/MadnessPatch) is
probably what you want.

## What ReDecked adds, from biggest to smallest

These come on top of everything [MadnessPatch](README-MadnessPatch.md) already does.

1. **Steam Deck button prompts everywhere.** L1/R1/L2/R2 instead of LB/RB/LT/RT, plus the Deck's View and Menu
   buttons, with a Steam Deck drawing on the Controls page instead of the Xbox 360 controller. You can switch to
   Xbox 360 or PlayStation 3 prompts at any time and it changes right away in game.
2. **No running out of memory with full-resolution textures.** The game is 32-bit; ReDecked budgets texture memory
   and watches the game's address space so high-res textures stay on without crashing.
3. **Docked or handheld, it just works.** Every time the game starts it matches the screen you're playing on, its
   resolution and refresh rate, whether that's the Deck's own OLED display or a TV. No graphics menu needed.
   (Turn it off under **Display → Match the display** if you'd rather set it yourself.)
4. **An in-game settings menu made for a controller.** Press **L3 + R3** (or F1 on a keyboard) for an overlay in
   the game's own style: field of view, button prompts, resolution, render scale, PhysX level, bloom, achievements,
   vibration, fast-forward and start-up options.
5. **Smoother play on the Deck.** Shorter freezes on loading screens and fewer hitches (video-memory settings tuned
   for Proton/DXVK), loading movies that keep playing smoothly, and no one-second freeze after pressing Start (an old
   profiler left on in the game is switched off).
6. **Deck rumble.** A big rumble when Alice goes into Hysteria, a heavy one when she dies, and ratchet "ticks"
   while moving through the pause menu.
7. **Achievements that feel rewarding.** Every unlock plays an achievement sound and gives a satisfying rumble, so
   you always feel it when you earn one. Popups come in Steam, Xbox 360, Xbox One / Series, PS3, PS4, PS5 or Alice
   styles, with real gamerscore values, PlayStation trophy grades and an achievements list. You can also wipe your
   achievements and earn them again; the ones tied to your save file's progress are kept.
8. **Hold-to-fast-forward, for the cutscenes you can't skip.** Some scenes and long talks in the game can't be
   skipped at all, so ReDecked adds a way through them: hold B for 2 seconds to speed the scene up, and let go to
   return to normal.
9. **Faster start-up.** Each intro logo can be skipped with one press, the title screen's animation plays fast so
   Press START works almost at once, the game no longer looks for thousands of missing language files, and Steam no
   longer re-runs the game's one-time install check on every launch (about 4 seconds saved).
10. **Small quality-of-life touches.**
    - The game's own field of view can be kept in cutscenes.
    - Brighter, more colourful intro logo movies, and the EA intro's inverted Cheshire Cat on a black background.
    - No white flash while the game window opens.
    - The look-at hint says L2 with PlayStation and Deck prompts (the PS3 version said L1).
    - Achievement pictures are prepared in the background, so the menu doesn't stutter.
    - A "Restart game" option in the settings menu.
    - The ReDecked nameplate on the title screen, under the game's logo.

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
