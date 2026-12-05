# Install and update Red Alert 2 Recomp

English · [Nederlands](installeren-en-updaten.md)

Download the **Windows x64** or **Linux x86-64** ZIP from the [fork’s Releases page](https://github.com/BTobben/redalert2-recomp/releases). The ZIP contains the setup wizard, updater and build files. Recomp builds on your computer using your own copy of the game. For a fresh CD installation, have the original English **Allied** and **Soviet** Red Alert 2 CDs ready as physical discs, extracted folders or ISO/MDF images.

Extract the entire ZIP into one folder. On Windows, open `RedAlert2-Setup.exe`. On Linux, open `RedAlert2-Setup-Linux`. If your archive manager removed the executable permission, open a terminal in the extracted folder and run the following commands.

```sh
chmod +x RedAlert2-Setup-Linux
./RedAlert2-Setup-Linux
```

The wizard opens locally in your browser. Select **English** in the language picker and keep the tab open during the build. Allow around 6 GB of free storage and 30 to 60 minutes for a first build, depending on your computer. On Linux, the wizard reports any missing packages, such as the SDL2, SDL2_ttf and FFmpeg development packages. On Windows, it can request administrator permission to install build tools and apply the official game patch.

![Setup wizard with Install and Update](screenshots/cdsetup/en/01-main-menu.webp)

## Install from the retail CDs

1. Choose **Install**. Select the **Allied disc** as CD 1 and the **Soviet disc** as CD 2. Use **Advanced settings → Using one drive?** if you need to swap physical discs in the same drive. For an MDS image, keep its companion MDF file in the same folder.
2. Select **Install**. The wizard imports the game files, applies Westwood’s official 1.006 patch and builds Recomp. Open **Installation log** to see the current step.
3. When **Ready to play** appears, select **Play**. For future sessions, use the shortcut or launcher created by setup.

![Disc selection with an Allied and a Soviet disc image](screenshots/cdsetup/en/02-choose-discs.webp)

![Install progress with the installation log open](screenshots/cdsetup/en/03-installing.webp)

![Completed installation with the Play button](screenshots/cdsetup/en/04-ready.webp)

## Update an existing Recomp installation

1. Close Red Alert 2, extract the new ZIP into a separate folder and open the updater from that folder.
2. Choose **Update**. Select the **existing Recomp folder** containing `run_lift.py` and `game/`. Use **Check folder** to verify it. If the wizard has already selected a folder, use **Advanced settings → Choose another folder** to change it.
3. Select **Update**. The updater checks the source files, backs up the files it replaces and rebuilds Recomp in the existing folder. Your saves and personal settings stay in that folder.
4. Wait for **Recomp has been updated and built**. Launch the game from your existing installation. To find the replaced files, open **Advanced settings → Backup folder**.

![Selecting the existing Recomp installation](screenshots/cdsetup/en/05-choose-installation.webp)

![Verified installation with the Update button available](screenshots/cdsetup/en/06-update-available.webp)

![Completed update with the backup path and HD artwork status](screenshots/cdsetup/en/07-update-complete.webp)

## HD artwork

After a successful build, the wizard prepares artwork from your local game files. It reuses a complete pack when the sources and processing settings match. Automatic mode uses Real-ESRGAN for large opaque images on a supported discrete Vulkan GPU. The wizard mixes the 2× result with the source artwork to retain its texture and colour. Small images and indexed sprites use the CPU to preserve fine edges, transparency and team colours. The offline 2× CPU filter also handles any image the GPU cannot process or that fails validation. To choose another method or skip preparation, open **Advanced settings → Prepare HD artwork**. Recomp loads the generated artwork from `hd-textures/game-artwork/`.

The screenshots show the Linux wizard with example paths and test files. The Windows wizard uses the same screens and can also offer shortcut and installation-location options.
