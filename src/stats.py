import numpy as np


def hist_percentile(ticks, counts, q):
    """Smallest tick value v such that at least a share q of the events are <= v."""
    ticks, counts = np.asarray(ticks), np.asarray(counts)
    order = np.argsort(ticks)
    ticks, counts = ticks[order], counts[order]
    need = int(np.ceil(q * counts.sum()))
    return ticks[np.searchsorted(np.cumsum(counts), need)]


def share_above(ticks, counts, t):
    """Share of events with a tick value strictly above t."""
    ticks, counts = np.asarray(ticks), np.asarray(counts)
    return counts[ticks > t].sum() / counts.sum()
