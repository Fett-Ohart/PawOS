#!/bin/bash
# Tests the parts that read what comes from the forum, with the compiler's checks for bad memory use
cd "$(dirname "$0")" && out=$(mktemp -d) && trap 'rm -rf "$out"' EXIT
gcc -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover -o "$out/t" test.c ../core/json.c ../core/words.c && "$out/t" "$@"
