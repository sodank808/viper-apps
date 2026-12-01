#!/bin/bash
# Downloads the shareware episode of Duke Nukem 3D (v1.3D, 3D Realms'
# 3dduke13.zip, freely distributable unmodified; the Internet Archive's copy),
# checks it, and puts DUKE3D.GRP and its demos in duke3d/assets/
# (gitignored), which `make` installs beside the app's app.elf, where it
# looks for them; or in the folder given.
#
#     duke3d/tools/fetch_shareware.sh [dest]
#
# DUKE3D_ZIP=<file> uses a 3dduke13SW.zip already downloaded instead.
# Needs curl and unzip: the data is in a zip (DN3DSW13.SHR) inside the zip.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
dest="${1:-$here/../assets}"
url="https://archive.org/download/3dduke13SW/Files/v1.3d%20(1998%20Repack)/3dduke13SW.zip"
zip_md5="04e4ca70b8a2d59ed56c451c5c1d5d39"
grp_md5="c03558e3a78d1c5356dc69b6134c5b55"

md5_of() {
    if command -v md5 >/dev/null; then
        md5 -q "$1"
    else
        md5sum "$1" | cut -d' ' -f1
    fi
}

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

zip="$work/3dduke13SW.zip"
if [ -n "${DUKE3D_ZIP:-}" ]; then
    cp "$DUKE3D_ZIP" "$zip"
else
    echo "Downloading $url"
    curl -fsSL -o "$zip" "$url"
fi
got="$(md5_of "$zip")"
if [ "$got" != "$zip_md5" ]; then
    echo "3dduke13SW.zip's MD5 is $got, not $zip_md5" >&2
    exit 1
fi

mkdir -p "$work/zip" "$work/data"
unzip -q "$zip" -d "$work/zip"
unzip -q "$work/zip/DN3DSW13.SHR" -d "$work/data"
got="$(md5_of "$work/data/DUKE3D.GRP")"
if [ "$got" != "$grp_md5" ]; then
    echo "DUKE3D.GRP's MD5 is $got, not $grp_md5 (the shareware v1.3D)" >&2
    exit 1
fi

mkdir -p "$dest"
cp "$work/data/DUKE3D.GRP" "$work"/data/DEMO*.DMO "$dest/"
echo "Installed into $dest:"
ls -l "$dest"/DUKE3D.GRP "$dest"/DEMO*.DMO
