# Majora ReMasked

**Tailored for High Res 60/120 FPS with Player Model Mods in Majora’s Mask 3D.**

Supports **Android, iPhone, iPad, Apple TV, macOS, Windows, and Linux** *(including experimental Windows ARM64 and Linux ARM64 builds)*. iOS, iPadOS, and tvOS downloads are unsigned IPAs (17+).

Majora ReMasked builds on [tgacquin’s DekUI](https://github.com/tgacquin/mm3d-dekui), the [Azahar emulator](https://github.com/azahar-emu/azahar), [azahar-rf](https://github.com/rfandango/azahar-rf), and [Project Restoration](https://restoration.zora.re/). It runs MM3D through an adapted 3DS emulator; it is not a game recompilation or a native rewrite of the game.

[Downloads](https://github.com/OTPR26/ReMasked/releases) · [Android setup](docs/android/SETUP.md) · [Build instructions](docs/android/BUILD.md)

![Majora ReMasked masks](src/android/app/src/main/res/drawable-nodpi/dekui_launcher_masks.png)

## What’s new in [0.5.1](https://github.com/OTPR26/ReMasked/releases/tag/v0.5.1)

- **Gameplay:** Freeze the three-day clock inside temples and their boss rooms, choose Normal, 2×, or Instant dialogue, and enable Roll dash, Swim burst, or Climb hop.
- **Archery:** While aiming, tap ZL or ZR to cycle between the arrow types you own.
- **Apple TV:** Switching tabs keeps only the current tab highlighted. If saves conflict at startup, choose **Use iCloud saves** or **Use Apple TV saves** under **Save conflict**. The choice applies to all slots for that conflict.

## Settings, Save Editor, and Progress Tracker

Open **Settings** from the launcher or while playing. Use L/R on a controller to change tabs. Select a category on the left to see its options on the right.

- **Editor** lets you change inventory, masks, equipment, and dungeon progress. Live edits apply immediately. Save in-game to keep them. On desktop, you can also edit a file from the launcher and confirm before overwriting it. Back up your save first, since changing quest items can affect story events.
- **Progress** shows completion counts and item icons. Turn on **Show only missing** to narrow the checklist.
- **Accessibility** includes high-contrast Settings and options to silence low-health beeps and Tatl reminders.

## Features

- **Single-screen presentation:** Single-screen gear, masks, items, maps, file select, and Bombers’ Notebook inherited from DekUI, with a full-screen launcher and in-game Settings menu for touch, mouse, and controllers.
- **High frame rates:** 30 FPS (original) and 60 FPS modes, plus an **experimental 120 FPS** mode (USA Rev 1) on **Android, macOS, Windows, and Linux**. On **iPhone, iPad, and Apple TV**, an optional 60 FPS timing patch is available for USA Rev 1 (120 FPS is not included on iOS/tvOS due to platform JIT limits; Apple TV defaults to 720p and 30 FPS).
- **Performance & Vulkan updates:** Updated RF Vulkan renderer on Android, and custom Vulkan GPU driver selection on supported Adreno devices.
- **Controls & gyro:** Remappable controller bindings, automatic desktop controller hot-swap, touch overlay controls, remappable R3 Pictograph control, and **controller gyro aiming** across desktop and mobile.
- **Display & multi-screen:** Aspect-ratio options (**4:3, 16:9, 21:9, Stretch to fill**), Android dual-screen mode and external display casting, iPhone/iPad AirPlay full-game and top-screen modes, and iCloud Drive save sync between compatible Apple installs.
- **Customizable HUD:** Glass ABXY and shoulder-bumper HUD styling, form-aware D-pad Right instrument icons with Tatl call indicators, `ZR`/`ZL` switching between Map and Bombers’ Notebook, customizable positions/scale/spacing, and custom texture pack support (including Henriko’s 4K Texture Pack).
- **ROM & language support:** Decrypted **USA Rev 1 / v1.1** (English, French, Spanish) and **experimental EUR Rev 1** ROM support, separate Field of View and Camera Distance sliders, adjustable movement speeds, and optional controller-neutral item prompts.
- **Player model mods:**
  - **PAK model imports** through **Settings → Mods**.
  - **Adult Link** & **Dark Link** generated on-device from your own OoT3D ROM (with adult voices, green/blue/red tunics, optional Master Sword, and OoT3D texture pack matching).
  - **Twilight Princess Link** generated from your own GameCube Twilight Princess ROM (ISO, GCM, or RVZ) with action voices, optional TP Master Sword and sheath, and subfolder texture matching.

## Get started

1. Download the package for your platform from [Releases](https://github.com/OTPR26/ReMasked/releases). *(Sign the unsigned IPA before installing on iPhone, iPad, or Apple TV.)*
2. Select your own **decrypted Majora’s Mask 3D USA Rev 1 / v1.1** (or experimental **EUR Rev 1**) ROM during setup. Make sure partition 0 is fully decrypted (for example, decrypted on a 3DS with GodMode9 or a desktop decryptor with 7.x keys).
3. Open **Settings** to configure graphics, frame rate, custom textures, controller bindings, gyro, and HUD options.
4. For **PAK**, **Adult Link**, **Dark Link**, or **Twilight Princess Link** mods, open **Settings → Mods** before starting gameplay.

No game ROM, imported player model, imported voices, save file, or personal texture pack is supplied with the release. Generated assets stay on your device. Changing player model, tunic, sword, or voice selection requires restarting gameplay. See [setup](docs/android/SETUP.md) for details.

## Building 0.5.1 from source

Use the [0.5.1 release downloads](https://github.com/OTPR26/ReMasked/releases/tag/v0.5.1) for source archives with pinned dependencies. The default branch hosts the project overview and is not the source for every download.

- [Android source revision](https://github.com/OTPR26/ReMasked/tree/1f9b215142de5ae221968ff96d51b40e15ff7954)
- [Desktop, iOS, and tvOS source revision](https://github.com/OTPR26/ReMasked/tree/2c624099f737555d55b1b8f14f87b2ac8052ab31)

## Credits and license

- **tgacquin / DekUI:** single-screen MM3D design, game presentation, and the original fork.
- **Azahar and Citra contributors:** emulator foundations.
- **rfandango / azahar-rf:** Vulkan renderer improvements and high-refresh timing patches.
- **leoetlino / Project Restoration contributors:** Restoration patches and features.
- Additional libraries and contributors retain their original notices throughout the source tree.

This project retains its upstream GPL licensing; see [license.txt](license.txt) and the notices in individual files and dependencies. Majora ReMasked is an unofficial fan project and is not affiliated with Nintendo. The Deku flower branding and mask startup artwork are included with this fork; inherited emulator credits remain in place.

For the upstream DekUI feature and development notes, see [the preserved upstream README](docs/UPSTREAM-DEKUI.md).
