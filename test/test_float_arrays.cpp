/*!
 * @file test_float_arrays.cpp
 * @brief Checks for the bulk paths of `fp32` / `fp64` arrays, in both directions.
 *
 * Long arrays are copied in blocks with vector instructions, chosen by length, by
 * alignment and by the CPU. The tests go across every such border and compare with
 * a plain loop over the elements. All values are built and compared as integers.
 *
 * SPDX-License-Identifier: MIT
 */

#include "sofab/sofab.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, what) do { \
    ++g_checks; \
    if (!(cond)) { ++g_failures; std::printf("FAIL: %s (line %d)\n", what, __LINE__); } \
} while (0)

using Bytes = std::vector<uint8_t>;

template <typename F>
using Bits = std::conditional_t<sizeof(F) == 4, uint32_t, uint64_t>;

template <typename F>
static constexpr Bits<F> kNan = sizeof(F) == 4 ? Bits<F>(0x7FC00000u) : Bits<F>(0x7FF8000000000000ull);
template <typename F>
static constexpr Bits<F> kInf = sizeof(F) == 4 ? Bits<F>(0x7F800000u) : Bits<F>(0x7FF0000000000000ull);
template <typename F>
static constexpr Bits<F> kSign = Bits<F>(1) << (8 * sizeof(F) - 1);

/* Every kind of value that is not a NaN, the ones next to it first. */
template <typename F>
static Bits<F> plainValue(size_t i)
{
    const std::array<Bits<F>, 9> v{kInf<F>, kSign<F> | kInf<F>, kInf<F> - 1, kSign<F> | (kInf<F> - 1),
                                   kSign<F>, 0, 1, kSign<F> | 1, static_cast<Bits<F>>(0x3F9E0651u + i)};
    return v[i % v.size()];
}

/* NaNs of both signs, quiet and signaling, that are not the canonical one. */
template <typename F>
static Bits<F> oddNan(size_t i)
{
    const std::array<Bits<F>, 4> v{kInf<F> + 1, kSign<F> | (kInf<F> + 1), kSign<F> | kNan<F>, ~Bits<F>(0)};
    return v[i % v.size()];
}

template <typename F>
static void putElement(uint8_t *p, Bits<F> bits)
{
    for (size_t i = 0; i < sizeof bits; ++i) p[i] = static_cast<uint8_t>(bits >> (8 * i));
}

/* --- encode --- */

using Copy = void (*)(uint8_t *, const uint8_t *, size_t) noexcept;

/* One array of `n` elements with a NaN at each of `nans`, written `shift` bytes into
 * an aligned buffer. The bytes around the payload have to stay as they are. */
template <typename F>
static bool copies(Copy copy, size_t n, size_t shift, const std::vector<size_t> &nans)
{
    constexpr size_t PAD = 64;
    std::vector<F> in(n);
    std::vector<Bits<F>> bits(n);
    for (size_t i = 0; i < n; ++i) bits[i] = plainValue<F>(i);
    for (size_t at : nans) bits[at] = oddNan<F>(at);
    std::memcpy(static_cast<void *>(in.data()), bits.data(), n * sizeof(F));

    alignas(64) static uint8_t got[3 * PAD + 1300 * sizeof(double)];
    const size_t len = n * sizeof(F), total = PAD + shift + len + PAD;
    Bytes want(total, 0xA5);
    for (size_t at : nans) bits[at] = kNan<F>;
    for (size_t i = 0; i < n; ++i) putElement<F>(want.data() + PAD + shift + i * sizeof(F), bits[i]);

    std::memset(got, 0xA5, total);
    copy(got + PAD + shift, reinterpret_cast<const uint8_t *>(in.data()), len);
    return std::memcmp(got, want.data(), total) == 0;
}

