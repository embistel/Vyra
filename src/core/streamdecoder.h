#pragma once

#include "core/common.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace vyra {

class Backend;

using Sink = std::function<void(const std::uint8_t *data, std::size_t size)>;
// Decoded bytes whose CRC32 was already computed (by the backend). data is
// null when the bytes were not kept (verification only).
using CheckedSink = std::function<void(const std::uint8_t *data, std::size_t size, std::uint32_t crc)>;

// Incremental decoder for one coded stream (a 7z folder or a zip entry).
// feed() may be called with arbitrarily sized pieces; decoded bytes are
// passed to the sink in order. The last call has end == true.
class StreamDecoder {
public:
    virtual ~StreamDecoder() = default;
    virtual void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) = 0;

    // Before the first feed(): the offsets in the decoded stream where its
    // items end (ascending). A decoder that supports it then hands decoded
    // bytes to `checked` in pieces that never cross one of these offsets,
    // each with its CRC32, in stream order with whatever still goes to the
    // sink of feed(). keepData false: the bytes themselves are not needed.
    // Returns false when not supported (everything goes to the sink).
    virtual bool setChecked(std::vector<std::uint64_t> cuts, bool keepData, CheckedSink checked)
    {
        (void)cuts; (void)keepData; (void)checked;
        return false;
    }

    // Optional zero-copy input: the next `size` bytes of the stream at
    // `data`, in memory that stays valid while `owner` lives (the decoder
    // keeps it until it is done with those bytes), with `headroom` writable
    // bytes in front of `data` where the decoder may put the end of earlier
    // input. Returns false, having done nothing, when not supported: the
    // caller then passes the same bytes to feed().
    virtual bool feedShared(std::shared_ptr<void> owner, std::uint8_t *data, std::size_t headroom, std::size_t size, bool end,
                            const Sink &sink)
    {
        (void)owner; (void)data; (void)headroom; (void)size; (void)end; (void)sink;
        return false;
    }
};

struct DecoderSpec {
    Method method = Method::Store;
    std::vector<std::uint8_t> properties;
    std::uint64_t unpackSize = 0;
};

// LZ4 and Zstd streams made of independent chunks are decoded in parallel
// batches on `backend` (GPU or CPU thread pool); everything else, and
// streams with dependent blocks, use a sequential streaming decoder.
// pipelined: a stream of several batches; one batch is decoded on another
// thread while the previous one goes to the sink and the next is read.
std::unique_ptr<StreamDecoder> createStreamDecoder(const DecoderSpec &spec, Backend *backend, std::size_t batchBytes,
                                                   bool pipelined = false);

// gzip file (RFC 1952): every member in turn, CRC32 and size of each checked.
std::unique_ptr<StreamDecoder> createGzipDecoder();

// x86 BCJ filter applied on top of a decoded stream (7z "BCJ" coder).
std::unique_ptr<StreamDecoder> createBcjDecoder(std::unique_ptr<StreamDecoder> inner);

bool canDecode(Method method);

} // namespace vyra
