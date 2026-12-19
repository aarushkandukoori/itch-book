#!/bin/sh
# Full run from scratch. Takes under a minute.
set -e
cd "$(dirname "$0")"
[ -d .venv ] || python3 -m venv .venv
.venv/bin/pip install -q -r requirements.txt
[ -f data/raw/itch_head.gz ] || sh download.sh
clang++ -std=c++20 -O2 -Wall -Wextra -o itch_book src/itch.cpp
mkdir -p results figures
# first 120 MB of the decompressed stream, about 4.07 million messages
feed() { gzip -dc data/raw/itch_head.gz 2>/dev/null | head -c 120000000; }
feed | ./itch_book verify
feed | ./itch_book dev
feed | ./itch_book holdout     # the holdout is run once, after everything above is fixed
.venv/bin/python src/analysis.py
.venv/bin/python -m pytest -q tests
