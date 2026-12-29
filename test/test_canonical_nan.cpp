/*!
 * @file test_canonical_nan.cpp
 * @brief Checks for the one encoding of NaN on the wire (CORELIB_PLAN §6.5).
 *
 * Every NaN an `fp32` or `fp64` field can hold, at a scalar and at an array
 * position, leaves the encoder as the canonical one. Every other value keeps its
 * exact bits, and the decoder takes every NaN there is.
 *
 * Values are built and compared as integers and the expected bytes are written
 * out by hand, so nothing here depends on how the host treats a NaN. The suite is
 * also built with `-ffast-math`, which lets a compiler assume there is none.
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
#include <span>
#include <type_traits>
#include <vector>

/* This suite is not about a receiver limit, so the ones it states never fire. */
static constexpr sofab::Limits kMaxSpan{SIZE_MAX};

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, what) do { \
    ++g_checks; \
    if (!(cond)) { ++g_failures; std::printf("FAIL: %s (line %d)\n", what, __LINE__); } \
} while (0)

using Bytes = std::vector<uint8_t>;

template <typename F>
using Bits = std::conditional_t<sizeof(F) == 4, uint32_t, uint64_t>;

/* One value as bits, and the bits it has to have on the wire. */
template <typename U>
struct Case { U in; U wire; };

/* What every value is tried with: `nans` become the canonical one, `others` keep
 * their exact bits. */
template <typename F> struct Patterns;

template <> struct Patterns<float>
{
    static constexpr const char *name = "fp32";
    static constexpr uint32_t nan = 0x7FC00000u;
    static constexpr uint8_t fixlenWord = 0x20;            /* 4 bytes, subtype fp32 */
    static constexpr std::array<Case<uint32_t>, 9> nans{{
        {0x7FC00000u, nan},   /* the canonical one */
        {0xFFC00000u, nan},   /* negative quiet, what x86 makes of 0.0 / 0.0 */
        {0x7FC00001u, nan},   /* quiet, payload */
        {0x7FFFFFFFu, nan},   /* quiet, every payload bit */
        {0xFFFFFFFFu, nan},   /* negative, every bit */
        {0x7F800001u, nan},   /* signaling, smallest payload */
        {0x7FBFFFFFu, nan},   /* signaling, largest payload */
        {0xFF800001u, nan},   /* negative signaling */
        {0xFFA12345u, nan},   /* negative signaling, payload */
    }};
    static constexpr std::array<uint32_t, 14> others{
        0x00000000u, 0x80000000u,    /* zeros */
        0x7F800000u, 0xFF800000u,    /* infinities */
        0x00000001u, 0x80000001u,    /* smallest subnormals */
        0x007FFFFFu, 0x807FFFFFu,    /* largest subnormals */
        0x7F7FFFFFu, 0xFF7FFFFFu,    /* largest finite */
        0x00800000u,                 /* smallest normal */
        0x3FC00000u, 0xBFC00000u,    /* +-1.5 */
        0x40490FDBu,                 /* pi */
    };
};

template <> struct Patterns<double>
{
    static constexpr const char *name = "fp64";
    static constexpr uint64_t nan = 0x7FF8000000000000ull;
    static constexpr uint8_t fixlenWord = 0x41;            /* 8 bytes, subtype fp64 */
    static constexpr std::array<Case<uint64_t>, 11> nans{{
        {0x7FF8000000000000ull, nan},   /* the canonical one */
        {0xFFF8000000000000ull, nan},   /* negative quiet */
        {0x7FF8000000000001ull, nan},   /* quiet, payload */
        {0x7FFFFFFFFFFFFFFFull, nan},   /* quiet, every payload bit */
        {0xFFFFFFFFFFFFFFFFull, nan},   /* negative, every bit */
        {0x7FF0000000000001ull, nan},   /* signaling, payload in the low word only */
        {0x7FF0000080000000ull, nan},   /* the same, the low word's top bit */
        {0x7FF0000100000000ull, nan},   /* signaling, payload in the high word only */
        {0x7FF7FFFFFFFFFFFFull, nan},   /* signaling, largest payload */
        {0xFFF0000000000001ull, nan},   /* negative signaling */
        {0xFFF4000012345678ull, nan},   /* negative signaling, payload in both */
    }};
    static constexpr std::array<uint64_t, 15> others{
        0x0000000000000000ull, 0x8000000000000000ull,
        0x7FF0000000000000ull, 0xFFF0000000000000ull,
        0x0000000000000001ull, 0x8000000000000001ull,
        0x000FFFFFFFFFFFFFull, 0x800FFFFFFFFFFFFFull,
        0x7FEFFFFFFFFFFFFFull, 0xFFEFFFFFFFFFFFFFull,
        0x0010000000000000ull,
        0x3FF8000000000000ull, 0xBFF8000000000000ull,
        /* the low word alone looks like an fp32 NaN */
        0x400921FB7FC00001ull, 0x3FF00000FFFFFFFFull,
    };
};

