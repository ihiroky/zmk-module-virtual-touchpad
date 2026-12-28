#!/bin/sh
# Test the gesture logic on the build host.
set -e
cd "$(dirname "$0")"
mkdir -p ../build
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -o ../build/gesture_test gesture_test.c ../src/gesture.c -lm
../build/gesture_test "$@"
