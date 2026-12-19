#!/bin/sh
# Fetch only the first 50 MB of the compressed 30 Dec 2019 file (the full file is 3.5 GB).
# --max-filesize makes curl stop if the server ignores the range and starts sending the whole file.
set -e
mkdir -p data/raw
curl -sf --max-filesize 60000000 -r 0-49999999 "https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/12302019.NASDAQ_ITCH50.gz" -o data/raw/itch_head.gz
ls -l data/raw/itch_head.gz