template <typename U>
static bool isNan(U bits)
{
    return (bits & (~U{0} >> 1)) > (sizeof(U) == 4 ? U(0x7F800000u) : U(0x7FF0000000000000ull));
}

/* --- hand-built wire --- */

template <typename U>
static void putBits(Bytes &w, U bits)
{
    for (size_t i = 0; i < sizeof bits; ++i) w.push_back(static_cast<uint8_t>(bits >> (8 * i)));
}

/* Field id 1, the scalar. */
template <typename F>
static Bytes scalarWire(Bits<F> bits)
{
    Bytes w{(1u << 3) | 2u, Patterns<F>::fixlenWord};
    putBits(w, bits);
    return w;
}

/* Field id 2, the array. */
template <typename F>
static Bytes arrayWire(const std::vector<Bits<F>> &elems)
{
    Bytes w{(2u << 3) | 5u};
    size_t n = elems.size();
    for (; n > 0x7F; n >>= 7) w.push_back(static_cast<uint8_t>(n | 0x80u));
    w.push_back(static_cast<uint8_t>(n));
    w.push_back(Patterns<F>::fixlenWord);
    for (Bits<F> b : elems) putBits(w, b);
    return w;
}

/* --- both directions of one message --- */

template <typename F>
struct FloatMsg : sofab::IStreamMessage, sofab::OStreamMessage
{
    F scalar{};
    std::vector<F> array;
    bool hasScalar = false, hasArray = false;

    void deserialize(sofab::IStreamImpl &is, sofab::id id, size_t, size_t) noexcept override
    {
        if (id == 1) { hasScalar = true; sofab::read(is, scalar); }
        if (id == 2) { hasArray = true; sofab::readArray(is, array, 4096); }
    }
    sofab::OStreamImpl::Result serialize(sofab::OStreamImpl &os) const noexcept override
    {
        return os.writeIf(1, scalar, hasScalar).writeIf(2, array, hasArray);
    }
};

/* Elements go in through their storage: a NaN that is never passed around as a
 * float cannot be changed on the way. */
template <typename F>
static std::vector<F> fromBits(const std::vector<Bits<F>> &bits)
{
    std::vector<F> v(bits.size());
    if (!bits.empty()) std::memcpy(v.data(), bits.data(), bits.size() * sizeof(F));
    return v;
}

template <typename F>
static std::vector<Bits<F>> toBits(const std::vector<F> &v)
{
    std::vector<Bits<F>> bits(v.size());
    if (!v.empty()) std::memcpy(bits.data(), v.data(), v.size() * sizeof(F));
    return bits;
}

template <typename Fn>
static Bytes oneShot(Fn &&write)
{
    Bytes out(65536);
    sofab::OStreamView os(out.data(), out.size());
    write(os);
    CHECK(os.ok(), "the encode succeeds");
    out.resize(os.bytesUsed());
    return out;
}

/* The same through a sink and a buffer of @p size bytes. */
template <typename Fn>
static Bytes streamed(size_t size, Fn &&write)
{
    Bytes out, buf(size);
    sofab::OStreamView os([&out](std::span<const uint8_t> d) { out.insert(out.end(), d.begin(), d.end()); },
                          buf.data(), buf.size());
    write(os);
    os.flush();
    CHECK(os.ok(), "the streamed encode succeeds");
    return out;
}

