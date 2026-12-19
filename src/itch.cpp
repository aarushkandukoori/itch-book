// Reads ITCH 5.0 from stdin, rebuilds order books, checks them, and times two designs.
// usage: gzip -dc file.gz | ./itch_book verify|dev|holdout
#include <mach/mach_time.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include "book.hpp"

static uint64_t be(const unsigned char* p, int n) {
    uint64_t x = 0;
    for (int i = 0; i < n; i++) x = (x << 8) | p[i];
    return x;
}

struct Summary {
    uint64_t messages = 0, by_type[256] = {0};
    uint64_t last_ts = 0;
};

static std::vector<Event> read_events(Summary& sm) {
    std::vector<Event> ev;
    ev.reserve(5000000);
    std::vector<unsigned char> buf(1 << 22);
    size_t have = 0;
    for (;;) {
        size_t got = fread(buf.data() + have, 1, buf.size() - have, stdin);
        have += got;
        size_t i = 0;
        while (have - i >= 2) {
            size_t n = be(&buf[i], 2);
            if (have - i < 2 + n) break;
            const unsigned char* m = &buf[i + 2];
            char t = m[0];
            sm.messages++; sm.by_type[(unsigned char)t]++;
            sm.last_ts = be(m + 5, 6);
            Event e{};
            e.type = t; e.locate = be(m + 1, 2);
            if (t == 'A' || t == 'F') {
                e.type = 'A'; e.ref = be(m + 11, 8); e.side = m[19];
                e.shares = be(m + 20, 4); e.price = be(m + 32, 4);
                ev.push_back(e);
            } else if (t == 'E' || t == 'C' || t == 'X') {
                e.ref = be(m + 11, 8); e.shares = be(m + 19, 4); ev.push_back(e);
            } else if (t == 'D') {
                e.ref = be(m + 11, 8); ev.push_back(e);
            } else if (t == 'U') {
                e.ref = be(m + 11, 8); e.ref2 = be(m + 19, 8);
                e.shares = be(m + 27, 4); e.price = be(m + 31, 4); ev.push_back(e);
            }
            i += 2 + n;
        }
        if (got == 0) break;                    // end of stream (cut file ends mid message)
        memmove(buf.data(), buf.data() + i, have - i);
        have -= i;
    }
    return ev;
}

static int cls(char t) { return t == 'A' ? 0 : (t == 'U' ? 2 : 1); }   // add, remove, replace

struct Hists { std::vector<uint32_t> h[4]; Hists() { for (auto& x : h) x.assign(65536, 0); } };

static double tick_ns() {
    mach_timebase_info_data_t tb; mach_timebase_info(&tb);
    return double(tb.numer) / tb.denom;
}

template <class B>
static std::vector<B>& books_of() { static std::vector<B> b(65536); return b; }
template <class B> static void reset_books() { auto& b = books_of<B>(); for (auto& x : b) x = B(); }

// replay events [0, lo) untimed, then [lo, hi) with a timer around every event
template <class B>
static uint64_t run_timed(const std::vector<Event>& ev, OrderTable& t, size_t lo, size_t hi, Hists& H) {
    t.clear(); reset_books<B>();
    B* b = books_of<B>().data();
    uint64_t sink = 0;
    for (size_t i = 0; i < lo; i++) sink += apply(ev[i], t, b);
    for (size_t i = lo; i < hi; i++) {
        uint64_t t0 = mach_absolute_time();
        sink += apply(ev[i], t, b);
        uint64_t d = mach_absolute_time() - t0;
        H.h[cls(ev[i].type)][d > 65535 ? 65535 : d]++;
    }
    return sink;
}

