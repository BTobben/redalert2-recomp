# Red Alert 2 and Yuri's Revenge — Static Recompilation

**[⬇ Download the installer](https://github.com/sp00nznet/redalert2-recomp/releases)**: Windows, Linux and macOS. You need your own copy of the game.

Static recompilation of **Command & Conquer: Red Alert 2** (Westwood Studios,
2000) and its expansion **Yuri's Revenge** (2001) from their shipping Win32
binaries, `game.exe` 1.006 and `gamemd.exe` 1.001, to native C. Both games
build from the same install, each into its own `ra2.exe`, with the same
remaster: the one the first two C&C games got and this engine never did, built
on the game's own code rather than a reimplementation.

Built on the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain.
Tiberian Sun and Firestorm, the same engine's first games, are recompiled the
same way in [tiberiansun-recomp](https://github.com/sp00nznet/tiberiansun-recomp).
This is not [OpenRA](https://www.openra.net/), a separate engine that
reimplements the rules: this runs Westwood's own code, recompiled.

![Main menu](docs/screenshots/main-menu.png)

## What the remaster adds

- **Its own window**: a Direct3D 11 presenter, resizable or borderless
  fullscreen (F11, Alt+Enter), sharp at any size and on high-DPI screens.
- **Scaling** (F12): sharp-bilinear by default, smooth, CRT, nearest, or whole
  multiples only.
- **A settings menu** (F10, or right-click beside the picture): scaling,
  fullscreen, HD vehicles, the bars beside the 4:3 menus, the game's
  resolution and mods, without editing an INI.
- **High resolution and widescreen**: 1280x720 up to 3840x2160, more of the
  battlefield on screen ([hires.md](docs/hires.md)).
- **HD vehicles**: units, their shadows and aircraft drawn at twice (or three
  times) the resolution from the game's own voxel models, at no cost in frame
  time; or *1x smooth*, antialiasing the units at the game's own size
  ([voxels.md](docs/voxels.md)).
- **Modern controls** (F10): left-click to select, right-click to order, and
  Shift-click a build icon to queue five ([modern-controls.md](docs/modern-controls.md)).
- **Battle info** (F10): health bars on every object or the damaged ones, and
  the build percentage and build time on the sidebar
  ([battle-info.md](docs/battle-info.md)).
- **Mods**: a folder in `mods/`, laid over the game's without changing it,
  switched in game ([mods/README.md](mods/README.md)).
- **LAN multiplayer**, RA2 against RA2, as shipped (IPXEmu).
- **Windows, Linux and macOS**, natively on all three: no Wine, and no
  Visual C++ redistributable to install. It also runs under Wine and CrossOver.

`--classic` gives the original display, and `--original` runs the shipping
machine code for comparison.

## Getting Started

You need your own game files. Use the Steam or EA App (Origin) folder holding
`game.exe` and `gamemd.exe`, or prepare base Red Alert 2 from the two English
retail CDs using [the CD setup](#setup-from-the-retail-cds).

### The installer (easiest)

1. Download the one for your system from the
   **[latest release](https://github.com/sp00nznet/redalert2-recomp/releases)**:
   `RA2-Recomp-Installer-windows-x64.exe`, `-linux-x64.tar.gz` or
   `-macos-arm64.zip`.
2. Open it. It finds your game in Steam or the EA App, or you point it at the folder.
3. Press **Build my recomp**, and when it's done, **Play**.

The first build takes 30 to 60 minutes and about 6 GB; it installs the tools
it needs (on Windows, Visual Studio's Build Tools, asking for permission
once). The installers aren't signed yet: on Windows, SmartScreen asks first
(**More info**, then **Run anyway**); on a Mac, right-click it and pick **Open**.

### The setup scripts

1. Download this repository (the green **Code** button, then **Download ZIP**)
   and unzip it somewhere with 6 GB free.
2. Windows: double-click **`Setup.cmd`**. Linux and macOS: `./setup.sh`.
3. Play with `Yuri's Revenge (recomp)` or `Red Alert 2 (recomp)` in that folder.

The script asks before installing anything, finds the game, and catalogs,
lifts and builds both games; a rerun skips finished steps. Building by hand,
each platform's details, Wine and the command line are in
**[docs/building.md](docs/building.md)**.

### Setup from the retail CDs

Open **RedAlert2-Setup.exe** (Windows x64) or **RedAlert2-Setup-Linux**
(Linux x86-64) from the unpacked Recomp folder. The installer opens a local
window using your browser. Select each CD as a mounted drive, an extracted
folder or an image. With one physical drive, choose **Eén cd-station?** to
read the Allied disc before swapping in the Soviet disc. Click **Installeren**
to import the files, apply the update and build Recomp, then **Spelen** when
the build finishes. Windows asks for administrator permission when the setup
starts and can then install missing tools, including Git and 7-Zip, via
Windows Package Manager. On Linux, Zenity or KDialog enables browsing, and you can also enter
the paths directly.

Choose **Update** to patch an existing v0.1.4 Recomp folder from this
package and rebuild base Red Alert 2 with its installed game data. Select the
Recomp folder or its `game` subfolder. The updater checks the bundled changes
against known source versions before writing and reports conflicting filenames.
Previous versions of changed files are saved in a `recomp-backup-*` folder in
the selected installation. A build failure can be retried from **Update**.

On Windows, **Update** also looks for Recomp ZIP extractions in the current
user’s Downloads and Desktop folders. If it finds several, choose the one to
update. The folder picker also accepts a renamed installation. For a copy in
either location, the wizard offers to copy it to the current user's Programs
folder (normally `%LOCALAPPDATA%\Programs\Red Alert 2 Recomp`). Close the
game before accepting. Your saves, mods and built game are copied, the old
folder stays as a backup, and the updater switches to the new folder. Build
caches containing paths to the old folder are regenerated on the next build.

For a built game you can also select Desktop and Start menu shortcuts. The
wizard checks personal and shared shortcuts by target, including shortcuts
inside Start menu subfolders. Choose **Continue here** to keep updating in the
selected folder. You can reopen the dialog from the update screen.

Recomp chooses the initial battlefield resolution at game startup from the monitor
size, available system memory and CPU core count. It defaults to sharp scaling
and fullscreen. Use **F10 → Game resolution → Automatic (recommended)** to
follow monitor changes, or choose a fixed size in F10. A fixed resolution, filter
or window setting takes priority. For base Red Alert 2, restart after changing
the resolution. In the updater the same overrides are under **Advanced display
options**, collapsed by default. The CnCNet section checks for Yuri’s Revenge files and links to the official
client setup. The external client handles CnCNet matches.

For the graphical CD installer and updater, download the Windows x64 or
Linux x86-64 ZIP under [Releases](https://github.com/BTobben/redalert2-recomp/releases).
The [illustrated installation and update guide](docs/installeren-en-updaten.md)
(Nederlands) covers both flows.

The graphical setup lives in `launcher/cdsetup`. Build the installer from
sources with Go 1.22 or later. Run the matching command from that directory
and open the resulting executable in the repository root.

```sh
# Linux x86-64
CGO_ENABLED=0 go build -o ../../RedAlert2-Setup-Linux .
# Windows x64, from PowerShell
go build -ldflags="-H=windowsgui" -o ../../RedAlert2-Setup.exe .
```

The graphical installer and updater prepare a local HD artwork pack after a
successful build. They read supported artwork from the installed game directory,
including game files extracted from CD or disc images. The automatic path
recognizes PCX and PNG images and indexed SHP frames, including UI artwork, in
supported MIX archives. Recomp reuses a complete pack when the sources and the
artwork recipes match.

The automatic method uses Real-ESRGAN for colour images when it detects a
discrete Vulkan GPU and uses the offline 2× Edge2x filter on other systems or if
Vulkan processing fails. The CPU prepares indexed SHP frames so their palette
indices, transparency and frame placement are preserved. **Advanced settings →
Prepare HD artwork** allows a different method, an optional custom PNG folder,
or skipping preparation.

Generated game artwork lives under `hd-textures/game-artwork/`. At install
time Recomp saves the changed 2× sprite pixels and their corner masks. It
also generates the 1× Smooth layer for menu backgrounds and other supported
images. The game loads those results on demand and applies the current team
colours, placement and background when drawing. Legacy artwork packs can
still be loaded. Terrain templates and video have their own rendering paths.

The source setup scripts run the same preparation for Red Alert 2 when the
installer or Go 1.22 is available. To prepare it separately from compiling
the game, run the installer with `--prepare-hd PATH`, where `PATH` is the
Recomp directory that contains `game/`. Use `--hd-method cpu` to select
offline CPU preparation. Set `RA2_HD_METHOD=off` to skip this step in
the source setup scripts.

Custom PNG exports remain in `hd-textures/` and are independent of matching
original game assets. Both directories stay local and are excluded from Git.
For a rendering comparison, launch the game with `RA2_HD_ARTWORK=0` in its
environment.

The same CD setup is available from the command line.

The source setup can prepare base **Red Alert 2** from the original English
Allied and Soviet CDs. Give it two mounted drive roots, two extracted disc
folders, or ISO/MDF images in any mix. An MDS is accepted alongside its MDF.
Use a fresh Recomp folder so the setup can create its own `game/` directory.
7-Zip is used to extract the CD files. Setup downloads and verifies Westwood's
English 1.006 update, applies it, then runs the regular Recomp build.

On Windows, open an Administrator PowerShell in the Recomp folder. The update
needs permission to set a temporary installation path, which setup restores
afterward.

```powershell
.\Setup.cmd -Cd1 D: -Cd2 "C:\Images\Soviet.iso"
```

On x86-64 Linux, install 7-Zip, Wine, Xvfb (including `xvfb-run` and `xauth`),
`xwininfo`, and the 64-bit SDL2, SDL2_ttf and FFmpeg development libraries.
Wine runs the original updater in a temporary environment. The resulting
64-bit game runs natively on Linux.

```sh
./setup.sh --cd1 "/media/Allied" --cd2 "/path/to/Soviet.mdf"
```

To supply the official English `RA21006EN.EXE` from disk, add
`-CdPatch PATH` on Windows or `--cd-patch PATH` on Linux. After the build,
the setup leaves a **Red Alert 2 (recomp)** launcher in the Recomp folder.

In the game: F10 settings, F11 fullscreen, F12 scaling, F9 mods at the main
menu (Linux and macOS). On a Mac hold fn for the F keys, and use Option+Return
for fullscreen.

## Status

**v0.1.0, playable.** Both games lift with 0 errors and play: the
intro, every menu, skirmishes from setup to the score screen, and both
campaigns, 720p to 4K. A scripted playtest suite checks it: 30 of 30 for each
game on Windows, natively on Linux and macOS.

| | Yuri's Revenge | Red Alert 2 |
|---|---|---|
| Functions found | 24,940 (91.8% of the code) | 23,191 |
| Lifted to C | 24,954, 0 errors | 23,201, 0 errors |
| Playtest suite | 30 of 30 | 30 of 30 |

[bringup.md](docs/bringup.md) is the log of each wall and its fix, and
[ROADMAP.md](ROADMAP.md) what comes next.

## Screenshots

Recorded headlessly by the recompiled game. The standout feature is **HD
vehicles** -- the renderer draws voxel units (tanks, aircraft, ships) at two
or three times their size. The same Grizzly tank at 1x, 2x and 3x:

![HD vehicles at 1x, 2x and 3x](docs/screenshots/hd-voxels-scales.png)

An Allied base in a skirmish, HD vehicles drawn at 3x:

![HD vehicles in battle](docs/screenshots/hd-battle.png)

| | |
|---|---|
| ![HD aircraft and ships](docs/screenshots/hd-aircraft.png) | ![HD shadows](docs/screenshots/hd-shadows.png) |
| ![Skirmish](docs/screenshots/skirmish-units.png) | ![Allied campaign](docs/screenshots/campaign-allied.png) |

A few more from the campaign and menus: the [Westwood logo](docs/screenshots/westwood-logo.png),
the [White House](docs/screenshots/white-house.png), the [situation room](docs/screenshots/situation-room.png),
the [Alcatraz briefing](docs/screenshots/alcatraz-briefing.png), [Yuri](docs/screenshots/yuri.png) and
[the attack](docs/screenshots/the-attack.png).

## Documentation

- [docs/building.md](docs/building.md): building by hand, Linux, macOS, Wine, the command line, the lifted C
- [docs/RECON.md](docs/RECON.md): the binaries, the build and the class map
- [docs/host.md](docs/host.md): the host, headless DirectDraw, registration-free COM
- [docs/presenter.md](docs/presenter.md): the presenter window, scaling, the virtual screen
- [docs/hires.md](docs/hires.md): high resolution and widescreen, and the 4K sidebar fix
- [docs/voxels.md](docs/voxels.md): the voxel renderer, mapped, and HD voxels
- [docs/bringup.md](docs/bringup.md): every wall so far and its fix
- [docs/testing.md](docs/testing.md): the playtest suite, scripted input, the `--original` oracle and the LAN game
- [ROADMAP.md](ROADMAP.md), [CHANGELOG.md](CHANGELOG.md), [CONTRIBUTING.md](CONTRIBUTING.md)

## Contributors

See **[CONTRIBUTORS.md](CONTRIBUTORS.md)** for who did what. Thank you, all of
you.

## License

MIT for this repository's own code ([LICENSE](LICENSE)). Red Alert 2 and
Yuri's Revenge are © Electronic Arts; none of their files, and nothing
generated from them, is in this repository ([NOTICE.md](NOTICE.md)).