/* Encode through every stream type and buffer size there is a separate path for. */
template <typename Fn>
static bool encodesTo(const Bytes &want, Fn &&write)
{
    if (oneShot(write) != want) return false;
    for (size_t size : {sofab::MIN_OUTPUT_BUFFER, size_t{1}, size_t{3}, size_t{7}, size_t{31}, size_t{100}})
        if (size >= sofab::MIN_OUTPUT_BUFFER && streamed(size, write) != want) return false;

    /* a sink-less buffer of exactly the message size */
    Bytes tight(want.size());
    sofab::OStreamView os(tight.data(), tight.size());
    write(os);
    return os.ok() && os.bytesUsed() == want.size() && tight == want;
}

template <typename F>
static bool encodesArray(const std::vector<Bits<F>> &in, const std::vector<Bits<F>> &wire)
{
    const std::vector<F> v = fromBits<F>(in);
    return encodesTo(arrayWire<F>(wire), [&v](sofab::OStreamImpl &os) { os.write(2, v); });
}

template <typename F>
struct Say
{
    char buf[160];
    const char *operator()(const char *what)
    {
        std::snprintf(buf, sizeof buf, "%s: %s", Patterns<F>::name, what);
        return buf;
    }
};

template <typename F>
static std::vector<Case<Bits<F>>> allCases()
{
    std::vector<Case<Bits<F>>> all(Patterns<F>::nans.begin(), Patterns<F>::nans.end());
    for (Bits<F> b : Patterns<F>::others) all.push_back({b, b});
    return all;
}

template <typename F>
static void encodeScalars()
{
    Say<F> say;
    for (const auto &c : allCases<F>())
    {
        const F v = std::bit_cast<F>(c.in);
        CHECK(encodesTo(scalarWire<F>(c.wire), [&v](sofab::OStreamImpl &os) { os.write(1, v); }),
              say("write() of a scalar"));
        CHECK(encodesTo(scalarWire<F>(c.wire), [&v](sofab::OStreamImpl &os) { os.writeIf(1, v, true); }),
              say("writeIf() of a scalar"));

        /* the chained forms go through Result, not through the stream */
        Bytes twice = scalarWire<F>(c.wire);
        const Bytes once = twice;
        twice.insert(twice.end(), once.begin(), once.end());
        twice.insert(twice.end(), once.begin(), once.end());
        CHECK(encodesTo(twice, [&v](sofab::OStreamImpl &os) { os.write(1, v).write(1, v).writeIf(1, v, true); }),
              say("chained writes of a scalar"));
    }
}

/* A NaN at every position of every short length, and around the block borders of
 * a long one: the array path picks its shape by the length. */
template <typename F>
static void encodeArrayPositions()
{
    using U = Bits<F>;
    Say<F> say;
    std::vector<size_t> lengths;
    for (size_t n = 0; n <= 40; ++n) lengths.push_back(n);
    for (size_t n : {63, 64, 65, 127, 128, 129, 200}) lengths.push_back(n);

    for (size_t n : lengths)
    {
        std::vector<U> plain(n);
        for (size_t i = 0; i < n; ++i)
            plain[i] = Patterns<F>::others[i % Patterns<F>::others.size()];
        CHECK(encodesArray<F>(plain, plain), say("an array without a NaN keeps every bit"));

        bool good = true;
        for (size_t at = 0; at < n; ++at)
        {
            const auto &nan = Patterns<F>::nans[(at + n) % Patterns<F>::nans.size()];
            std::vector<U> in = plain, wire = plain;
            in[at] = nan.in;
            wire[at] = nan.wire;
            good = good && encodesArray<F>(in, wire);
        }
        CHECK(good, say("one NaN at any position is canonical, its neighbours are unchanged"));

        std::vector<U> in(n), wire(n, Patterns<F>::nan);
        for (size_t i = 0; i < n; ++i) in[i] = Patterns<F>::nans[i % Patterns<F>::nans.size()].in;
        CHECK(encodesArray<F>(in, wire), say("an array of nothing but NaNs"));
    }

    /* each pattern alone, so none can hide behind another in the same array */
    for (const auto &c : allCases<F>())
        for (size_t n : {size_t{1}, size_t{2}, size_t{5}, size_t{40}})
        {
            std::vector<U> in(n, U{0}), wire(n, U{0});
            in[n - 1] = c.in;
            wire[n - 1] = c.wire;
            CHECK(encodesArray<F>(in, wire), say("each pattern as the last element"));
        }
}

/* A sink that takes each buffer and installs another one, of a different size and
 * with a different start offset. A long array that holds a NaN is written block by
 * block, so the stream's buffer changes between two blocks and inside one. */
