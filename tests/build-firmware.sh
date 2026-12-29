#!/bin/sh
# Build a minimal firmware with the module, to check the code that needs Zephyr.
# Usage: tests/build-firmware.sh REPOSITORY REVISION [studio]
# With "studio", the parameters can be changed over Studio RPC. This needs a ZMK with the
# custom Studio RPC protocol, such as cormoran/zmk, and adds zmk-feature-custom-settings.
# It also runs tests/studio, which changes the parameters in a firmware for the build host.
# Needs west and the Zephyr SDK, for example from the zmkfirmware/zmk-build-arm image.
# WORKSPACE sets the directory for ZMK and the build, build/firmware by default. It must
# not be inside another west workspace.
set -eu
if [ $# -lt 2 ] || [ $# -gt 3 ] || [ "${3:-studio}" != studio ]; then
    echo "Usage: $0 REPOSITORY REVISION [studio], for example zmkfirmware/zmk main" >&2
    exit 2
fi
repository=$1
revision=$2
studio=${3:-}
module=$(cd "$(dirname "$0")/.." && pwd)
root=${WORKSPACE:-$module/build/firmware}
mkdir -p "$root"
root=$(cd "$root" && pwd)
workspace=$root/$repository
build=$workspace/build${studio:+-$studio}

# Check out a revision of a GitHub repository into $root.
checkout() {
    mkdir -p "$root/$1"
    cd "$root/$1"
    git init -q
    git fetch -q --depth 1 "https://github.com/$1" "$2"
    git checkout -q --detach FETCH_HEAD
    echo "Building with $1 $(git rev-parse HEAD)"
}

modules=$module
if [ -n "$studio" ]; then
    checkout cormoran/zmk-feature-custom-settings main
    modules="$modules;$PWD"
fi
checkout "$repository" "$revision"

[ -d .west ] || west init -l app
west update --narrow --fetch-opt=--filter=tree:0
west build -p always -s app -d "$build" -b xiao_ble//zmk ${studio:+-S studio-rpc-usb-uart} -- \
    -DZephyr_DIR="$workspace/zephyr/share/zephyr-package/cmake" \
    -DZMK_CONFIG="$module/tests/firmware" \
    -DZMK_EXTRA_MODULES="$modules" \
    ${studio:+-DEXTRA_CONF_FILE="$module/tests/firmware/studio.conf"} \
    -DSHIELD=tester_xiao

# The keymap refers to the behavior by name, so a missing one does not fail the link.
for source in "$module"/src/*.c; do
    object=$(basename "$source").obj
    if [ -z "$studio" ] && [ "$object" = studio_settings.c.obj ]; then
        continue
    fi
    if [ -z "$(find "$build" -name "$object")" ]; then
        echo "$source was not built" >&2
        exit 1
    fi
done

if [ -n "$studio" ]; then
    west build -p always -s app -d "$workspace/build-test" -b native_sim//zmk_test_mock -- \
        -DZephyr_DIR="$workspace/zephyr/share/zephyr-package/cmake" \
        -DZMK_CONFIG="$module/tests/studio" \
        -DZMK_EXTRA_MODULES="$modules;$module/tests/studio"
    timeout 60 "$workspace/build-test/zephyr/zmk.exe" | tee "$workspace/build-test/output.log"
    grep -q '^studio test: ok' "$workspace/build-test/output.log"
fi
