// Order book with two ways to store price levels. Everything else is shared.
#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

struct Event {            // one ITCH message that changes the book
    char type;            // A add, E/C execute, X cancel, D delete, U replace
    char side;            // 'B' or 'S' (only used by A and U)
    uint16_t locate;      // stock id
    uint32_t shares;
    uint32_t price;       // in 1/10000 dollar
    uint64_t ref;         // order reference number
    uint64_t ref2;        // new reference number (U only)
};

struct Slot {             // one order in the shared order table
    uint64_t ref = 0;     // 0 means empty
    uint32_t price = 0;
    uint32_t shares = 0;  // 0 means the order is gone
    uint16_t locate = 0;
    char side = 0;
};

struct OrderTable {       // open addressing, never deletes, sized once
    std::vector<Slot> slots;
    uint64_t mask = 0;
    uint64_t bad = 0;     // messages that named an order we do not have
    explicit OrderTable(uint64_t n_orders) {
        uint64_t cap = 16;
        while (cap < 2 * n_orders) cap *= 2;
        slots.assign(cap, Slot{});
        mask = cap - 1;
    }
    void clear() { std::fill(slots.begin(), slots.end(), Slot{}); bad = 0; }
    uint64_t h(uint64_t ref) const { return ((ref * 0x9E3779B97F4A7C15ull) >> 20) & mask; }
    void insert(uint64_t ref, uint16_t loc, char side, uint32_t price, uint32_t shares) {
        uint64_t i = h(ref);
        while (slots[i].ref != 0) i = (i + 1) & mask;
        slots[i] = Slot{ref, price, shares, loc, side};
    }
    Slot* find(uint64_t ref) {
        uint64_t i = h(ref);
        while (slots[i].ref != 0) {
            if (slots[i].ref == ref) return &slots[i];
            i = (i + 1) & mask;
        }
        return nullptr;
    }
};

struct Level { uint32_t price; uint32_t shares; };

// Design 1: one std::map per side. Best price is the first element.
template <bool Bid> struct MapSide {
    using Cmp = std::conditional_t<Bid, std::greater<uint32_t>, std::less<uint32_t>>;
    std::map<uint32_t, uint32_t, Cmp> m;
    void add(uint32_t p, uint32_t s) { m[p] += s; }
    void sub(uint32_t p, uint32_t s) {
        auto it = m.find(p);
        if (it->second <= s) m.erase(it); else it->second -= s;
    }
    Level best() const { return m.empty() ? Level{0, 0} : Level{m.begin()->first, m.begin()->second}; }
    size_t size() const { return m.size(); }
    std::vector<Level> all() const {   // best first
        std::vector<Level> out;
        for (auto& kv : m) out.push_back({kv.first, kv.second});
        return out;
    }
};

// Design 2: one sorted contiguous array per side. Best price is the LAST element,
// so most inserts and removals (near the top of the book) move very few elements.
template <bool Bid> struct FlatSide {
    std::vector<Level> v;
    static bool before(uint32_t a, uint32_t b) { return Bid ? a < b : a > b; }
    auto lower(uint32_t p) {
        return std::lower_bound(v.begin(), v.end(), p,
                                [](const Level& l, uint32_t x) { return before(l.price, x); });
    }
    void add(uint32_t p, uint32_t s) {
        auto it = lower(p);
        if (it != v.end() && it->price == p) it->shares += s;
        else v.insert(it, Level{p, s});
    }
    void sub(uint32_t p, uint32_t s) {
        auto it = lower(p);
        if (it->shares <= s) v.erase(it); else it->shares -= s;
    }
    Level best() const { return v.empty() ? Level{0, 0} : v.back(); }
    size_t size() const { return v.size(); }
    size_t better_than(uint32_t p) {   // how many levels are strictly better than p
        auto it = lower(p);
        if (it != v.end() && it->price == p) ++it;
        return v.end() - it;
    }
    std::vector<Level> all() const { return std::vector<Level>(v.rbegin(), v.rend()); }
};

template <template <bool> class Side> struct Book {
    Side<true> bid;
    Side<false> ask;
    void add(char side, uint32_t p, uint32_t s) { if (side == 'B') bid.add(p, s); else ask.add(p, s); }
    void sub(char side, uint32_t p, uint32_t s) { if (side == 'B') bid.sub(p, s); else ask.sub(p, s); }
};
using MapBook = Book<MapSide>;
using FlatBook = Book<FlatSide>;

// Apply one event. Returns the best bid and ask of that stock afterwards,
// so the work cannot be optimised away and top of book is part of the job.
template <class B>
inline uint64_t apply(const Event& e, OrderTable& t, B* books) {
    uint16_t loc = e.locate;
    switch (e.type) {
    case 'A':
        t.insert(e.ref, loc, e.side, e.price, e.shares);
        books[loc].add(e.side, e.price, e.shares);
        break;
    case 'E': case 'C': case 'X': case 'D': {
        Slot* s = t.find(e.ref);
        if (!s || s->shares == 0) { t.bad++; break; }
        uint32_t n = (e.type == 'D') ? s->shares : std::min(e.shares, s->shares);
        books[s->locate].sub(s->side, s->price, n);
        s->shares -= n;
        loc = s->locate;
        break;
    }
    case 'U': {
        Slot* s = t.find(e.ref);
        if (!s || s->shares == 0) { t.bad++; break; }
        books[s->locate].sub(s->side, s->price, s->shares);
        s->shares = 0;
        loc = s->locate;
        char side = s->side;
        t.insert(e.ref2, loc, side, e.price, e.shares);
        books[loc].add(side, e.price, e.shares);
        break;
    }
    }
    return uint64_t(books[loc].bid.best().price) + books[loc].ask.best().price;
}