template <typename F>
static void encodeAcrossSwappedBuffers()
{
    using U = Bits<F>;
    Say<F> say;
    static constexpr std::array<size_t, 6> room{600, 33, 1500, sofab::MIN_OUTPUT_BUFFER, 519, 100};

    for (size_t at : {size_t{0}, size_t{130}, size_t{399}})
    {
        std::vector<U> in(400), wire;
        for (size_t i = 0; i < in.size(); ++i) in[i] = Patterns<F>::others[i % Patterns<F>::others.size()];
        wire = in;
        in[at] = Patterns<F>::nans.back().in;
        wire[at] = Patterns<F>::nan;
        const std::vector<F> v = fromBits<F>(in);

        for (size_t start = 0; start < room.size(); ++start)
        {
            Bytes joined;
            size_t taken = 0, offset = 0, len = 0;
            std::shared_ptr<uint8_t[]> buf;
            const auto next = [&] {
                offset = (start + taken) % 5;
                len = room[(start + taken) % room.size()] + offset;
                buf = std::shared_ptr<uint8_t[]>(new uint8_t[len]);
            };
            next();
            sofab::OStream *osp = nullptr;
            sofab::OStream os([&](std::span<const uint8_t> d) {
                joined.insert(joined.end(), d.begin() + static_cast<std::ptrdiff_t>(offset), d.end());
                std::memset(buf.get(), 0xEE, len);   /* taken: what is written here now is lost */
                ++taken;
                next();
                osp->setBuffer(buf, len, offset);
            }, buf, len, offset);
            osp = &os;
            os.write(2, v);
            os.flush();
            CHECK(os.ok() && taken > 2 && joined == arrayWire<F>(wire),
                  say("an array across buffers that the sink replaces"));
        }
    }
}

/* The other container types and stream types write() accepts. */
template <typename F>
static void encodeEntryPoints()
{
    using U = Bits<F>;
    Say<F> say;
    const std::vector<Case<U>> all = allCases<F>();
    std::vector<U> in, wire;
    for (const auto &c : all) { in.push_back(c.in); wire.push_back(c.wire); }
    const Bytes want = arrayWire<F>(wire);

    const std::vector<F> v = fromBits<F>(in);
    std::array<F, Patterns<F>::nans.size() + Patterns<F>::others.size()> arr;
    std::memcpy(arr.data(), in.data(), sizeof arr);
    sofab::InlineVector<F, 32> inlined;
    inlined.resize(in.size());
    std::memcpy(inlined.data(), in.data(), sizeof arr);

    CHECK(encodesTo(want, [&](sofab::OStreamImpl &os) { os.write(2, arr); }), say("write() of a std::array"));
    CHECK(encodesTo(want, [&](sofab::OStreamImpl &os) { os.write(2, std::span<const F>(v)); }),
          say("write() of a std::span"));
    CHECK(encodesTo(want, [&](sofab::OStreamImpl &os) { os.write(2, inlined); }),
          say("write() of an InlineVector"));

    FloatMsg<F> msg;
    std::memcpy(&msg.scalar, &Patterns<F>::nans.back().in, sizeof msg.scalar);
    msg.array = v;
    msg.hasScalar = msg.hasArray = true;
    Bytes body = scalarWire<F>(Patterns<F>::nan);
    body.insert(body.end(), want.begin(), want.end());
    Bytes nested{(3u << 3) | 6u};
    nested.insert(nested.end(), body.begin(), body.end());
    nested.push_back(7u);

    CHECK(encodesTo(body, [&](sofab::OStreamImpl &os) { (void)msg.serialize(os); }), say("a message"));
    CHECK(encodesTo(nested, [&](sofab::OStreamImpl &os) { os.write(3, msg); }), say("a nested message"));
    CHECK(encodesTo(nested, [&](sofab::OStreamImpl &os) { os.writeLazy(3, msg); }), say("a lazy nested message"));

    sofab::OStreamInline<4096> fixed;
    (void)msg.serialize(fixed);
    CHECK(Bytes(fixed.data(), fixed.data() + fixed.bytesUsed()) == body, say("OStreamInline"));

    std::shared_ptr<uint8_t[]> owned(new uint8_t[4096]);
    sofab::OStream os(owned, 4096);
    (void)msg.serialize(os);
    CHECK(Bytes(owned.get(), owned.get() + os.bytesUsed()) == body, say("OStream"));

    /* A buffer that is too small still holds a prefix of the message, also where
     * the cut falls inside an element. */
    bool prefix = true;
    for (size_t size = 0; size < body.size(); ++size)
    {
        Bytes cut(size + 1);
        sofab::OStreamView small(cut.data(), size);
        (void)msg.serialize(small);
        prefix = prefix && !small.ok() && small.error() == sofab::Error::BufferFull
              && std::equal(cut.begin(), cut.begin() + static_cast<std::ptrdiff_t>(small.bytesUsed()), body.begin());
    }
    CHECK(prefix, say("a truncated encode is a prefix of the whole one"));
}

