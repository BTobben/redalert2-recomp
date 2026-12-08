# Install and update Red Alert 2 Recomp

English · [Nederlands](installeren-en-updaten.md)

Download the **Windows x64** or **Linux x86-64** ZIP from the [fork’s Releases page](https://github.com/BTobben/redalert2-recomp/releases/latest). The ZIP contains the setup wizard, updater, build files and the tested pcrecomp toolkit. Recomp builds on your computer using your own copy of the game. For a fresh CD installation, have the original English **Allied** and **Soviet** Red Alert 2 CDs ready as physical discs, extracted folders or ISO/MDF images.

Extract the entire ZIP into one folder. On Windows, open `RedAlert2-Setup.exe`. On Linux, open `RedAlert2-Setup-Linux`. If your archive manager removed the executable permission, open a terminal in the extracted folder and run the following commands.

```sh
chmod +x RedAlert2-Setup-Linux
./RedAlert2-Setup-Linux
```

Windows Setup opens its own window. On Linux, keep the local setup page open in your browser during the build. Select **English** in the language picker if needed. Allow around 6 GB of free storage and 30 to 60 minutes for a first build, depending on your computer. On Linux, the wizard reports any missing packages, such as the SDL2, SDL2_ttf and FFmpeg development packages. On Windows, it can request administrator permission to install build tools and apply the official game patch.

![Setup wizard with Install and Update](screenshots/cdsetup/en/01-main-menu.webp)

## More options from the main menu

- **Assign serial key** saves your own Red Alert 2 serial key for the selected installation. Update an older Recomp build first, then restart the game after saving.
- **Bind CD image** remembers an ISO, MDF or MDS path for each disc and fills it in on the Install page. Keep MDS files next to their companion MDF. Bindings persist when you reopen Setup from the same folder. Keep the image files at their saved paths. For an existing installation, open **Bind CD images** from **Update**. Close the game, choose **Add CD data to game**, then start the game again. Setup adds missing CD files from your images. If you move an image, select its new location in the same screen.
- **Uninstall** asks you to select and confirm the Recomp folder. Setup moves it, with saves, settings and mods, to a recovery folder beside it and displays the recovery path.

## Install from the retail CDs

1. Choose **Install**. Select the **Allied disc** as CD 1 and the **Soviet disc** as CD 2. For a single physical drive, choose **Copy Allied CD for a single drive** in Windows Setup or **Advanced settings → Using one drive?** on Linux. For an MDS image, keep its companion MDF file in the same folder.
2. Select **Install**. The wizard imports the game files, applies Westwood’s official 1.006 patch and builds Recomp. The Windows window shows the build log below the controls. On Linux, open **Installation log**.
3. When setup finishes, select **Play**. For future sessions, use the shortcut or launcher created by setup.

![Disc selection with an Allied and a Soviet disc image](screenshots/cdsetup/en/02-choose-discs.webp)

![Install progress with the installation log open](screenshots/cdsetup/en/03-installing.webp)

![Completed installation with the Play button](screenshots/cdsetup/en/04-ready.webp)

## Update an existing Recomp installation

You can update directly from upstream Recomp v0.1.4 or from a fork release candidate. An existing base Red Alert 2 installation supplies the game data, so you can keep the CDs aside. On Linux, setup builds the 64-bit host and carries over the previous host’s display settings if the new host has no settings file.

1. Close Red Alert 2, extract the new ZIP into a separate folder and open the updater from that folder.
2. Choose **Update**. Select the **existing Recomp folder** containing `run_lift.py` and `game/`. On Windows, Setup automatically checks the detected or selected folder. On Linux, select **Check folder**.
3. Select **Update**. The updater checks the source files, backs up the files it replaces and rebuilds Recomp in the existing folder. Your saves and personal settings stay in that folder.
4. Wait for the build to finish and start the game from your existing installation. The Windows build log lists the backup path. On Linux, open **Advanced settings → Backup folder**.

![Selecting the existing Recomp installation](screenshots/cdsetup/en/05-choose-installation.webp)

![Verified installation with the Update button available](screenshots/cdsetup/en/06-update-available.webp)

![Completed update with the backup path and HD artwork status](screenshots/cdsetup/en/07-update-complete.webp)

When you select a resolution, filter or window mode in the update wizard, Setup
saves those choices after a successful build. **Save display settings** applies
the same choices to a playable installation without a rebuild.

**Automatic** detects the game monitor and chooses a resolution based on the
display and system. **Detected display** follows the monitor's resolution.
**Supersampling** renders at up to twice its resolution within the desktop
renderers' 4096 × 2160 limit and downsamples the picture to fit the window or
display. Aspect ratio is preserved. You can also pick any listed game mode,
including modes larger than the monitor.


## Windows installation folder and shortcuts

If your installation is in Downloads or on the desktop, pressing **Update** or **Build again** lets you choose where Setup builds the game. If you choose the programs folder, Setup copies your installation, including saves and settings, before building there. If an installation already exists there, you can update it in place. You can also build in the current folder or cancel.

After a successful build, Setup offers to create or repair desktop and Start menu shortcuts. A first installation from CD also offers the programs folder after the build. Use **Folder and shortcuts** to manage these options later.

## Windows build recovery

Setup regenerates the CMake build cache if an installation was moved or a different pcrecomp toolkit is selected. If MSVC runs out of heap space, Setup retries with one compiler job and can reduce optimisation for the generated source files named by the compiler. If a build still fails, the build log shows the error and the installation folder contains the full `setup.log`.

With no saved display overrides, the Windows game selects a battlefield resolution from the monitor, CPU and RAM. It defaults to 2× vehicle rendering on the default graphics adapter if it reports at least 1 GB of dedicated graphics memory and the system has enough headroom. It uses 1× smoothing on lighter native Windows systems. You can change these settings through F10.

On Windows, if the game stops unexpectedly in the recompiled host, attach `build-game/crash.log` from the installation folder if it exists.

## HD artwork

After a successful build, the wizard prepares artwork from your local game files. It reuses a complete pack when the sources and processing settings match. Automatic mode uses Real-ESRGAN for large opaque images on a supported discrete Vulkan GPU. The wizard mixes the 2× result with the source artwork to retain its texture and colour. Small images and indexed sprites use the CPU to preserve fine edges, transparency and team colours. The offline 2× CPU filter also handles any image the GPU cannot process or that fails validation. Choose a different method or skip preparation under **HD artwork** on Windows or **Advanced settings → Prepare HD artwork** on Linux. Recomp loads the generated artwork from `hd-textures/game-artwork/`.

For a new game pack, Automatic uses the compact filter when no supported discrete GPU is found. Choose **Compact learned filter · CPU, offline** to select it yourself. It prepares large opaque images with a 2× filter trained on synthetic artwork. Its 3,400 bytes of coefficients are built into Setup. It needs no model download, Python installation or GPU. Source selection and the local artwork cache work the same way as for the other methods. Small icons and indexed sprites use their existing filters.

### Artwork previews

The preview options appear under **HD artwork** on Windows and **Advanced settings → Prepare HD artwork → Artwork previews** on Linux. Tick **Prepare terrain previews**, **Prepare menu artwork and edge guide**, or both. The selected previews run after a successful install or update. On an existing playable installation select **Prepare artwork** on Windows or **Prepare selected previews now** on Linux to run them without rebuilding the game.

The terrain option shows a city road and a dirt road side by side with their 2× CPU versions, including the compact learned filter. The menu option exports the original radar illustration, two 2× CPU versions and an edge guide at the source resolution for a local image editor. Select **Open previews** on Windows to open the folder or click a preview in the Linux wizard to open its full-size PNG. The wizard reads your installed game assets and saves the results under `hd-textures/visual-previews/`. It reuses verified files for the same source artwork. These previews are for comparison and editing. The game loads supported HD artwork from its separate game pack.

The screenshots show the Linux wizard with example paths and test files. On Windows, **Folder and shortcuts** manages the installation location and shortcuts.