template <typename F>
static void copyIsRight(Copy copy, size_t least, const char *what)
{
    bool ok = true;
    /* every length around the borders of the short, the vector and the block form */
    for (size_t n = least; n <= 300; ++n)
        for (size_t shift : {size_t{0}, size_t{1}, size_t{4}, size_t{31}})
            ok = ok && copies<F>(copy, n, shift, {}) && copies<F>(copy, n, shift, {0})
                 && copies<F>(copy, n, shift, {n - 1}) && copies<F>(copy, n, shift, {n / 2});
    CHECK(ok, what);

    /* a NaN at every position, and at every alignment of the destination */
    ok = true;
    for (size_t n : {size_t{1}, size_t{2}, size_t{17}, size_t{24}, size_t{100}, size_t{151}, size_t{289}})
    {
        if (n < least) continue;
        for (size_t at = 0; at < n; ++at) ok = ok && copies<F>(copy, n, at % 32, {at});
        for (size_t shift = 0; shift < 33; ++shift) ok = ok && copies<F>(copy, n, shift, {n - 1});
    }
    CHECK(ok, what);

    /* several blocks: clean ones between ones with a NaN, and nothing but NaNs */
    ok = true;
    for (size_t n : {size_t{1000}, size_t{1023}, size_t{1024}, size_t{1025}, size_t{1287}})
    {
        const size_t block = 512 / sizeof(F);
        std::vector<size_t> all(n);
        for (size_t i = 0; i < n; ++i) all[i] = i;
        ok = ok && copies<F>(copy, n, 7, {}) && copies<F>(copy, n, 7, all)
             && copies<F>(copy, n, 7, {0, n - 1}) && copies<F>(copy, n, 7, {block - 1, block})
             && copies<F>(copy, n, 7, {3 * block, 5 * block - 1});
        for (size_t at = n - 40; at < n; ++at) ok = ok && copies<F>(copy, n, 7, {at});
    }
    CHECK(ok, what);
}

template <typename F>
static void encodeCopies()
{
    using namespace sofab::detail;
    copyIsRight<F>([](uint8_t *out, const uint8_t *in, size_t len) noexcept { writeFloats<F>(out, in, len); },
                   1, "writeFloats writes what a plain loop would");
    copyIsRight<F>(writeEachFloat<F>, 1, "writeEachFloat writes what a plain loop would");
    /* Which of these writeFloats takes depends on the CPU, so they also run directly. */
    if constexpr (std::endian::native == std::endian::little)
        copyIsRight<F>(copyLongFloats<F>, NAN_SCAN_BYTES / sizeof(F), "copyLongFloats writes what a plain loop would");
#if defined(SOFAB_AVX2_FLOATS)
    if (__builtin_cpu_supports("avx2"))
        copyIsRight<F>(copyFloatsAvx2<F>, NAN_SCAN_BYTES / sizeof(F), "copyFloatsAvx2 writes what a plain loop would");
#endif
}

/* --- decode --- */

constexpr size_t CAP = 1100;

template <typename Container>
struct Holder : sofab::Message
{
    Container a{};
    uint32_t last = 0;
    long cap = -1; /* a receiver cap instead of the schema bound */

    sofab::OStreamImpl::Result serialize(sofab::OStreamImpl &os) const noexcept override { return os.write(1, a); }
    void deserialize(sofab::IStreamImpl &is, sofab::id id, size_t, size_t) noexcept override
    {
        if (id == 2) sofab::read(is, last);
        if (id != 1) return;
        if (cap >= 0) sofab::readArrayCapped(is, a, cap);
        else          sofab::readArray(is, a, CAP);
    }
};

/* Field 1, the array, and field 2, a small number behind it. */
template <typename F>
static Bytes arrayWire(size_t n)
{
    Bytes w{(1u << 3) | 5u};
    for (size_t v = n;; v >>= 7)
    {
        w.push_back(static_cast<uint8_t>(v < 0x80 ? v : (v & 0x7f) | 0x80));
        if (v < 0x80) break;
    }
    w.push_back(sizeof(F) == 4 ? 0x20 : 0x41);
    const size_t at = w.size();
    w.resize(at + n * sizeof(F));
    for (size_t i = 0; i < n; ++i)
        putElement<F>(w.data() + at + i * sizeof(F), i % 5 == 3 ? oddNan<F>(i) : plainValue<F>(i));
    w.insert(w.end(), {2u << 3, 42});
    return w;
}

/* The decoder keeps the bits of every element; only NaNs may lose their payload,
 * and on the little-endian hosts even they do not. */
template <typename C>
static bool holdsElements(const C &a, size_t n)
{
    using F = typename C::value_type;
    if (a.size() != n) return false;
    for (size_t i = 0; i < n; ++i)
    {
        Bits<F> got;
        std::memcpy(&got, a.data() + i, sizeof got);
        if (got != (i % 5 == 3 ? oddNan<F>(i) : plainValue<F>(i))) return false;
    }
    return true;
}