/* An opaque blob is not a float, whatever its bytes look like. */
static void blobIsNotInspected()
{
    const uint8_t raw[8] = {0x01, 0x00, 0x80, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF};
    Bytes want{(1u << 3) | 2u, (8u << 3) | 3u};
    want.insert(want.end(), raw, raw + sizeof raw);
    CHECK(encodesTo(want, [&raw](sofab::OStreamImpl &os) { os.write(1, raw, sizeof raw); }),
          "a blob that looks like fp32 NaNs is written as it is");
}

/* The writer that takes a subtype is not public, so a caller cannot use it to put
 * float bytes of its own on the wire. */
template <typename OS>
concept PublicWriteFixlen = requires(OS &os, const uint8_t *p) {
    os.writeFixlen(sofab::id{1}, sofab::detail::Fix::Fp32, p, size_t{4});
};
static_assert(!PublicWriteFixlen<sofab::OStream> && !PublicWriteFixlen<sofab::OStreamView>
              && !PublicWriteFixlen<sofab::OStreamInline<64>> && !PublicWriteFixlen<sofab::OStreamImpl>);

/* Every pattern is accepted, whole and byte by byte, is a NaN exactly when the
 * wire said so, and is canonical once it is written again. */
template <typename F>
static void decodeAndReencode()
{
    using U = Bits<F>;
    Say<F> say;
    const auto roundtrip = [&say](const Bytes &wire, const Bytes &canonical,
                                  const std::vector<U> &scalar, const std::vector<U> &array) {
        for (const bool drip : {false, true})
        {
            sofab::IStreamObject<FloatMsg<F>> in{kMaxSpan};
            sofab::Error last = sofab::Error::Incomplete;
            if (drip) for (uint8_t b : wire) last = in.feed(&b, 1).code();
            else      last = in.feed(wire.data(), wire.size()).code();
            CHECK(last == sofab::Error::None, say("every pattern is accepted"));

            U got = 0;
            std::memcpy(&got, &(*in).scalar, sizeof got);
            CHECK(scalar.empty() || (isNan(scalar[0]) ? isNan(got) : got == scalar[0]),
                  say("a scalar arrives as a NaN, or with its exact bits"));
            const std::vector<U> elems = toBits<F>((*in).array);
            CHECK(std::equal(elems.begin(), elems.end(), array.begin(), array.end(),
                             [](U a, U b) { return isNan(b) ? isNan(a) : a == b; }),
                  say("each element arrives as a NaN, or with its exact bits"));
            CHECK(encodesTo(canonical, [&in](sofab::OStreamImpl &os) { (void)(*in).serialize(os); }),
                  say("re-encoding writes the canonical bytes"));
        }
    };

    std::vector<U> in, wire;
    for (const auto &c : allCases<F>())
    {
        in.push_back(c.in);
        wire.push_back(c.wire);
        roundtrip(scalarWire<F>(c.in), scalarWire<F>(c.wire), {c.in}, {});
    }
    roundtrip(arrayWire<F>(in), arrayWire<F>(wire), {}, in);
    in.resize(3); wire.resize(3);
    roundtrip(arrayWire<F>(in), arrayWire<F>(wire), {}, in);
}

int main()
{
    encodeScalars<float>();
    encodeScalars<double>();
    encodeArrayPositions<float>();
    encodeArrayPositions<double>();
    encodeAcrossSwappedBuffers<float>();
    encodeAcrossSwappedBuffers<double>();
    encodeEntryPoints<float>();
    encodeEntryPoints<double>();
    blobIsNotInspected();
    decodeAndReencode<float>();
    decodeAndReencode<double>();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
