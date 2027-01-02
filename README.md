<p align="center"><img src="assets/sofabuffers_logo.png" alt="SofaBuffers" height="140"></p>

# SofaBuffers

<b>Structured Objects For Anyone</b><br>
<i>... so optimized, feels amazing.</i>

[Would you like to know more?](https://github.com/sofa-buffers)

## SofaBuffers C++ library

[![CI](https://github.com/sofa-buffers/corelib-cpp/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/sofa-buffers/corelib-cpp/actions/workflows/ci.yml)
[![Coverage](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/sofa-buffers/corelib-cpp/badges/coverage-cpp.json)](https://github.com/sofa-buffers/corelib-cpp/actions/workflows/ci.yml)
[![Docs](https://img.shields.io/badge/docs-online-blue)](https://sofa-buffers.github.io/corelib-cpp/)

[GitHub repository](https://github.com/sofa-buffers/corelib-cpp)

A **fast**, **streaming**, header-only **C++20** implementation of the SofaBuffers (*Sofab*)
serialization format. Messages of any size are written and read through small buffers, and
the bytes are identical to every other SofaBuffers library.

It is the runtime for **generated code**: [`sofabgen`](https://github.com/sofa-buffers/generator) emits one struct per
message that calls the primitives here. The wire format is specified in the [SofaBuffers documentation](https://github.com/sofa-buffers/documentation).

For microcontrollers there is [`corelib-c-cpp`](https://github.com/sofa-buffers/corelib-c-cpp), see
[Choosing between the two C++ corelibs](#choosing-between-the-two-c-corelibs).

### Requirements

- A **C++20** compiler: GCC 11+, Clang 14+ or Visual Studio 2026.
- CMake **3.12+**, unless you only copy the headers.

### Dependencies

**None**, only the C++ standard library.

### Built with the following compilers

| Target | Compiler |
| - | - |
| x86_64 | GCC and Clang, Debug and Release; Release with LTO |
| x86_64 | the oldest (GCC 11, Clang 14) and the newest GCC and Clang |
| x86_64 | MSVC, Debug and Release |
| ppc64 (big endian) | GCC, tests run in QEMU |

### Packaging

The package is `sofa-buffers-corelib-cpp`, the CMake target `sofa-buffers::corelib`.

#### CMake

```cmake
include(FetchContent)
FetchContent_Declare(
  sofa-buffers-corelib-cpp
  GIT_REPOSITORY https://github.com/sofa-buffers/corelib-cpp.git
  GIT_TAG        <tag or branch>
)
FetchContent_MakeAvailable(sofa-buffers-corelib-cpp)
target_link_libraries(my_app PRIVATE sofa-buffers::corelib)
```

#### Conan

```cmake
find_package(sofa-buffers-corelib-cpp CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE sofa-buffers::corelib)
```

## Why this design

| Goal | How |
|------|-----|
| Streaming **out** | `OStream` and `OStreamInline` drain a small buffer through a callback, so a message can exceed it. |
| Streaming **in** | `feed()` takes chunks of any size; a field cut by a chunk boundary is continued. |
| No unnecessary copies | A payload is copied once, straight into its destination. |
| No allocation on the hot path | Encoding and decoding allocate nothing; only growable destinations do. |
| Small footprint | Header-only, no dependencies, fixed-size state. |
| Raw speed | Payloads and float arrays are copied as blocks; header and value are written together. |
| Type safety | `write()` and `read()` are resolved at compile time; unsupported types do not compile. |
| Canonical output in one pass | `sequenceBeginLazy` holds a sequence header back until the sequence has content. |
| Cross-language compatibility | The shared conformance vectors run in the test suite, also on a big-endian machine. |

## Usage

### Serialize

Every `write()` returns a `Result` and can be chained. The first error is kept, so check
`ok()` once at the end.

```cpp
#include "sofab/sofab.hpp"

sofab::OStreamInline<64> os;          // 64-byte inline (stack) buffer, no heap
os.write(1, 42u)
  .write(2, -7)
  .write(3, "hi");
std::span<const uint8_t> msg{os.data(), os.bytesUsed()};
```

| Value | Notes |
|---|---|
| array | all elements are written, default values at the end included |
| array of scoped enums | written with the enum's underlying type, without a copy |
| array of `bool` | written as 0 and 1; on decode, every value other than 0 is `true` |
| `string` | must be valid UTF-8, see [Strict UTF-8 validation](#strict-utf-8-validation-sofab_strict_utf8-default-on) |
| NaN | always written as `0x7FC00000` (`float`) or `0x7FF8000000000000` (`double`); sign and payload are lost |

### Serialize stream

```cpp
std::vector<uint8_t> out;
sofab::OStreamInline<16> os(          // 16-byte window; drained each time it fills
    [&](std::span<const uint8_t> chunk){ out.insert(out.end(), chunk.begin(), chunk.end()); });

for (uint32_t i = 0; i < 1000; i++)
    os.write(sofab::id(i), uint64_t(i));
os.flush();                           // push the tail; `out` holds the whole message
```

### Nested messages

```cpp
sofab::OStreamInline<64> os;
os.sequenceBeginLazy(1).sequenceEnd();                    // (nothing) — the field vanishes
os.sequenceBeginLazy(1).sequenceEndKeep();                // 0e 07     — begin + end kept
os.sequenceBeginLazy(1).write(2, 5u).sequenceEnd();       // 0e 10 05 07 — content ⇒ framed
```

| Position | Call | Without content |
|---|---|---|
| `struct` / `union` field, array field | `writeLazy(id, msg)` or `sequenceEnd()` | is not written |
| `struct`, `union` or array **inside** an array | `write(id, msg)` or `sequenceEndKeep()` | is written as an empty frame |

### Deserialize

Derive from `IStreamMessage` and read the fields you need in `deserialize()`; other fields are
skipped.

```cpp
struct Sensor : sofab::IStreamMessage {
    uint32_t id = 0; float value = 0;
    void deserialize(sofab::IStreamImpl& is, sofab::id i, size_t, size_t) noexcept override {
        switch (i) { case 1: is.read(id); break; case 2: is.read(value); break; }
    }
};

sofab::IStreamObject<Sensor> in{sofab::Limits{64 * 1024}};
in.feed(msg.data(), msg.size());      // msg from the Serialize example above
// (*in).id and (*in).value now hold the decoded values
```

| Decoder | Destination |
|---|---|
| `IStreamObject<T>` | owns the message |
| `IStreamInto<T>` | fills a message you already have |
| `IStreamInline` | calls a function for each field |

Call `reset()` between two messages. A field with its default value is not in the message, so
without `reset()` it would keep the old value:

```cpp
sofab::IStreamObject<Sensor> in{sofab::Limits{64 * 1024}};
in.feed(a.data(), a.size());          // message A
in.reset();                           // ← required
in.feed(b.data(), b.size());          // message B, on a clean destination
```

`IStreamInto` resets only the decoder; restore the destination yourself:

```cpp
Sensor dst;                                        // yours, reused
sofab::IStreamInto<Sensor> in{dst, sofab::Limits{64 * 1024}};
in.feed(a.data(), a.size());                       // writes straight into dst
```

### Deserialize stream

```cpp
sofab::IStreamObject<Sensor> in{sofab::Limits{64 * 1024}};
for (uint8_t b : wire)                // feed whatever arrives — here one byte at a time
    in.feed(&b, 1);
// (*in) is fully populated
```

A field cut by a chunk boundary calls your handler again with the same id, and the read
continues where it stopped. Its destination must therefore be a member, not a local variable.

| `Result` | `DecodeStatus` | Meaning |
|---|---|---|
| `complete()` | `Complete` | the bytes end at a field boundary |
| `incomplete()` | `Incomplete` | the bytes end inside a field or an open sequence; feed more, or treat it as truncation at the end of input |
| `invalid()` | `Invalid` | malformed message, or a limit from the schema was exceeded |
| `limitExceeded()` | `LimitExceeded` | a configured limit was exceeded |
| `invalidArgument()` | `InvalidArgument` | the destination is too short, or a limit is missing |

There is no finish step. After one of the last three, every further `feed()` returns it again
until `reset()`.

#### Receiver limits

The library has no built-in limits. Every decoder needs a `sofab::Limits`: the number of
bytes one top-level field may take. A field the schema already limits, or that you skip, is
not affected.

For a growable string, blob or array, pass its limit to the read:

```cpp
sofab::readString      (is, label, 32);                        // maxlen: 32
sofab::readStringCapped(is, name,  SOFAB_MAX_DYN_STRING_LEN);  // schema declares no maxlen
sofab::readBlobCapped  (is, sig,   SOFAB_MAX_DYN_BLOB_LEN);
sofab::readArrayCapped (is, nums,  SOFAB_MAX_DYN_ARRAY_COUNT);
sofab::StringSeq tags{out, /*count*/ -1, /*elemMax*/ -1,
                      SOFAB_MAX_DYN_ARRAY_COUNT, SOFAB_MAX_DYN_STRING_LEN};
```

| Read | Limit | Exceeding it |
|---|---|---|
| `readString`, `readBlob`, `readArray` | `maxlen` or `count` from the schema | `InvalidMessage` |
| `readStringCapped`, `readBlobCapped`, `readArrayCapped` | the configured limit of a field without one in the schema | `LimitExceeded` |

The collectors of an array of strings, blobs, messages or arrays take both, `-1` meaning none.
For a numeric array inside an array, `MessageSeq` also has `rowCap` and `rowDynCap` for the
inner length:

```cpp
// array<array<u32>>: outer count 2, inner count 3
sofab::MessageSeq<std::vector<std::vector<uint32_t>>> c;
c.out = &numrows; c.cap = 2; c.rowCap = 3;
sofab::read(is, c);
```

Give the rows the element type from the schema: an integer outside its range is
`InvalidMessage`. Rows of a fixed size, such as `std::array<uint32_t, 3>`, need neither
`rowCap` nor `rowDynCap`; a longer row is then `InvalidMessage` too.

`RowSeq` is for an inner array that is not numeric. You pass the code that reads one row:

```cpp
// array<array<string>>: outer count 2, row count 3, element maxlen 8
struct Row {
    static constexpr sofab::detail::Wire wire() noexcept { return sofab::detail::Wire::SequenceStart; }
    void operator()(sofab::IStreamImpl &is, std::vector<std::string> &row) const noexcept {
        sofab::StringSeq c{row, 3, 8, -1, -1}; sofab::read(is, c);
    }
};
sofab::RowSeq c{grid, /*count*/ 2, /*dynCap*/ -1, Row{}};
sofab::read(is, c);
```

#### Float arrays: `sofab::bitsEqual`

`bitsEqual(a, b)` compares two float arrays bit by bit: `-0.0` differs from `0.0`, and a NaN
equals only the same NaN. Generated code uses it to detect default values.

#### Strict UTF-8 validation (`SOFAB_STRICT_UTF8`, default ON)

| Setting | Strings |
|---|---|
| on (default) | checked: `InvalidArgument` on encode, `InvalidMessage` on decode. Skipped strings are not checked. |
| `SOFAB_STRICT_UTF8=0`, defined before including the header | not checked. The library is then **not strict**: it reads and writes strings that other SofaBuffers libraries reject. |

`sofab::utf8_valid` is the check itself. Use a blob for bytes that are not text. This is the
only compile-time option; the full wire format is always included.

### Code generator

`sofabgen --lang cpp` emits one struct per message. A hand-written stand-in:

```cpp
struct Point : sofab::OStreamMessage, sofab::IStreamMessage {
    static constexpr std::size_t _maxSize = 32;   // upper bound on the encoded size
    int32_t x = 0, y = 0;

    sofab::OStreamImpl::Result serialize(sofab::OStreamImpl& os) const noexcept override {
        return os.write(1, x).write(2, y);
    }
    void deserialize(sofab::IStreamImpl& is, sofab::id id, size_t, size_t) noexcept override {
        switch (id) { case 1: is.read(x); break; case 2: is.read(y); break; }
    }
    std::vector<uint8_t> encode() const {
        sofab::OStreamInline<_maxSize> os; serialize(os);
        return {os.data(), os.data() + os.bytesUsed()};
    }
    static Point decode(const uint8_t* data, size_t len) {
        sofab::IStreamObject<Point> in{sofab::Limits{_maxSize}};   // this receiver's field-span budget
        in.feed(data, len); return *in;
    }
};

Point pt; pt.x = 3; pt.y = 4;
std::vector<uint8_t> wire = pt.encode();
Point got = Point::decode(wire.data(), wire.size());   // got.x == 3, got.y == 4
```

`OStreamObject` combines a message with a buffer of the right size:

```cpp
sofab::OStreamObject<Point> out;
out->x = 3; out->y = 4;
out.serialize();          // out.data() / out.bytesUsed() now hold the message
```

Streaming in both directions:

```cpp
// encode: stream through a 16-byte window instead of a whole-message buffer
std::vector<uint8_t> wire;
sofab::OStreamInline<16> os(
    [&](std::span<const uint8_t> chunk){ wire.insert(wire.end(), chunk.begin(), chunk.end()); });
pt.serialize(os);
os.flush();

// decode: feed whatever arrives; poll the value once feed() reports complete()
sofab::IStreamObject<Point> in{sofab::Limits{64 * 1024}};
auto r = in.feed(wire.data(), 1);                      // first byte…
for (size_t i = 1; i < wire.size(); ++i)
    r = in.feed(wire.data() + i, 1);                   // …then the rest as it arrives
if (r.complete()) { Point got = *in; }                 // got.x == 3, got.y == 4
```

## Memory handling

| Buffer | Owner | Must stay valid |
|---|---|---|
| Output buffer | you (`OStreamView`, `OStream`) or the stream object (`OStreamInline<N>`) | until the message is read or flushed |
| Bytes handed to the flush callback | owner of the output buffer | until it returns; copy them, or take the buffer |
| Input chunk | caller | during the `feed()` call |
| Destination of a read | caller | until the field is complete |

- **Output buffer.** The library never allocates or grows it. Without a callback, a full
  buffer returns `Error::BufferFull`. A callback only ever receives memory inside the
  installed buffer.
- **Taking the buffer.** A callback that keeps the buffer calls `setBuffer` with a new one
  before it returns; the offset given there reserves header room. Not with `OStreamInline`.
  Without `setBuffer`, writing resumes at offset 0 of the same buffer.
- **`flush()` without a callback** does nothing; the message stays readable through `data()`
  and `bytesUsed()`.
- **`MIN_OUTPUT_BUFFER` is `1`.** It applies to the size minus the offset of a buffer
  installed with a callback; after a smaller one, `ok()` is false and nothing is written.
  Without a callback there is no minimum.
- **No wire value decides an allocation in the codec.** It allocates nothing, and there is no
  library-owned buffer for a field cut by a chunk boundary. A destination that is too short is
  refused, never grown.
- **The free functions** `sofab::read`, `readString`, `readBlob` and `readArray` resize a
  growable destination (`std::string`, `std::vector`) before they call the codec.

### Heap-free destinations

For fields with a limit in the schema, containers with fixed storage avoid the heap. They are
used in the same way as the growable ones, and `corelib-c-cpp` has the same types:

| Field | growable | heap-free |
|---|---|---|
| `string`, `maxlen M` | `std::string` | `sofab::FixedString<M>` |
| `blob`, `maxlen M` | `std::vector<uint8_t>` | `sofab::FixedBytes<M>` |
| `array`, `count N` | `std::vector<T>` | `sofab::InlineVector<T, N>` |

```cpp
sofab::FixedString<24>                        name;   // maxlen 24
sofab::InlineVector<sofab::FixedString<8>, 4> tags;   // count 4, maxlen 8
sofab::InlineVector<Reading, 4>               rows;   // count 4, struct elements

case 1: sofab::readString(is, name, 24); break;       // same call either way
case 2: { sofab::StringSeq c{tags, 4, 8, -1, -1}; sofab::read(is, c); } break;
case 3: { sofab::MessageSeq<decltype(rows)> c; c.out = &rows; sofab::read(is, c); } break;
```

## Build & test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel "$(nproc)"
ctest --test-dir build --output-on-failure
```

CI runs Debug and Release. The tests include the shared conformance vectors from `assets/`.

### Coverage and API docs

```sh
# line/branch coverage of the header (needs gcovr)
cmake -S . -B build -DSOFAB_ENABLE_COVERAGE=ON
cmake --build build --parallel "$(nproc)" && ctest --test-dir build
gcovr --root . --filter '^include/sofab/.*\.hpp$' --object-directory build --print-summary

# Doxygen HTML (needs doxygen + graphviz)
cmake -S . -B build -DSOFAB_ENABLE_DOXYGEN=ON
cmake --build build --target doc
```

## Benchmarks

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel "$(nproc)"
cmake --build build --target run_perf    # CPU cycles per operation
cmake --build build --target run_bench   # throughput in MB/s
bash bench/run_callgrind.sh              # instructions per operation (needs valgrind)
build/bench/bench --list                 # the workloads; pass a name to run one
```

Workloads and output format are the same for every SofaBuffers library ([BENCH_SPEC](https://github.com/sofa-buffers/documentation/blob/main/BENCH_SPEC.md)). The
instruction counts do not depend on the machine's speed; the other two do.
The `blob 1MB` rows mostly measure memory bandwidth. Compare them with each other only.

Results for all languages are in the [arena](https://github.com/sofa-buffers/arena).

### Choosing between the two C++ corelibs

Both have the same wire format and nearly the same API.

| | `corelib-cpp` (this library) | [`corelib-c-cpp`](https://github.com/sofa-buffers/corelib-c-cpp) |
|---|---|---|
| Use it for | servers and desktops | microcontrollers, and C |
| Implementation | C++20, header-only | C99 core with a C++20 wrapper |
| Built for | speed | small code and little RAM |
| Wire format | always complete | parts can be switched off |

Instructions per operation, compiled with `-O3`; lower is better:

| Workload | C | C++ wrapper | corelib-cpp |
|---|--:|--:|--:|
| encode: u64 array (1000) | 126,002 | 126,031 | **35,033** |
| encode: typical message | 1,053 | 1,131 | **203** |
| encode: blob 1MB one-shot | 10,000,185 | 10,000,214 | **1,000,065** |
| encode: blob 1MB streaming | 10,004,842 | 10,009,813 | **115,646** |
| encode: composite | 17,546 | 17,883 | **11,361** |
| decode: u64 array (1000) | 253,506 | 253,510 | **41,863** |
| decode: typical message | 2,167 | 2,169 | **1,409** |
| decode: blob 1MB | 17,011,315 | 17,011,322 | **313,682** |
| decode: composite | 26,532 | 30,900 | **25,391** |
| decode: composite skip-all | 20,763 | 20,766 | **13,251** |