template <typename Stream>
static sofab::Error feedChunks(Stream &in, const Bytes &w, size_t chunk)
{
    sofab::Error e = sofab::Error::None;
    for (size_t at = 0; at < w.size(); at += chunk)
    {
        /* a heap copy of exactly the chunk, so that a read past it is an error */
        const size_t n = std::min(chunk, w.size() - at);
        std::unique_ptr<uint8_t[]> piece(new uint8_t[n]);
        std::memcpy(piece.get(), w.data() + at, n);
        e = in.feed(piece.get(), n).code();
        if (e != sofab::Error::None && e != sofab::Error::Incomplete) break;
    }
    return e;
}

template <typename C>
static void decodeArrays(const char *what)
{
    using F = typename C::value_type;
    static Holder<C> reused; /* never put back to a small capacity */
    bool ok = true;
    for (size_t n : {size_t{0}, size_t{1}, size_t{2}, size_t{5}, size_t{15}, size_t{16}, size_t{17}, size_t{33},
                     size_t{127}, size_t{128}, size_t{1000}, CAP, size_t{3}})
    {
        const Bytes w = arrayWire<F>(n);
        for (size_t chunk : {w.size(), size_t{1}, size_t{2}, size_t{3}, size_t{7}, size_t{8}, size_t{13}, size_t{64},
                             size_t{509}})
        {
            if (chunk == 0 || (chunk < 7 && n > 200)) continue;
            /* with a field-span cap that never fires, and with one that just fits */
            for (size_t limit : {SIZE_MAX, w.size()})
            {
                auto fresh = std::make_unique<Holder<C>>();
                sofab::IStreamInto<Holder<C>> in{*fresh, sofab::Limits{limit}};
                ok = ok && feedChunks(in, w, chunk) == sofab::Error::None && holdsElements(fresh->a, n)
                     && fresh->last == 42;

                reused.a.resize(0);
                reused.last = 0;
                sofab::IStreamInto<Holder<C>> again{reused, sofab::Limits{limit}};
                ok = ok && feedChunks(again, w, chunk) == sofab::Error::None && holdsElements(reused.a, n)
                     && reused.last == 42;
            }
            /* a destination that still holds an older message */
            reused.a.resize(std::min<size_t>(CAP, n + 9));
            sofab::IStreamInto<Holder<C>> over{reused, sofab::Limits{SIZE_MAX}};
            ok = ok && feedChunks(over, w, chunk) == sofab::Error::None && holdsElements(reused.a, n);
        }
    }
    CHECK(ok, what);
}

template <typename C>
static void refusals()
{
    using F = typename C::value_type;
    auto decode = [](const Bytes &w, Holder<C> &out) {
        sofab::IStreamInto<Holder<C>> in{out, sofab::Limits{SIZE_MAX}};
        return in.feed(w.data(), w.size()).code();
    };
    auto out = std::make_unique<Holder<C>>();
    CHECK(decode(arrayWire<F>(CAP + 1), *out) == sofab::Error::InvalidMessage, "a count over the schema bound is refused");
    CHECK(out->a.empty(), "and leaves the destination alone");
    out->cap = 20;
    CHECK(decode(arrayWire<F>(21), *out) == sofab::Error::LimitExceeded, "a count over the receiver cap is refused");
    CHECK(decode(arrayWire<F>(20), *out) == sofab::Error::None && holdsElements(out->a, 20), "the cap itself fits");

    /* cut at every byte: never complete, and never more than what has arrived */
    const Bytes w = arrayWire<F>(40);
    const size_t head = w.size() - 2 - 40 * sizeof(F);
    bool ok = true;
    for (size_t n = 1; n < w.size() - 2; ++n)
    {
        auto cut = std::make_unique<Holder<C>>();
        const Bytes part(w.begin(), w.begin() + static_cast<std::ptrdiff_t>(n));
        ok = ok && decode(part, *cut) == sofab::Error::Incomplete;
        if constexpr (!requires { C::capacity(); })
            ok = ok && holdsElements(cut->a, n < head ? 0 : (n - head) / sizeof(F));
    }
    CHECK(ok, "a cut array is incomplete and holds the elements that came");
}

