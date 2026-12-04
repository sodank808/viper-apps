#!/bin/sh
# Installs a built ELF app project into the fatfs apps folder (the Makefile
# runs it after `idf.py elf`):
#
#     install_app.sh <app dir> <apps folder> <bundle prefix>
#
# A project with one app (project_elf()) goes in <prefix><app>/: its
# build/<app>.app.elf as app.elf when it was built for the ESP32-S3 (Xtensa),
# or as app.riscv.elf for the ESP32-P4 (RISC-V; make apps CHIP=p4), beside
# the other chip's build if that was installed before; its info.json, icon.png, preview.png and
# screenshot.gif or .png (the launch card's, docs/guides/manifest/
# launch_details.md) if it has them, and the contents of its assets/ folder. A project with several
# (project_elfs(), e.g. screensavers/) installs each folder with an info.json
# the same way, as <prefix><project>.<folder>/.
#
# The installed info.json gets "min_api": the app.elf's API level, the oldest
# firmware app API it runs on (check_app_elf.py --api-level), and
# "min_api_riscv", app.riscv.elf's, for each build installed. Each chip's
# firmware reads its own. The project's own info.json is left as it is.
set -e

# check_app_elf.py: beside this script in the app SDK (sdk/tools/), or in the
# firmware's tree when this is viper's apps/
here=$(cd "$(dirname "$0")" && pwd)
checker="$here/check_app_elf.py"
[ -f "$checker" ] || checker="$here/../components/elf_loader/tool/check_app_elf.py"
python=${PYTHON:-python3}

app_dir=${1%/}
apps_root=$2
prefix=$3
name=$(basename "$app_dir")

# install_one <built elf> <folder with its info.json and assets> <bundle id>
install_one() {
    if [ ! -f "$1" ]; then
        echo "  Error: $1 not found"
        exit 1
    fi
    dest="$apps_root/$3"
    mkdir -p "$dest"
    # Named for the chip it was built for (its ELF header's machine): the
    # other chip's build, installed earlier, stays beside it
    file=$("$python" "$checker" --bundle-name "$1") || exit 1
    cp "$1" "$dest/$file"
    for extra in info.json icon.png preview.png screenshot.gif screenshot.png; do
        if [ -f "$2/$extra" ]; then cp "$2/$extra" "$dest/"; fi
    done
    if [ -d "$2/assets" ]; then cp -R "$2/assets/." "$dest/"; fi
    level=$("$python" "$checker" --api-level "$1")
    # Each build's level, under its chip's key (both, since info.json was
    # just copied from the project)
    xtensa_level=0
    riscv_level=0
    if [ -f "$dest/app.elf" ]; then
        xtensa_level=$("$python" "$checker" --api-level "$dest/app.elf")
    fi
    if [ -f "$dest/app.riscv.elf" ]; then
        riscv_level=$("$python" "$checker" --api-level "$dest/app.riscv.elf")
    fi
    if [ -f "$dest/info.json" ]; then
        "$python" - "$dest/info.json" "$xtensa_level" "$riscv_level" <<'PY'
import json, sys
path, xtensa, riscv = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(path) as f:
    manifest = json.load(f)
for key, level in (("min_api", xtensa), ("min_api_riscv", riscv)):
    manifest.pop(key, None)
    if level:
        manifest[key] = level
with open(path, "w") as f:
    json.dump(manifest, f, indent=4)
    f.write("\n")
PY
    fi
    echo "  Installed $3 as $file (API level $level)"
}

if grep -q '^project_elfs(' "$app_dir/CMakeLists.txt"; then
    for manifest in "$app_dir"/*/info.json; do
        folder=$(dirname "$manifest")
        sub=$(basename "$folder")
        install_one "$app_dir/build/$sub.app.elf" "$folder" "$prefix$name.$sub"
    done
else
    install_one "$app_dir/build/$name.app.elf" "$app_dir" "$prefix$name"
fi
