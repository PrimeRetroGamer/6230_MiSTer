#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build MiSTer_6230: Main_MiSTer at the commit in UPSTREAM, plus n6230.patch and support/n6230.
# Needs git, make and the toolchain Main is built with (Arm GNU 10.2, arm-none-linux-gnueabihf-gcc) on PATH, or
# its bin directory in N6230_MAIN_TC. The work tree must be a path without spaces (Main's makefile): N6230_MAIN_WORK,
# default ~/n6230-main. On Windows: run in WSL.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(cd "$here/.." && pwd)/build
work=${N6230_MAIN_WORK:-$HOME/n6230-main}
url=$(sed -n 's/^URL=//p' "$here/UPSTREAM")
pin=$(sed -n 's/^COMMIT=//p' "$here/UPSTREAM")
src=${N6230_MAIN_GIT:-$url}
[ -n "${N6230_MAIN_TC:-}" ] && PATH=$N6230_MAIN_TC:$PATH
command -v arm-none-linux-gnueabihf-gcc >/dev/null ||
  { echo "build.sh: arm-none-linux-gnueabihf-gcc not found" >&2; exit 1; }

case $work in '' | / | *' '*) echo "build.sh: bad work directory '$work'" >&2; exit 1 ;; esac
# Only a work tree this script made is removed: it carries the mark below. Any other directory at that path is
# left alone.
mark=.n6230-main-work
if [ -e "$work" ]; then
  [ -f "$work/$mark" ] ||
    { echo "build.sh: $work is not a work tree of this script; choose another N6230_MAIN_WORK" >&2; exit 1; }
  rm -rf "$work"
fi
git clone -q --no-checkout "$src" "$work"
touch "$work/$mark"
git -C "$work" -c advice.detachedHead=false checkout -q --detach "$pin"
git -C "$work" apply --unidiff-zero "$here/n6230.patch"
mkdir -p "$work/support/n6230"
cp "$here/support/n6230/n6230.h" "$here/support/n6230/n6230.cpp" "$work/support/n6230/"
# shared with n6230ctl and the monitor
for f in files platform status; do cp "$here/../common/n6230_$f.h" "$work/support/n6230/"; done
make -C "$work" -s -j"$(nproc)"
mkdir -p "$out"
cp "$work/bin/MiSTer" "$out/MiSTer_6230"
ls -l "$out/MiSTer_6230"