/* A destination of fixed extent takes what fits; the rest is stepped over. */
template <typename F>
static void fixedExtent()
{
    struct Fixed : Holder<std::vector<F>>
    {
        std::array<F, 16> f{};
        void deserialize(sofab::IStreamImpl &is, sofab::id id, size_t s, size_t c) noexcept override
        {
            if (id == 1) is.read(f);
            else Holder<std::vector<F>>::deserialize(is, id, s, c);
        }
    };
    const Bytes w = arrayWire<F>(100);
    bool ok = true;
    for (size_t chunk : {w.size(), size_t{1}, size_t{9}, size_t{64}})
    {
        Fixed out;
        sofab::IStreamInto<Fixed> in{out, sofab::Limits{SIZE_MAX}};
        ok = ok && feedChunks(in, w, chunk) == sofab::Error::None && holdsElements(out.f, 16) && out.last == 42;
    }
    CHECK(ok, "a shorter fixed array holds the leading elements");
}

/* An array in many chunks must not reallocate once per chunk (500 here). The bound
 * leaves room for a standard library that grows a vector by half, like the MSVC one. */
static void growth()
{
    Holder<std::vector<double>> out;
    const Bytes w = arrayWire<double>(1000);
    sofab::IStreamInto<Holder<std::vector<double>>> in{out, sofab::Limits{SIZE_MAX}};
    size_t moves = 0;
    const double *data = nullptr;
    for (size_t at = 0; at < w.size(); at += 16)
    {
        (void)in.feed(w.data() + at, std::min<size_t>(16, w.size() - at));
        if (out.a.data() != data) { ++moves; data = out.a.data(); }
    }
    CHECK(holdsElements(out.a, 1000) && moves <= 25, "a vector filled in chunks does not reallocate for each one");
}

/* --- the stream itself --- */

static void streamIdentity()
{
    using Msg = Holder<std::vector<float>>;
    const Bytes w = arrayWire<float>(50);

    Msg out;
    sofab::IStreamInto<Msg> in{out, sofab::Limits{SIZE_MAX}};
    sofab::IStreamImpl &base = in;
    CHECK(base.feed(w.data(), w.size()).ok() && holdsElements(out.a, 50), "feed works through the base class");
    sofab::IStreamObject<Msg> object{sofab::Limits{SIZE_MAX}};
    sofab::IStreamImpl &objectBase = object;
    CHECK(objectBase.feed(w.data(), w.size()).ok() && holdsElements((*object).a, 50),
          "and so does the feed of a stream that holds its message");

    sofab::IStreamObject<Msg> first{sofab::Limits{SIZE_MAX}};
    (void)first.feed(w.data(), 60);
    sofab::IStreamObject<Msg> second{std::move(first)};
    CHECK(second.feed(w.data() + 60, w.size() - 60).ok() && holdsElements((*second).a, 50),
          "a stream that is moved between two chunks goes on");
}

/* A handler may begin a string and give it up in the next chunk: the next string
 * must not see the half character that is left of it. */
static void givenUpString()
{
    int seen = 0;
    std::string text;
    sofab::IStreamInline *self = nullptr;
    sofab::IStreamInline in{[&](sofab::id id, size_t, size_t) {
        if (id == 1 && seen++ == 0) sofab::readString(*self, text, 100);
        if (id == 2) sofab::readString(*self, text, 100);
    }, sofab::Limits{SIZE_MAX}};
    self = &in;
    /* "aä" cut inside the ä, then "ok" */
    const Bytes a{1u << 3 | 2u, 3 << 3 | 2, 'a', 0xC3}, b{0xA4, 2u << 3 | 2u, 2 << 3 | 2, 'o', 'k'};
    CHECK(in.feed(a.data(), a.size()).incomplete(), "the string is cut");
    CHECK(in.feed(b.data(), b.size()).ok() && text == "ok", "the string after a given-up one is whole");
}

int main()
{
    encodeCopies<float>();
    encodeCopies<double>();
    decodeArrays<std::vector<float>>("fp32 arrays arrive in a vector");
    decodeArrays<std::vector<double>>("fp64 arrays arrive in a vector");
    decodeArrays<sofab::InlineVector<float, CAP>>("fp32 arrays arrive in an InlineVector");
    decodeArrays<sofab::InlineVector<double, CAP>>("fp64 arrays arrive in an InlineVector");
    refusals<std::vector<float>>();
    refusals<std::vector<double>>();
    refusals<sofab::InlineVector<float, CAP>>();
    fixedExtent<float>();
    fixedExtent<double>();
    growth();
    streamIdentity();
    givenUpString();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
