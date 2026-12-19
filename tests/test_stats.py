import subprocess
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))
from stats import hist_percentile, share_above  # noqa: E402


def test_percentile_small_case():
    ticks, counts = [0, 1, 2], [50, 40, 10]
    assert hist_percentile(ticks, counts, 0.5) == 0
    assert hist_percentile(ticks, counts, 0.9) == 1
    assert hist_percentile(ticks, counts, 0.99) == 2
    assert hist_percentile(ticks, counts, 1.0) == 2


def test_percentile_ignores_input_order():
    assert hist_percentile([2, 0, 1], [10, 50, 40], 0.9) == 1


def test_percentile_matches_numpy_on_expanded_sample():
    rng = np.random.default_rng(0)
    ticks = np.arange(30)
    counts = rng.integers(1, 100, size=30)
    sample = np.repeat(ticks, counts)
    for q in [0.5, 0.9, 0.99, 0.999]:
        assert hist_percentile(ticks, counts, q) == np.quantile(sample, q, method="inverted_cdf")


def test_share_above():
    assert share_above([0, 1, 2], [50, 40, 10], 0) == 0.5
    assert share_above([0, 1, 2], [50, 40, 10], 2) == 0.0


def test_cpp_book_invariants(tmp_path):
    exe = tmp_path / "test_book"
    subprocess.run(["clang++", "-std=c++20", "-O1", "-o", str(exe), str(ROOT / "tests" / "test_book.cpp")], check=True)
    out = subprocess.run([str(exe)], capture_output=True, text=True)
    assert out.returncode == 0, out.stdout
    assert "0 failures" in out.stdout
