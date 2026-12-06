#!/bin/bash
# macOS and Linux setup: the same pipeline as Setup.cmd. Each game is built
# as a native program: on Linux a 32-bit one (build-linux.sh), on a Mac a
# 64-bit one (build-macos.sh), with no Wine either way. With --wine the
# Windows exe is cross-compiled here instead and played under Wine
# (CrossOver on a Mac). The game is wherever your copy is: on a Mac a folder
# anywhere, or Steam for Windows in a CrossOver bottle; on Linux from Steam
# (it runs it with Proton) or anywhere else.
#
#   ./setup.sh                 # both games
#   ./setup.sh yr              # only Yuri's Revenge (or: ra2)
#   ./setup.sh --wine          # the Windows exes, under Wine (CrossOver on a Mac)
#   ./setup.sh --force         # redo every step
#   ./setup.sh --yes           # install what is missing without asking
#   ./setup.sh --game-dir DIR  # the install to use, instead of searching Steam
#   ./setup.sh --cd1 PATH --cd2 PATH  # prepare and build the base game from CDs
#
# It links game/ to the install (nothing is copied), builds the function
# catalog, lifts and builds each game, and leaves a "<game> (recomp)" launcher
# here (.command on a Mac, .sh on Linux). A rerun skips finished steps.
set -e
CALLER=$PWD
cd "$(dirname "$0")"
ROOT=$PWD
FORCE=0
NATIVE=1
GAMES="yr ra2"
YES=0
GAME_ARG=""
CD1=""
CD2=""
CD_PATCH=""
LINUX64=0
while [ $# -gt 0 ]; do
  case "$1" in
    --force) FORCE=1 ;;
    --wine) NATIVE=0 ;;
    --linux64) LINUX64=1 ;;
    --yes) YES=1 ;;
    --game-dir) GAME_ARG=$2; shift ;;
    --cd1|--cd2|--cd-patch)
      [ $# -ge 2 ] || { echo "$1 requires a path." >&2; exit 2; }
      path=$2
      [[ "$path" == /* ]] || path="$CALLER/$path"
      case "$1" in
        --cd1) CD1=$path ;;
        --cd2) CD2=$path ;;
        --cd-patch) CD_PATCH=$path ;;
      esac
      shift ;;
    yr|ra2) GAMES=$1 ;;
    *) echo "usage: ./setup.sh [yr|ra2] [--force] [--wine|--linux64] [--yes] [--game-dir DIR | --cd1 PATH --cd2 PATH [--cd-patch FILE]]" >&2; exit 2 ;;
  esac
  shift
done
MAC=0; [ "$(uname)" = Darwin ] && MAC=1

say()  { printf '%s\n' "$*"; }
# "[n/N] what": the installer's progress bar reads these, as Setup.cmd's.
# The tools, finding the game when game/ isn't there yet, and four per game.
step() { STEP=$((STEP + 1)); printf '\n\033[36m[%d/%d] %s\033[0m\n' "$STEP" "$STEPS" "$*"; }
fail() { printf '\n\033[31mSetup stopped: %s\033[0m\n' "$*" >&2; exit 1; }
CD_SETUP=0
if [ -n "$CD1$CD2$CD_PATCH" ]; then
  [ -n "$CD1" ] && [ -n "$CD2" ] || fail "give both --cd1 and --cd2."
  [ -z "$GAME_ARG" ] && [ "$GAMES" != yr ] || fail "CD setup is for base Red Alert 2 and takes the two discs as its source."
  [ "$MAC" = 0 ] && [ "$NATIVE" = 1 ] && [ "$(uname -m)" = x86_64 ] ||
    fail "CD setup here needs native x86-64 Linux. On Windows use Setup.cmd."
  CD_SETUP=1
fi
CD_SOURCE=0
if [ "$CD_SETUP" = 1 ] || { [ "$MAC" = 0 ] && [ "$NATIVE" = 1 ] && [ -f game/.recomp-cd.json ]; }; then
  [ "$GAMES" != yr ] || fail "the retail CDs supply Red Alert 2, not Yuri's Revenge."
  CD_SOURCE=1
  LINUX64=1
fi
if [ "$LINUX64" = 1 ]; then
  [ "$MAC" = 0 ] && [ "$NATIVE" = 1 ] && [ "$(uname -m)" = x86_64 ] && [ "$GAMES" != yr ] ||
    fail "the 64-bit build requires x86-64 Linux and targets base Red Alert 2."
  GAMES=ra2
fi
STEP=0; STEPS=$((1 + 4 * $(set -- $GAMES; echo $#)))
if [ "$CD_SETUP" = 1 ] || [ ! -e game ]; then STEPS=$((STEPS + 1)); fi
# confirm: always asks (a licence); ask: --yes answers it
confirm() { read -r -p "$1 [Y/n] " r; [[ ! $r =~ ^[nN] ]]; }
ask()  { [ "$YES" = 1 ] && { say "$1 yes"; return 0; }; confirm "$1"; }
done_already() { [ "$FORCE" = 0 ] && [ -e "$1" ]; }
# A program on PATH or, as Debian and Ubuntu keep clang-cl, in /usr/lib/llvm-*/bin.
have() { command -v "$1" >/dev/null || ls /usr/lib/llvm-*/bin/"$1" >/dev/null 2>&1; }

# ---------------------------------------------------------------- tools
step "Checking the tools"
if [ "$MAC" = 1 ]; then
  command -v brew >/dev/null || fail "Homebrew is needed: https://brew.sh"
  if [ "$NATIVE" = 1 ]; then
    # Apple's clang (the command line tools); SDL2, SDL2_ttf and ffmpeg (the Bink movies)
    xcode-select -p >/dev/null 2>&1 || fail "Xcode's command line tools are needed: xcode-select --install"
    formulas="cmake ninja pkgconf sdl2 sdl2_ttf ffmpeg uv"
  else
    formulas="llvm lld cmake ninja xwin uv"
  fi
  need=()
  for f in $formulas; do brew list --formula "$f" >/dev/null 2>&1 || need+=("$f"); done
  if [ ${#need[@]} -gt 0 ]; then
    ask "  Install ${need[*]} with Homebrew?" || fail "${need[*]} are required."
    brew install "${need[@]}"
  fi
elif [ "$LINUX64" = 1 ]; then
  for t in cc cmake ninja python3 pkg-config; do
    have "$t" || fail "install $t before running setup."
  done
  pc=(sdl2 SDL2_ttf)
  [ "${WITH_FFMPEG:-1}" = 0 ] || pc+=(libavformat libavcodec libswresample libavutil)
  pkg-config --exists "${pc[@]}" ||
    fail "install the 64-bit development libraries for ${pc[*]} (on Arch: sdl2-compat, sdl2_ttf and ffmpeg)."
elif [ "$NATIVE" = 1 ]; then
  # gcc that builds 32-bit; SDL2, SDL2_ttf and ffmpeg (the Bink movies) for i386
  need=()
  for t in gcc cmake ninja python3 pkg-config; do have "$t" || need+=("$t"); done
  printf 'int main(void){return 0;}' > /tmp/m32.c
  gcc -m32 /tmp/m32.c -o /tmp/m32 2>/dev/null || need+=("gcc -m32")
  # the 32-bit .pc files: Debian and Ubuntu, Arch (lib32), Fedora (/usr/lib where
  # /usr/lib64 is a directory of its own; on Arch it is /usr/lib, 64-bit)
  pcdirs="/usr/lib/i386-linux-gnu/pkgconfig /usr/lib32/pkgconfig"
  [ -d /usr/lib64 ] && [ ! -L /usr/lib64 ] && pcdirs="$pcdirs /usr/lib/pkgconfig"
  # WITH_FFMPEG=OFF builds without the Bink movies, so don't demand its libraries.
  pkgs="sdl2 SDL2_ttf libavformat libavcodec libswresample libavutil"
  [ "${WITH_FFMPEG:-1}" = 0 ] && pkgs="sdl2 SDL2_ttf"
  for pc in $pkgs; do
    # where pkg-config finds it (by name or by a package's Provides, as Fedora's
    # sdl2-compat provides sdl2), and only a 32-bit directory counts
    at=$(PKG_CONFIG_PATH=${pcdirs// /:} pkg-config --path "$pc" 2>/dev/null || true)   # not found: set -e left silently
    found=0; for d in $pcdirs; do [ "${at%/*}" = "$d" ] && found=1; done
    [ $found = 1 ] || { need+=("SDL2, SDL2_ttf and ffmpeg's libraries for i386"); break; }
  done
  if [ ${#need[@]} -gt 0 ]; then
    say "  Missing: ${need[*]}. From your package manager, for example:"
    say "    Debian, Ubuntu: sudo dpkg --add-architecture i386 && sudo apt update"
    say "                    sudo apt install gcc-multilib cmake ninja-build pkg-config python3-venv fonts-liberation \\"
    say "                                     libsdl2-dev:i386 libsdl2-ttf-dev:i386 libavformat-dev:i386 libavcodec-dev:i386 libswresample-dev:i386 libavutil-dev:i386"
    say "    Fedora:         sudo dnf install gcc glibc-devel.i686 libgcc.i686 libatomic.i686 cmake ninja-build pkgconf python3 liberation-sans-fonts \\"
    say "                                     sdl2-compat-devel.i686 SDL2_ttf-devel.i686 \\"
    say "                                     libavformat-free-devel.i686 libavcodec-free-devel.i686 libswresample-free-devel.i686 libavutil-free-devel.i686"
    say "    Arch (enable [multilib] in /etc/pacman.conf first):"
    say "                    sudo pacman -S gcc cmake ninja python ttf-liberation lib32-sdl2_ttf"
    say "                    lib32-ffmpeg is in the AUR: yay -S lib32-ffmpeg  (or paru, or makepkg)"
    say "                    (lib32-sdl2_ttf pulls in the 32-bit SDL2 it needs, lib32-sdl2-compat)"
    say "                    ffmpeg is only the Bink movies. To skip the AUR package, build with"
    say "                    CMAKE_ARGS=-DWITH_FFMPEG=OFF ./build-linux.sh (no intro/cutscene movies)."
    say "  Or ./setup.sh --wine to play the Windows builds under Wine instead."
    fail "install them, then run ./setup.sh again."
  fi
else
  need=()
  for t in clang-cl lld-link llvm-lib cmake ninja wine python3; do have "$t" || need+=("$t"); done
  if [ ${#need[@]} -gt 0 ]; then
    say "  Missing: ${need[*]}. From your package manager, for example:"
    say "    Debian, Ubuntu: sudo apt install clang clang-tools lld llvm cmake ninja-build wine python3-venv"
    say "                    (and for 32-bit Wine: sudo dpkg --add-architecture i386 && sudo apt update && sudo apt install wine32:i386)"
    say "    Fedora:         sudo dnf install clang lld llvm cmake ninja-build wine python3"
    say "    Arch:           sudo pacman -S clang lld llvm cmake ninja wine python"
    fail "install them, then run ./setup.sh again."
  fi
  if ! command -v xwin >/dev/null && [ ! -x "$HOME/.local/bin/xwin" ]; then
    say "  xwin (https://github.com/Jake-Shadle/xwin) fetches the MSVC C runtime and Windows SDK."
    ask "  Download its release binary into ~/.local/bin?" || fail "xwin is required (or: cargo install xwin)."
    mkdir -p "$HOME/.local/bin"
    v=0.6.6
    curl -sSL "https://github.com/Jake-Shadle/xwin/releases/download/$v/xwin-$v-x86_64-unknown-linux-musl.tar.gz" |
      tar -xz -C "$HOME/.local/bin" --strip-components=1 "xwin-$v-x86_64-unknown-linux-musl/xwin"
  fi
  PATH=$PATH:$HOME/.local/bin
fi

XWIN_DIR=${XWIN_DIR:-$HOME/.xwin}
if [ "$NATIVE" = 0 ] && [ ! -d "$XWIN_DIR/crt/lib/x86" ]; then
  say "  The x86 MSVC C runtime and Windows SDK are needed to build a Windows exe (about 1 GB)."
  say "  xwin downloads them from Microsoft, under Microsoft's licence:"
  say "  https://go.microsoft.com/fwlink/?LinkId=2086102"
  confirm "  Accept that licence and download them into $XWIN_DIR?" || fail "the CRT and SDK are required."
  # The cache beside the output: --temp unpacks in /tmp, and moving out of
  # it fails where /tmp is another filesystem (tmpfs on most Linux systems).
  xwin --accept-license --cache-dir "$XWIN_DIR.cache" --arch x86 splat --output "$XWIN_DIR"
  rm -rf "$XWIN_DIR.cache"
fi
export XWIN_DIR

if python3 -c 'import pefile, capstone' 2>/dev/null; then
  PY=$(command -v python3)
else
  if [ ! -x .venv/bin/python ] || ! .venv/bin/python -c 'import pefile, capstone' 2>/dev/null; then
    if command -v uv >/dev/null; then
      uv venv .venv && uv pip install --python .venv/bin/python pefile capstone
    else
      python3 -m venv .venv && .venv/bin/pip install -q pefile capstone
    fi
  fi
  PY=$ROOT/.venv/bin/python
  "$PY" -c 'import pefile, capstone' 2>/dev/null ||
    fail "Python could not make its venv for pefile and capstone: install python3-venv (Debian, Ubuntu) or uv, then run setup again."
fi

# Prefer the bundled toolkit, then look for the legacy sibling folders.
if [ -z "$PCRECOMP" ]; then
  if [ -f pcrecomp/tools/lift/lift32.py ]; then PCRECOMP=$ROOT/pcrecomp
  elif [ ! -d ../pcrecomp ] && [ -d ../tools/runtime/native32 ]; then PCRECOMP=$(cd ../tools && pwd)
  else PCRECOMP=$(cd .. && pwd)/pcrecomp; fi
fi
if [ ! -d "$PCRECOMP/runtime/native32" ]; then
  ask "  Clone the pcrecomp toolkit into $PCRECOMP?" || fail "pcrecomp is required."
  git clone https://github.com/sp00nznet/pcrecomp "$PCRECOMP"
fi
# Under Wine, callbacks into lifted code need DEP turned on and a fetch that
# Wine reports as a read accepted (runtime/native32/native32.c). The native
# host is the lifted game on win32hle's DirectDraw, DirectSound, Bink and windows,
# with its guest memory (guest_mem.c): on a Mac the guest's 4 GB in a 64-bit
# program, the F10 menu over the picture (hle_screen_desktop), and window
# z-order, without which Red Alert 2's mode-change box hides under its Options
# screen (zorder_selftest.c, #24), and the Options screen repainted once that
# box closes (uncover's siblings, #24 again). An older clone has none of it:
# it is updated.
# And a lifter with MMX paddusb (without it every light, an explosion's or a
# Tesla shot's, draws as a black circle) and a sar that sign-extends byte and
# word operands, the later of the two.
toolkit_ok() {
  grep -q SetProcessDEPPolicy "$PCRECOMP/runtime/native32/native32.c" &&
    grep -q 'int{w}_t' "$PCRECOMP/tools/lift/lift32.py" &&
    { [ "$NATIVE" != 1 ] || { [ -f "$PCRECOMP/runtime/win32hle/bink.c" ] && [ -f "$PCRECOMP/runtime/win32hle/guest_mem.c" ] &&
                              grep -q hle_screen_desktop "$PCRECOMP/runtime/win32hle/win32hle.h" &&
                              [ -f "$PCRECOMP/runtime/win32hle/zorder_selftest.c" ] &&
                              grep -q 'the siblings below it' "$PCRECOMP/runtime/win32hle/user32.c"; }; }
}
if ! toolkit_ok && [ -d "$PCRECOMP/.git" ]; then
  say "  $PCRECOMP is older than this build needs."
  if ask "  Update it (git pull)?"; then
    git -C "$PCRECOMP" pull -q --ff-only || fail "could not update $PCRECOMP (local changes, or not on main?)."
  fi
fi
toolkit_ok || fail "$PCRECOMP is too old for this build: update it (git -C \"$PCRECOMP\" pull)$([ "$MAC" = 1 ] && [ "$NATIVE" = 1 ] && echo ", or ./setup.sh --wine for CrossOver")."
export PCRECOMP
say "  pcrecomp: $PCRECOMP"

if [ "$MAC" = 1 ] && [ "$NATIVE" = 0 ]; then
  WINE=/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine
  [ -x "$WINE" ] || fail "CrossOver is needed: https://www.codeweavers.com/crossover"
fi

# ---------------------------------------------------------------- the game
GAME_SUB="steamapps/common/Command & Conquer Red Alert II"
if [ "$CD_SETUP" = 1 ]; then
  step "Preparing Red Alert 2 from the two CD discs or images"
  cd_args=(--cd1 "$CD1" --cd2 "$CD2" --output "$ROOT/game")
  [ -z "$CD_PATCH" ] || cd_args+=(--patch "$CD_PATCH")
  "$PY" tools/cd_install.py "${cd_args[@]}" || fail "could not prepare the CD files."
fi
is_install() {
  [ -n "$1" ] || return 1
  [[ " $GAMES " != *" ra2 "* ]] || [ -f "$1/game.exe" ] || return 1
  [[ " $GAMES " != *" yr "* ]] || [ -f "$1/gamemd.exe" ] || return 1
}
if [ ! -e game ]; then
  found=""
  if [ "$MAC" = 1 ]; then
    step "Finding Red Alert 2 in your CrossOver bottles and Steam library"
    candidates=("$HOME/Library/Application Support/CrossOver/Bottles"/*/drive_c/Program\ Files*/Steam/"$GAME_SUB"
                "$HOME/Library/Application Support/Steam/$GAME_SUB")
  else
    step "Finding Red Alert 2 in your Steam libraries"
    candidates=()
    for s in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
      [ -d "$s" ] || continue
      candidates+=("$s/$GAME_SUB")
      # every library Steam knows, from libraryfolders.vdf's "path" lines
      vdf="$s/steamapps/libraryfolders.vdf"
      [ -f "$vdf" ] && while IFS= read -r lib; do candidates+=("$lib/$GAME_SUB"); done \
        < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"$/\1/p' "$vdf")
    done
  fi
  [ -n "$GAME_ARG" ] && candidates=("$GAME_ARG")
  for d in "${candidates[@]}"; do
    is_install "$d" && { found=$d; break; }
  done
  [ -z "$found" ] && [ -n "$GAME_ARG" ] && fail "the executable for $GAMES was not found in $GAME_ARG."
  [ -z "$found" ] && [ "$YES" = 1 ] && fail "Red Alert 2 was not found in Steam. Give its folder with --game-dir."
  while [ -z "$found" ]; do
    read -r -p "  The game folder for $GAMES: " found
    is_install "$found" || { say "  Not there."; found=""; }
  done
  ln -s "$found" game
fi
GAME_DIR=$(cd game && pwd -P)
say "  game/ -> $GAME_DIR"
if [ "$MAC" = 1 ] && [ "$NATIVE" = 0 ]; then
  case "$GAME_DIR" in
    */CrossOver/Bottles/*) BOTTLE=${GAME_DIR#*/CrossOver/Bottles/}; BOTTLE=${BOTTLE%%/*} ;;
    *) BOTTLE=${CX_BOTTLE:-Steam} ;;
  esac
  say "  bottle: $BOTTLE"
fi

# ---------------------------------------------------------------- each game
export RA2_BUILD_PYTHON="$PY"
# Keep full diagnostics and stream progress to the graphical installer.
set -o pipefail
T=$PCRECOMP/tools
for g in $GAMES; do
  if [ "$g" = yr ]; then
    name="Yuri's Revenge"; exe=gamemd.exe; target=gamemd; work=work; gen=src/recomp/gen; build=build
  else
    name="Red Alert 2"; exe=game.exe; target=game; work=work/game; gen=src/recomp/gen_game; build=build-game
  fi
  mkdir -p "$work"
  if [ "$CD_SOURCE" = 1 ]; then
    cd_digest=$("$PY" -c 'from pathlib import Path; import hashlib; print(hashlib.sha256(Path("game/game.exe").read_bytes()).hexdigest())')
    if [ "$cd_digest" != "$(cat "$work/cd-source.sha256" 2>/dev/null || true)" ]; then FORCE=1; fi
    [ "$FORCE" = 0 ] || rm -f "$work/cd-source.sha256"
  fi
  step "$name: analysing $exe"
  if done_already "$work/rtti_seeds.json"; then say "  done (skipping)"; else
    "$PY" "$T/pe/pe_analyze.py" "game/$exe" --json "$work/pe_analysis.json" >/dev/null
    "$PY" "$T/cpp/rtti.py" "game/$exe" -o "$work/rtti.json" --seeds "$work/rtti_seeds.json" | tail -3
  fi
  step "$name: finding every function (about 15 minutes, once)"
  if done_already "$work/functions.json"; then say "  done (skipping)"; else
    "$PY" "$T/disasm/disasm32.py" "game/$exe" -o "$work/functions.json" \
          --seed-functions "$work/rtti_seeds.json" > "$work/disasm.log" 2>&1 || fail "see $work/disasm.log"
    grep -E "Functions:|coverage" "$work/disasm.log"
  fi
  step "$name: lifting to C (a minute or two)"
  # A lift made by an older lifter (or older patches) is made again
  # (run_lift.py --check).
  if done_already "$gen/recomp_dispatch.c" && "$PY" run_lift.py --target "$target" --check; then
    say "  done (skipping)"
  else
    "$PY" run_lift.py --all --target "$target" > "$work/lift.log" 2>&1 || fail "see $work/lift.log"
    grep "lifted" "$work/lift.log" | tail -1
  fi
  if [ "$CD_SOURCE" = 1 ]; then printf '%s\n' "$cd_digest" > "$work/cd-source.sha256"; fi
  if [ "$LINUX64" = 1 ]; then
    lbuild=build-linux64-game
    step "$name: building $lbuild/ra2"
    [ "$FORCE" = 1 ] && rm -rf "$lbuild"
    {
      cmake -S . -B "$lbuild" -G Ninja -DRA2_TARGET="$target" -DPCRECOMP="$PCRECOMP" \
            -DRA2_MEM_BASE=0x100000000000ull -DWITH_FFMPEG="${WITH_FFMPEG:-1}" &&
      "$PY" tools/build_progress.py "$lbuild"
    } 2>&1 | tee "$work/build-linux64.log" || fail "the build failed: see $work/build-linux64.log"
    if [ ! -e "$lbuild/ra2.ini" ] && [ ! -L "$lbuild/ra2.ini" ] && [ -f build-linux-game/ra2.ini ]; then
      cp -p build-linux-game/ra2.ini "$lbuild/ra2.ini" || fail "could not copy the existing display settings."
    fi
  elif [ "$NATIVE" = 1 ]; then
    os=$([ "$MAC" = 1 ] && echo macos || echo linux)
    lbuild=${build/build/build-$os}
    step "$name: building $lbuild/ra2"
    # always: the build only compiles what changed, so a pulled fix reaches it
    [ "$FORCE" = 1 ] && rm -rf "$lbuild"
    BUILD_DIR=$lbuild CMAKE_ARGS=-DRA2_TARGET=$target ./build-$os.sh 2>&1 | tee "$work/build-$os.log" ||
      fail "the build failed: see $work/build-$os.log"
  else
    step "$name: building $build/ra2.exe"
    [ "$FORCE" = 1 ] && rm -rf "$build"
    BUILD_DIR=$build CMAKE_ARGS=-DRA2_TARGET=$target ./build.sh 2>&1 | tee "$work/build.log" ||
      fail "the build failed: see $work/build.log"
  fi
  if [ "$NATIVE" = 1 ]; then
    launcher="$name (recomp).$([ "$MAC" = 1 ] && echo command || echo sh)"
    cat > "$launcher" <<EOF
#!/bin/sh
# Plays the recompiled game, natively: scaling F12, fullscreen F11.
cd "\$(dirname "\$0")" && exec $lbuild/ra2 --run "\$@"
EOF
  elif [ "$MAC" = 1 ]; then
    launcher="$name (recomp).command"
    cat > "$launcher" <<EOF
#!/bin/sh
# Plays the recompiled game under CrossOver: settings F10, scaling F12, fullscreen F11.
cd "\$(dirname "\$0")" && CX_BOTTLE="$BOTTLE" exec ./play.sh $g --run
EOF
  else
    launcher="$name (recomp).sh"
    cat > "$launcher" <<EOF
#!/bin/sh
# Plays the recompiled game under Wine: settings F10, scaling F12, fullscreen F11.
cd "\$(dirname "\$0")" && exec ./play.sh $g --run
EOF
  fi
  chmod +x "$launcher"
  say "  $launcher"
done

if [[ " $GAMES " == *" ra2 "* ]] && [ "${RECOMP_LAUNCHER:-}" != 1 ] && [ "${RA2_HD_METHOD:-auto}" != off ]; then
  say "Preparing local HD artwork"
  if command -v go >/dev/null 2>&1; then
    go -C launcher/cdsetup run . --prepare-hd "$ROOT" --hd-method "${RA2_HD_METHOD:-auto}" ||
      say "HD artwork preparation did not finish. You can retry it with the installer."
  elif [ -x ./RedAlert2-Setup-Linux ]; then
    ./RedAlert2-Setup-Linux --prepare-hd "$ROOT" --hd-method "${RA2_HD_METHOD:-auto}" ||
      say "HD artwork preparation did not finish. You can retry it with the installer."
  else
    say "The Recomp installer or Go 1.22 is needed to prepare the optional HD artwork."
  fi
fi

printf '\n\033[32mDone.\033[0m Run a "(recomp)" launcher here to play; %s.\n' \
  "$([ "$NATIVE" = 1 ] && echo "F12 changes the scaling, F11 is fullscreen" || echo "F10 opens the settings")"
