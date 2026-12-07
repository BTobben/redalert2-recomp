"""Build and package the graphical Red Alert 2 installer from a Git commit."""

import argparse
import hashlib
import io
import os
from pathlib import Path, PurePosixPath
import re
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
PACKAGE_DIR = "redalert2-recomp/"
UPSTREAM_RELEASE = "c973ad7f6e04079f89a46ad38a905bcda7070e32"
UPDATE_PATHS = (
    "src/", "cmake/", "CMakeLists.txt", "run_lift.py", "Setup.cmd", "setup.sh",
    "build.cmd", "build.sh", "build-linux.sh", "build-macos.sh", "play.sh",
    "tools/setup.ps1", "tools/windows_build.py", "tools/build_progress.py", "tools/cd_install.py", "tools/cd_patch.py",
)
PCRECOMP_REVISION = "c15bbe6280b61a04baa62157c71962578f8f2827"
INSTALLERS = {"linux": "RedAlert2-Setup-Linux", "windows": "RedAlert2-Setup.exe"}
LOCAL_DIRS = {"game", "hd-textures", "build", "build-game", "build-linux64-game", "work"}
LOCAL_SETUP_FILES = {".recomp-disc-images.json", ".recomp-ra2.reg"}
LOCAL_SUFFIXES = {".exe", ".dll", ".mix", ".iso", ".mdf", ".mds", ".sav", ".cab"}


def source_archive():
    return subprocess.check_output(["git", "archive", "--format=zip", "HEAD"], cwd=ROOT)


def toolkit_archive(toolkit):
    return subprocess.check_output(
        ["git", "archive", "--format=zip", "--prefix=pcrecomp/", PCRECOMP_REVISION], cwd=toolkit
    )


def update_source_changes():
    # A release includes the full checkout, but an existing installation gets
    # only the updater's listed files. Verify coverage before building either ZIP.
    diff = subprocess.check_output(
        ["git", "diff", "--no-renames", "--name-only", "-z", UPSTREAM_RELEASE, "HEAD", "--", *UPDATE_PATHS], cwd=ROOT
    )
    return {os.fsdecode(name) for name in diff.split(b"\0") if name}


def valid_sources(archive):
    release = archive.read("launcher/cdsetup/release.go").decode()
    files = release.split("var updateFiles", 1)[1].split("\n}", 1)[0]
    entries = re.findall(r'\{"([^"]+)", "[0-9a-f]*", "([0-9a-f]{64})"\}', files)
    if not entries:
        raise ValueError("The updater has no source fingerprints.")
    missing = update_source_changes() - {name for name, _ in entries}
    if missing:
        raise ValueError(f"Changed build sources missing from the updater: {', '.join(sorted(missing))}")
    for name, signature in entries:
        data = archive.read(name).replace(b"\r\n", b"\n")
        if hashlib.sha256(data).hexdigest() != signature:
            raise ValueError(f"Updater fingerprint disagrees with the committed source: {name}")
    check_resolution_presets(archive)
    check_local_files(archive)


def check_resolution_presets(archive):
    # The game menu, native installer, and Linux wizard should offer the same
    # modes. The Go list also controls which values the updater will save.
    header = archive.read("src/runtime/resolutions.h").decode()
    table = header.split("k_res[][2]", 1)[1].split(";", 1)[0]
    game_modes = [f"{w}x{h}" for w, h in re.findall(r"{\s*(\d+),\s*(\d+)\s*}", table)]
    wizard = archive.read("launcher/cdsetup/ui/index.html").decode()
    select = wizard.split('<select id="resolution">', 1)[1].split("</select>", 1)[0]
    web_modes = re.findall(r'<option value="(\d+x\d+)"', select)
    go = archive.read("launcher/cdsetup/update.go").decode()
    go_list = go.split("var resolutions", 1)[1].split("}", 1)[0]
    native_modes = re.findall(r'"(\d+x\d+)"', go_list)
    if not game_modes or game_modes != native_modes or game_modes != web_modes:
        raise ValueError("The game, native installer and Linux wizard resolution presets differ.")


def check_local_files(archive):
    for name in archive.namelist():
        path = PurePosixPath(name)
        if path.parts[0] in LOCAL_DIRS or path.suffix.lower() in LOCAL_SUFFIXES or path.name in LOCAL_SETUP_FILES:
            raise ValueError(f"Local game or build file in source archive: {name}")
        if path.parts[:3] in (("src", "recomp", "gen"), ("src", "recomp", "gen_game")):
            raise ValueError(f"Generated game code in source archive: {name}")


def package(archives, platform, binary, target):
    with ZipFile(target, "w", ZIP_DEFLATED) as result:
        for archive in archives:
            for entry in archive.infolist():
                data = archive.read(entry)
                if PurePosixPath(entry.filename).suffix in {".cmd", ".bat", ".ps1"}:
                    data = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
                entry.filename = PACKAGE_DIR + entry.filename
                entry.compress_type = ZIP_DEFLATED
                result.writestr(entry, data)
        result.writestr(PACKAGE_DIR + "pcrecomp/RECOMP_BUNDLED_REVISION", PCRECOMP_REVISION + "\n")
        result.write(binary, PACKAGE_DIR + INSTALLERS[platform])
    with ZipFile(target) as result:
        if result.testzip() is not None:
            raise ValueError(f"Corrupt output archive: {target}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="version in the archive filename")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--toolkit", default=ROOT.parent / "pcrecomp", type=Path,
                        help="pcrecomp checkout containing the pinned toolkit commit")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", args.version):
        parser.error("Use a version with letters, numbers, dots, underscores or dashes.")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source = source_archive()
    toolkit = toolkit_archive(args.toolkit)
    with ZipFile(io.BytesIO(toolkit)) as archive:
        check_local_files(archive)
    with tempfile.TemporaryDirectory(dir=out) as name, ZipFile(io.BytesIO(source)) as archive:
        temp = Path(name)
        valid_sources(archive)
        # Build every byte of the installer from the same commit that ships beside it.
        archive.extractall(temp / "source")
        assets = []
        for platform, executable in INSTALLERS.items():
            binary = temp / executable
            flags = "-s -w" + (" -H=windowsgui" if platform == "windows" else "")
            env = dict(os.environ, GOOS=platform, GOARCH="amd64", CGO_ENABLED="0")
            subprocess.run(
                ["go", "build", "-mod=readonly", "-trimpath", "-buildvcs=false", "-ldflags", flags, "-o", str(binary), "."],
                cwd=temp / "source" / "launcher" / "cdsetup",
                env=env,
                check=True,
            )
            binary.chmod(0o755)
            filename = f"RA2-Recomp-Setup-{args.version}-{platform}-x64.zip"
            with ZipFile(io.BytesIO(source)) as package_source, ZipFile(io.BytesIO(toolkit)) as package_toolkit:
                package((package_source, package_toolkit), platform, binary, temp / filename)
            assets.append(filename)
        checksums = []
        for name in assets:
            path = temp / name
            checksums.append(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {name}\n")
            path.replace(out / name)
            print(out / name)
        (temp / "SHA256SUMS.txt").write_text("".join(checksums), encoding="ascii", newline="\n")
        (temp / "SHA256SUMS.txt").replace(out / "SHA256SUMS.txt")


if __name__ == "__main__":
    main()
