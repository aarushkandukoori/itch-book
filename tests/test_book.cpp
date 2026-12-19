// Checks the order book on small cases with known answers and on random message streams.
#include <cstdio>
#include <map>
#include <random>
#include "../src/book.hpp"

static int failures = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

template <class B> void known_case() {
    OrderTable t(100); std::vector<B> b(4);
    apply(Event{'A', 'B', 1, 10, 1000, 1, 0}, t, b.data());   // bid 10 @ 1000
    apply(Event{'A', 'B', 1, 5, 1010, 2, 0}, t, b.data());    // bid 5 @ 1010
    apply(Event{'A', 'S', 1, 7, 1020, 3, 0}, t, b.data());    // ask 7 @ 1020
    apply(Event{'A', 'B', 1, 4, 1010, 4, 0}, t, b.data());    // bid 4 @ 1010 (same level)
    CHECK(b[1].bid.best().price == 1010 && b[1].bid.best().shares == 9);
    CHECK(b[1].ask.best().price == 1020 && b[1].ask.best().shares == 7);
    apply(Event{'E', 0, 1, 3, 0, 2, 0}, t, b.data());         // execute 3 of order 2
    CHECK(b[1].bid.best().shares == 6);
    apply(Event{'X', 0, 1, 2, 0, 2, 0}, t, b.data());         // cancel the last 2 of order 2, so it is gone
    CHECK(b[1].bid.best().shares == 4);
    apply(Event{'D', 0, 1, 0, 0, 4, 0}, t, b.data());         // delete order 4
    CHECK(b[1].bid.best().price == 1000 && b[1].bid.best().shares == 10);   // level 1010 is gone
    apply(Event{'U', 0, 1, 6, 1030, 3, 9}, t, b.data());      // replace ask: new ref, new price, new size
    CHECK(b[1].ask.best().price == 1030 && b[1].ask.best().shares == 6);
    CHECK(b[1].ask.size() == 1);
    CHECK(t.bad == 0);
    apply(Event{'D', 0, 1, 0, 0, 77, 0}, t, b.data());        // unknown order is counted, book unchanged
    CHECK(t.bad == 1 && b[1].bid.best().shares == 10);
    CHECK(b[2].bid.best().price == 0 && b[2].ask.best().price == 0);      // other stock untouched
}

// strictly sorted best first, no empty levels
template <class S, bool Bid> bool level_ok(const S& s) {
    auto v = s.all();
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i].shares == 0) return false;
        if (i && (Bid ? v[i - 1].price <= v[i].price : v[i - 1].price >= v[i].price)) return false;
    }
    return true;
}

void random_stream() {
    std::mt19937_64 rng(7);
    OrderTable t1(60000), t2(60000);
    const int L = 3;
    std::vector<MapBook> mb(L); std::vector<FlatBook> fb(L);
    struct Live { uint64_t ref; uint16_t loc; char side; uint32_t price, shares; };
    std::vector<Live> live;
    std::map<uint32_t, uint32_t> want[L][2];       // reference answer: price -> shares
    uint64_t next = 1;
    for (int step = 0; step < 50000; step++) {
        int r = rng() % 10;
        Event e{};
        if (live.empty() || r < 4) {
            e = Event{'A', (rng() & 1) ? 'B' : 'S', uint16_t(rng() % L), uint32_t(1 + rng() % 500),
                      uint32_t(9990 + rng() % 21), next++, 0};
            live.push_back({e.ref, e.locate, e.side, e.price, e.shares});
            want[e.locate][e.side == 'S'][e.price] += e.shares;
        } else {
            size_t k = rng() % live.size();
            Live& o = live[k];
            auto& w = want[o.loc][o.side == 'S'];
            if (r < 6) {                                   // partial execution or cancel
                uint32_t n = 1 + rng() % o.shares;
                e = Event{(r == 4) ? 'E' : 'X', 0, o.loc, n, 0, o.ref, 0};
                if ((w[o.price] -= n) == 0) w.erase(o.price);
                o.shares -= n;
                if (o.shares == 0) { live[k] = live.back(); live.pop_back(); }
            } else if (r < 8) {                            // delete
                e = Event{'D', 0, o.loc, 0, 0, o.ref, 0};
                if ((w[o.price] -= o.shares) == 0) w.erase(o.price);
                live[k] = live.back(); live.pop_back();
            } else {                                       // replace
                e = Event{'U', 0, o.loc, uint32_t(1 + rng() % 500), uint32_t(9990 + rng() % 21), o.ref, next++};
                if ((w[o.price] -= o.shares) == 0) w.erase(o.price);
                w[e.price] += e.shares;
                Live n{e.ref2, o.loc, o.side, e.price, e.shares};
                live[k] = n;
            }
        }
        apply(e, t1, mb.data()); apply(e, t2, fb.data());
        if (step % 500 == 0 || step > 49990) {
            for (int l = 0; l < L; l++) for (int s = 0; s < 2; s++) {
                // reference levels, best first: bids high to low, asks low to high
                std::vector<Level> ref;
                for (auto& kv : want[l][s]) ref.push_back({kv.first, kv.second});
                if (s == 0) std::reverse(ref.begin(), ref.end());
                auto a = s ? mb[l].ask.all() : mb[l].bid.all();
                auto b = s ? fb[l].ask.all() : fb[l].bid.all();
                bool same = a.size() == ref.size() && b.size() == ref.size();
                for (size_t i = 0; same && i < ref.size(); i++)
                    same = a[i].price == ref[i].price && a[i].shares == ref[i].shares &&
                           b[i].price == ref[i].price && b[i].shares == ref[i].shares;
                CHECK(same);
                CHECK((s ? level_ok<MapSide<false>, false>(mb[l].ask) : level_ok<MapSide<true>, true>(mb[l].bid)));
                CHECK((s ? level_ok<FlatSide<false>, false>(fb[l].ask) : level_ok<FlatSide<true>, true>(fb[l].bid)));
            }
        }
    }
    uint64_t level_sum = 0, order_sum = 0;                  // total shares in levels = total shares in live orders
    for (int l = 0; l < L; l++) for (int s = 0; s < 2; s++)
        for (auto& x : (s ? fb[l].ask.all() : fb[l].bid.all())) level_sum += x.shares;
    for (auto& o : live) order_sum += o.shares;
    CHECK(level_sum == order_sum);
    CHECK(t1.bad == 0 && t2.bad == 0);
}

int main() {
    known_case<MapBook>();
    known_case<FlatBook>();
    random_stream();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
