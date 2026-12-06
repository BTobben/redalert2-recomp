# Red Alert 2 and Yuri's Revenge — Static Recompilation

**[Download the CD installer and updater](https://github.com/BTobben/redalert2-recomp/releases)**
for Windows x64 or Linux x86-64. The wizard uses your own copy of Red Alert 2.

[Install and update guide](docs/install-and-update.md) · [Nederlandse handleiding](docs/installeren-en-updaten.md)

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

![Red Alert 2 main menu in the Linux Recomp build](docs/screenshots/comparison/menu-hd-art.webp)

## What the remaster adds

- **Resizable window and borderless fullscreen** (F11, Alt+Enter), with
  a Direct3D 11 presenter on Windows and SDL on Linux.
- **Scaling** (F12): sharp-bilinear by default, smooth, CRT, nearest, or whole
  multiples only.
- **A settings menu** (F10, or right-click beside the picture): scaling,
  fullscreen, HD vehicles, the bars beside the 4:3 menus, the game's
  resolution and mods, without editing an INI.
- **High resolution and widescreen**: 1280x720 up to 3840x2160, more of the
  battlefield on screen ([hires.md](docs/hires.md)).
- **HD vehicles**: units, their shadows and aircraft drawn at twice (or three
  times) the resolution from the game's own voxel models, or *1x smooth*
  antialiasing at their original size
  ([voxels.md](docs/voxels.md)).
- **Local HD artwork** prepared by setup and reused on later updates. Supported
  sprites and menu images are enhanced from your own game files.
- **Battlefield zoom on Linux** follows the mouse pointer when scrolling.
  HUD scale has its own setting and the minimap outline follows the visible
  area. Rebind the zoom keys under **Customize Keyboard → Interface**.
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

The Windows host supports `--classic` for the legacy display and `--original`
for testing the shipping machine code.

## Getting Started

### Install or update Red Alert 2 from the retail CDs

1. Download the Windows x64 or Linux x86-64 ZIP and extract the whole archive. [Fork releases](https://github.com/BTobben/redalert2-recomp/releases)
2. Open `RedAlert2-Setup.exe` for the native Windows wizard. On Linux, run
   `RedAlert2-Setup-Linux` to open the local setup page in your browser.
3. Choose **Install** for a fresh build from the English Allied and Soviet
   CDs, or **Update** to rebuild an existing Recomp installation with the
   bundled changes. Both flows prepare the local HD artwork when needed.

See the [illustrated English guide](docs/install-and-update.md) or the
[Nederlandse handleiding](docs/installeren-en-updaten.md).

### Upstream installer for Steam, EA App and macOS users

Use the [upstream installer](https://github.com/sp00nznet/redalert2-recomp/releases)
with the Steam or EA App (Origin) folder containing `game.exe` and `gamemd.exe`.
It can build Red Alert 2 and Yuri's Revenge on Windows, Linux and macOS.
Open the installer, select your game folder if prompted, choose
**Build my recomp** and then **Play**.

The first build takes around 30 to 60 minutes and needs around 6 GB of space.
The upstream installer can install required tools, including Visual Studio
Build Tools on Windows. The installer is unsigned.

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
folder or an image. With one physical drive, choose **Using one drive?** in
**Advanced settings** to read the Allied disc before swapping in the Soviet disc. Click **Install**
to import the files, apply the update and build Recomp, then **Play** when
the build finishes. Windows asks for administrator permission when the setup
starts and can then install missing tools, including Git and 7-Zip, via
Windows Package Manager. On Linux, Zenity or KDialog enables browsing, and you can also enter
the paths directly.

Choose **Update** to upgrade an existing upstream Recomp v0.1.4 or a fork release
candidate and rebuild base Red Alert 2 with its installed game data. The ZIP
includes the tested pcrecomp toolkit. On Linux, the updater builds the 64-bit
host and carries over display settings from the previous host. Select the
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
or window setting takes priority. The restart requirement depends on the
platform and where you change the setting. The updater exposes the same
overrides under **Advanced settings → Display settings**. The CnCNet section
checks for Yuri’s Revenge files and links to the official client setup. The
external client handles CnCNet matches.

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

Automatic mode uses Real-ESRGAN for large opaque menu and loading images
when it detects a supported discrete Vulkan GPU. The wizard processes one
image at a time and blends the 2× result with the scaled source to preserve
texture and colour. Small images and indexed SHP frames use the CPU.
If a GPU result fails validation, the wizard regenerates that image with
the offline 2× CPU filter. **Advanced settings → Prepare HD artwork**
offers a method selection, an optional custom PNG folder and a skip option.
On a CPU-only system, new game packs use the compact offline filter for large
opaque images. Select **Compact learned filter · CPU, offline** to use that
method on any system. **Artwork previews** compares locally generated menu
images and flat terrain templates. The terrain exports are for visual review.
See the [visual comparison](docs/visual-comparison.md) for examples.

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
offline CPU preparation or `--hd-method learned` for the compact filter.
Set `RA2_HD_METHOD=off` to skip this step in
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

The Linux build gallery shows the Red Alert 2 main menu and the same Allied
skirmish save with source artwork and with the locally prepared HD artwork.
It also shows the base in widescreen and the opening Allied campaign mission. [Visual comparison](docs/visual-comparison.md)

![Allied base on Isle of War in widescreen](docs/screenshots/comparison/isle-of-war-widescreen.webp)

### Earlier gallery

The earlier gallery includes the [Yuri's Revenge main menu](docs/screenshots/main-menu.png)
and scenes recorded headlessly by the recompiled game. The Grizzly tank below
shows the voxel renderer at 1×, 2× and 3×.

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

- [Install and update](docs/install-and-update.md) · [Nederlands](docs/installeren-en-updaten.md)
- [Red Alert 2 visual comparison](docs/visual-comparison.md)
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
