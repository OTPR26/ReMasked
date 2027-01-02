Majora ReMasked — Nintendo Switch (Experimental)
================================================

Built on MM3D-Switch (Gustavo Henrique Rocha) and TriAevum (deko3d + libnx).
No Nintendo ROM, game data, or generated game assets are included.

Requirements
------------
- Modded Nintendo Switch / Switch Lite running Atmosphère.
- Launch via **Title Override** (hold **R** while opening a game for full RAM).
  Applet mode is NOT supported.
- Your own decrypted Majora's Mask 3D cartridge dump (`.3ds` or `.cci`):
  - **USA Rev 1** (`CTR-P-AJRE`, Title ID `0004000000125500`)
  - **EUR Rev 1** (`CTR-P-AJRP`, Title ID `0004000000125600`)
  Encrypted dumps and `.cia` files are not supported.

Installation
------------
1. Extract this archive onto the root of your Switch SD card so that the folder
   lives at `sdmc:/switch/Majora-ReMasked/`.
2. Copy your decrypted USA Rev 1 or EUR Rev 1 `.3ds`/`.cci` dump into:
   `sdmc:/switch/Majora-ReMasked/`
3. Launch `Majora-ReMasked.nro` via Title Override. On first launch, the app
   verifies and imports your dump into `sdmc:/switch/Majora-ReMasked/game/`.

Controls & Settings
-------------------
- Open in-game Settings menu: **L3 + R3** (or **-**).
- **Video:** Configure docked/handheld resolution scale, **30 FPS / 60 FPS
  (interpolated)**, FSR upscaling, and anisotropic filtering.
- **Game -> Save & keyboard -> File naming:**
  - `Switch keyboard` (default): Opens the Switch system keyboard with background
    GPU presentation and audio cleanly paused during the applet handoff.
  - `Use Link (skip keyboard)`: Skips the Switch system keyboard completely and
    names new files `Link` immediately (takes effect immediately, no restart).
  - You can also toggle this manually by creating an empty file at:
    `sdmc:/switch/Majora-ReMasked/config/skip_switch_keyboard`

Troubleshooting File Naming
---------------------------
Every new-file naming attempt writes stage markers (never the name you typed)
to `sdmc:/switch/Majora-ReMasked/file-naming.log`. If you ever encounter a
naming issue on real hardware, switch **File naming** to **Use Link (skip
keyboard)** and share `file-naming.log` on GitHub so we can inspect the exact
stage and libnx result code.
