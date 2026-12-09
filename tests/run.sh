#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CXX:-g++}" -std=c++17 -O2 -Wall -Wextra -Werror -pedantic render.cpp -o "$tmp/strict"
python3 tests/test_cli.py "$tmp/strict"
"${CXX:-g++}" -std=c++17 -O1 -g -Wall -Wextra -Werror -pedantic -fsanitize=undefined -fno-sanitize-recover=all render.cpp -o "$tmp/ubsan"
python3 tests/test_cli.py "$tmp/ubsan"
