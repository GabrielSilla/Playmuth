# Hot Wheels and Blizzard Mountain on PS5

Both expansions have been played on a standard PS5 running firmware 9.40 with both packages enabled.

**Known issue:** Hot Wheels may freeze on the first run while audio keeps playing. Restarting Playmuth should fix it.

## Requirements

- A homebrew-capable PS5, a homebrew app manager and Playmuth built from the `fh3-expansions` branch (1.64 DLC2). The version number 1.64 alone does not identify this build.
- Your own **Azimuth 1.0.4** installation with **Xbox One FH3 1.0.125.0** added in the launcher. Start the base game successfully before adding expansions.
- Converted expansion folders and their matching `fh3-expansions.ini` from [Charelene's FH3 Expansions converter](https://github.com/Charelene/FH3-Expansions). The tested packages used 3.74 GB for Hot Wheels 1.0.63.2 and 5.13 GB for Blizzard Mountain 1.0.4.2. Allow at least 9 GB extra on the PS5 for both, plus space for saves and caches.

Extra Options 0.6.1 is optional and installed separately. If you already use it, keep its Azimuth edition of `winmm.dll`, settings and mods beside `azimuth.exe`. Playmuth blocks NoPause and Groove Music Radio on PS5.

## Install or update Playmuth

1. Close Playmuth. Back up the installed app, the active Azimuth settings and `data/titles/4CE1DFAB/saves/` before changing files.
2. For a source build, follow the [native build prerequisites](../title/README.md). From the repository root on Linux or WSL, run `make -C title PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk` and `make -C title verify`. The full package is `title/dist/Playmuth-1.64.zip`.
3. **Fresh install** — Follow the [base installation steps](../README.md#installation) using the full package built above. **Existing 1.64 install** — If using the two-file DLC2 update, replace only `eboot.bin` and `build-info.json` in `/data/homebrew/FAKE78002/`. Preserve executable permissions, the shader cache and `recompstore-install.json`.

## Prepare the expansion files

If you already have converted folders and the matching INI, skip Windows conversion. Otherwise, close Azimuth on Windows and run the [converter installer](https://github.com/Charelene/FH3-Expansions/releases/latest). Select your configured Azimuth directory and your Windows FH3 base game with both Windows expansion packages available. The converter uses the base game for Hot Wheels shaders and estimates about 9 GB each of RAM and free disk space. Conversion runs on the PC.

Locate the **active** Azimuth folder on PS5. Playmuth checks `/data/PC/FH2` before `/data/azimuth-ps5`. Use the folder containing the selected `azimuth.exe`, even if your game lives elsewhere. Copy the converted folders and the converter-generated INI into it. Playmuth registers packages directly, so leave the converter's Windows `dinput8.dll` on the PC.

```text
<active Azimuth folder>/
  azimuth.exe
  fh3-expansions.ini
  data/azimuth.ini
  HotWheels/AppxManifest.xml
  HotWheels/Media/...
  BlizzardMountain/AppxManifest.xml
  BlizzardMountain/Media/...
```

Copy each entire package. The manifest belongs directly inside the package folder. An extra nested folder or a new `Mount` directory will break these paths.

## Configure FH3

Edit the existing PS5 copy of `data/azimuth.ini`, preserving its encoding. Under `[title-4ce1dfab]`, edit only the `content=` line. Keep your existing `folder=` and other title settings. Each entry uses the folder path, an asterisk and the corresponding **manifest** value from `fh3-expansions.ini`. Separate packages with a vertical bar.

For the tested installation under `/data/azimuth-ps5`, the line was

```ini
content=D:\azimuth-ps5\BlizzardMountain*25b30ec4a76558dfee8ab3e8b5ec59d9b21710870a1f51d39c51ab119de28d4c|D:\azimuth-ps5\HotWheels*ec1ed50cb875fb9607b7d5038bbd347c9c951beadd854ea067be9896fd3d5a68
```

For `/data/PC/FH2`, replace both `D:\azimuth-ps5` prefixes with `D:\PC\FH2`. Use your own manifest values if they differ. For one expansion, keep just its entry without a separator. Leave the converter's `tree` and `version` values intact. Azimuth verifies each manifest and file listing at launch.

## Travel and troubleshooting

1. Restart Playmuth and launch FH3. After opening a second mainland festival site, drive to the Hot Wheels travel point near Byron Bay or the Blizzard Mountain travel point at Redstone Airport. Use the on-site prompt. The menu can show “Purchased” before you travel.
2. If a marker is missing, check `/data/azimuth-ps5/host.txt` for `FH3 Expansions: registered 2 package(s) for validation`. In the active Azimuth folder, look for a `content package` line for each expansion in `data/logs/azimuth.log`. A `content folder ... is not given to the game` line explains a rejection. Recheck the paths, file transfer and matching converter metadata.
3. If the freeze persists after restarting, the previous host log is `host-anterior.txt`. Include `FH3_ExtraOptions.log` if using Extra Options.

To roll back, close Playmuth, restore your backed-up FH3 `content=` line and move `fh3-expansions.ini` out of the active folder. Restore the previous app files if needed.
