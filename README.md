# Order book rebuild from NASDAQ ITCH 5.0

Question: when rebuilding a limit order book from ITCH messages, is a sorted array of price levels faster than a `std::map`?

## Data
First 120 MB (4,071,416 messages, 04:00 to about 08:53 ET) of the public NASDAQ sample file for 30 Dec 2019, from emi.nasdaq.com. `download.sh` fetches only the first 50 MB of the 3.5 GB file. I found no licence or terms there, so the data is not in this repo.

## Method
C++20 replays add, execute, cancel, delete and replace messages for 7,537 stocks. Both designs share one order table and differ only in the price levels: a `std::map`, or a sorted array with the best price last. Each event is timed and the top of book is read after it. 7 runs each, alternating.

- Both designs match after every event and in the final book. Level shares equal live order shares.
- Replay is causal: an event uses only earlier messages.
- The last 30% of events is a holdout segment (earlier events replayed untimed). Nothing was tuned on it.

## Result
Apple M4, 24 GB, macOS, clang `-O2`, shared laptop busy with other jobs, no core pinning. Timings shift by several percent between reruns.

| segment | design | ns per event, median of 7 (range) | p99 (ns) | p99.9 (ns) |
|---|---|---|---|---|
| dev | map | 49.0 (46.5-68.0) | 333.3 | 666.7 |
| dev | flat | 39.7 (35.8-42.0) | 333.3 | 583.3 |
| holdout | map | 62.9 (60.8-70.3) | 416.7 | 875.0 |
| holdout | flat | 49.5 (47.5-56.8) | 333.3 | 750.0 |

The array is about 1.25 times faster on average (1.23 dev, 1.27 holdout). Per-event p99 and p99.9 differ by at most three timer ticks, too coarse to call. Events over 1 microsecond are about twice as common with the map (0.035% against 0.016% in dev, 0.069% against 0.036% in holdout), perhaps from memory allocation. 83% of events touch one of the three best price levels, so the array stays cheap.

![](figures/latency_ccdf.png)
![](figures/level_rank.png)

## What could be wrong
- The timer ticks every 41.7 ns, so percentiles are coarse; the average is timed over whole segments.
- Pre-market books are shallow (mean 20.6 levels); deep books may favour the map. One machine, one morning.
- The size of the gap depends on details like the allocator and the order table; 1.25 is for this code only.
- 5 of 3.7 million events leave a locked or crossed book, which is in the feed.

## Run
`./run.sh` (under a minute; needs clang++, curl, Python 3). Numbers are in `results/`.
