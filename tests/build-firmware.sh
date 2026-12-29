#!/bin/sh
# Build a minimal firmware with the module, to check the code that needs Zephyr.
# Usage: tests/build-firmware.sh REPOSITORY REVISION
# Needs west and the Zephyr SDK, for example from the zmkfirmware/zmk-build-arm image.
# WORKSPACE sets the directory for ZMK and the build, build/firmware by default. It must
# not be inside another west workspace.
set -eu
if [ $# -ne 2 ]; then
    echo "Usage: $0 REPOSITORY REVISION, for example zmkfirmware/zmk main" >&2
    exit 2
fi
repository=$1
revision=$2
module=$(cd "$(dirname "$0")/.." && pwd)
root=${WORKSPACE:-$module/build/firmware}
mkdir -p "$root"
workspace=$(cd "$root" && pwd)/$repository
build=$workspace/build

mkdir -p "$workspace"
cd "$workspace"
git init -q
git fetch -q --depth 1 "https://github.com/$repository" "$revision"
git checkout -q --detach FETCH_HEAD
echo "Building with $repository $(git rev-parse HEAD)"

[ -d .west ] || west init -l app
west update --narrow --fetch-opt=--filter=tree:0
west build -p always -s app -d "$build" -b xiao_ble//zmk -- \
    -DZephyr_DIR="$workspace/zephyr/share/zephyr-package/cmake" \
    -DZMK_CONFIG="$module/tests/firmware" \
    -DZMK_EXTRA_MODULES="$module" \
    -DSHIELD=tester_xiao

# The keymap refers to the behavior by name, so a missing one does not fail the link.
for source in "$module"/src/*.c; do
    object=$(basename "$source").obj
    if [ -z "$(find "$build" -name "$object")" ]; then
        echo "$source was not built" >&2
        exit 1
    fi
done