// same segment, one timer around the whole segment (no per-event timer cost)
template <class B>
static double run_bulk(const std::vector<Event>& ev, OrderTable& t, size_t lo, size_t hi, uint64_t& sink, Hists& H) {
    t.clear(); reset_books<B>();
    B* b = books_of<B>().data();
    for (size_t i = 0; i < lo; i++) sink += apply(ev[i], t, b);
    uint64_t t0 = mach_absolute_time();
    const size_t batch = 100;     // class 3: time per batch of 100 events, finer than one timer tick
    uint64_t tb = t0;
    for (size_t i = lo; i < hi; i++) {
        sink += apply(ev[i], t, b);
        if ((i - lo + 1) % batch == 0) {
            uint64_t now = mach_absolute_time();
            H.h[3][now - tb > 65535 ? 65535 : now - tb]++;
            tb = now;
        }
    }
    uint64_t d = mach_absolute_time() - t0;
    return d * tick_ns() / double(hi - lo);
}

static void verify(const std::vector<Event>& ev, uint64_t n_orders, const Summary& sm) {
    OrderTable t1(n_orders), t2(n_orders);
    std::vector<MapBook> mb(65536); std::vector<FlatBook> fb(65536);
    uint64_t mismatch = 0, crossed = 0, nonempty_checks = 0, max_bid = 0, max_ask = 0;
    double sum_levels = 0;
    std::vector<uint64_t> rank(51, 0);   // rank 50 means 50 or more levels better
    std::vector<char> seen(65536, 0);
    for (const Event& e : ev) {
        // which level is about to change (for the depth statistic)
        uint16_t loc = e.locate; char side = e.side; uint32_t price = e.price;
        if (e.type != 'A') {
            Slot* s = t2.find(e.ref);
            if (s && s->shares) { loc = s->locate; side = s->side; price = s->price; }
        }
        size_t r = side == 'B' ? fb[loc].bid.better_than(price) : fb[loc].ask.better_than(price);
        rank[r > 50 ? 50 : r]++;
        apply(e, t1, mb.data());
        apply(e, t2, fb.data());
        Level a = mb[loc].bid.best(), b = fb[loc].bid.best(), c = mb[loc].ask.best(), d = fb[loc].ask.best();
        if (a.price != b.price || a.shares != b.shares || c.price != d.price || c.shares != d.shares) mismatch++;
        if (a.price && c.price) { nonempty_checks++; if (a.price >= c.price) crossed++; }
        seen[loc] = 1;
        sum_levels += fb[loc].bid.size() + fb[loc].ask.size();
        max_bid = std::max<uint64_t>(max_bid, fb[loc].bid.size());
        max_ask = std::max<uint64_t>(max_ask, fb[loc].ask.size());
    }
    // full state equal, and level shares equal the shares of live orders
    uint64_t state_diff = 0, level_sum = 0, order_sum = 0, zero_levels = 0;
    for (int l = 0; l < 65536; l++) {
        for (int s = 0; s < 2; s++) {
            auto x = s ? mb[l].ask.all() : mb[l].bid.all();
            auto y = s ? fb[l].ask.all() : fb[l].bid.all();
            if (x.size() != y.size()) { state_diff++; continue; }
            for (size_t i = 0; i < x.size(); i++) {
                if (x[i].price != y[i].price || x[i].shares != y[i].shares) state_diff++;
                if (x[i].shares == 0) zero_levels++;
                level_sum += x[i].shares;
            }
        }
    }
    for (auto& s : t1.slots) order_sum += s.shares;
    int n_stocks = 0; for (char c : seen) n_stocks += c;
    FILE* f = fopen("results/data_summary.json", "w");
    fprintf(f, "{\n  \"messages\": %llu,\n  \"book_events\": %zu,\n  \"adds\": %llu,\n  \"replaces\": %llu,\n",
            (unsigned long long)sm.messages, ev.size(), (unsigned long long)sm.by_type['A'] + sm.by_type['F'],
            (unsigned long long)sm.by_type['U']);
    fprintf(f, "  \"removes\": %llu,\n  \"last_timestamp_hours_after_midnight\": %.4f,\n  \"stocks_touched\": %d,\n",
            (unsigned long long)(sm.by_type['E'] + sm.by_type['C'] + sm.by_type['X'] + sm.by_type['D']),
            sm.last_ts / 3.6e12, n_stocks);
    fprintf(f, "  \"unknown_order_messages\": %llu,\n  \"top_of_book_mismatches\": %llu,\n  \"final_state_differences\": %llu,\n",
            (unsigned long long)t1.bad, (unsigned long long)mismatch, (unsigned long long)state_diff);
    fprintf(f, "  \"level_shares_minus_order_shares\": %lld,\n  \"zero_share_levels\": %llu,\n",
            (long long)level_sum - (long long)order_sum, (unsigned long long)zero_levels);
    fprintf(f, "  \"events_with_both_sides\": %llu,\n  \"crossed_or_locked_after_event\": %llu,\n",
            (unsigned long long)nonempty_checks, (unsigned long long)crossed);
    fprintf(f, "  \"mean_levels_in_touched_book\": %.2f,\n  \"max_bid_levels\": %llu,\n  \"max_ask_levels\": %llu\n}\n",
            sum_levels / ev.size(), (unsigned long long)max_bid, (unsigned long long)max_ask);
    fclose(f);
    f = fopen("results/level_rank.csv", "w");
    fprintf(f, "rank,count\n");
    for (int i = 0; i <= 50; i++) fprintf(f, "%d,%llu\n", i, (unsigned long long)rank[i]);
    fclose(f);
    printf("verify: mismatches %llu, state diffs %llu, unknown %llu\n", (unsigned long long)mismatch,
           (unsigned long long)state_diff, (unsigned long long)t1.bad);
}

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "verify";
    Summary sm;
    std::vector<Event> ev = read_events(sm);
    uint64_t n_orders = 0;
    for (auto& e : ev) n_orders += (e.type == 'A' || e.type == 'U');
    printf("read %llu messages, %zu book events\n", (unsigned long long)sm.messages, ev.size());
    if (mode == "verify") { verify(ev, n_orders, sm); return 0; }

    size_t split = size_t(ev.size() * 0.7);
    size_t lo = mode == "dev" ? 0 : split, hi = mode == "dev" ? split : ev.size();
    const int reps = 7;
    OrderTable t(n_orders);
    std::string out = "results/hist_" + mode + ".csv", out2 = "results/runs_" + mode + ".csv";
    FILE* fh = fopen(out.c_str(), "w"); FILE* fr = fopen(out2.c_str(), "w");
    fprintf(fh, "design,rep,class,ticks,count\n");
    fprintf(fr, "design,rep,events,tick_ns,bulk_ns_per_event\n");
    const char* names[4] = {"add", "remove", "replace", "batch100"};
    uint64_t sink = 0;
    for (int rep = 0; rep < reps; rep++) {
        for (int k = 0; k < 3; k++) {          // order alternates so neither design always goes first
            int which = (rep % 2) ? 2 - k : k; // 0 map, 1 flat, 2 timer baseline
            Hists H; double bulk = 0; const char* name;
            if (which == 0) { sink += run_timed<MapBook>(ev, t, lo, hi, H); bulk = run_bulk<MapBook>(ev, t, lo, hi, sink, H); name = "map"; }
            else if (which == 1) { sink += run_timed<FlatBook>(ev, t, lo, hi, H); bulk = run_bulk<FlatBook>(ev, t, lo, hi, sink, H); name = "flat"; }
            else {
                name = "timer_only";            // two clock reads around nothing
                for (size_t i = lo; i < hi; i++) {
                    uint64_t t0 = mach_absolute_time();
                    uint64_t d = mach_absolute_time() - t0;
                    H.h[cls(ev[i].type)][d > 65535 ? 65535 : d]++;
                }
            }
            for (int c = 0; c < 4; c++)
                for (int x = 0; x < 65536; x++)
                    if (H.h[c][x]) fprintf(fh, "%s,%d,%s,%d,%u\n", name, rep, names[c], x, H.h[c][x]);
            fprintf(fr, "%s,%d,%zu,%.4f,%.3f\n", name, rep, hi - lo, tick_ns(), bulk);
        }
    }
    fclose(fh); fclose(fr);
    printf("%s done, sink %llu\n", mode.c_str(), (unsigned long long)sink);
    return 0;
}
