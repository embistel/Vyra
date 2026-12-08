#include "core/streamdecoder.h"
#include "core/backend.h"
#include "core/crc32.h"
#include "core/framing.h"
#include "core/threadpool.h"

#include <Bra.h>
#include <Lzma2Dec.h>
#include <LzmaDec.h>
#include <lz4frame.h>
#include <zlib-ng.h>
#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace vyra {
namespace {

constexpr std::size_t kOutBlock = 1 << 20;

void *lzmaAlloc(ISzAllocPtr, size_t size) { return std::malloc(size); }
void lzmaFree(ISzAllocPtr, void *address) { std::free(address); }
const ISzAlloc kLzmaAlloc = {lzmaAlloc, lzmaFree};

class CopyDecoder final : public StreamDecoder {
public:
    void feed(const std::uint8_t *data, std::size_t size, bool, const Sink &sink) override
    {
        if (size) sink(data, size);
    }
};

class DeflateDecoder final : public StreamDecoder {
public:
    DeflateDecoder() : m_out(kOutBlock)
    {
        std::memset(&m_stream, 0, sizeof(m_stream));
        if (zng_inflateInit2(&m_stream, -15) != Z_OK) throw Error("zlib-ng inflate initialisation failed");
    }
    ~DeflateDecoder() override { zng_inflateEnd(&m_stream); }
    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        m_stream.next_in = data;
        m_stream.avail_in = std::uint32_t(size);
        while (!m_finished && (m_stream.avail_in > 0 || end)) {
            m_stream.next_out = m_out.data();
            m_stream.avail_out = std::uint32_t(m_out.size());
            const int rc = zng_inflate(&m_stream, Z_NO_FLUSH);
            const std::size_t produced = m_out.size() - m_stream.avail_out;
            if (produced) sink(m_out.data(), produced);
            if (rc == Z_STREAM_END) { m_finished = true; break; }
            if (rc == Z_BUF_ERROR && produced == 0) {
                if (end) throw Error("truncated Deflate stream");
                break;
            }
            if (rc != Z_OK && rc != Z_BUF_ERROR) throw Error("corrupt Deflate data");
        }
        if (end && !m_finished) throw Error("truncated Deflate stream");
    }

private:
    zng_stream m_stream;
    std::vector<std::uint8_t> m_out;
    bool m_finished = false;
};

// gzip: zlib parses each member's header and checks its CRC32 and size;
// members follow each other (multi-member files such as pigz/ParlZip output).
// Zero bytes after the last member (tape padding) are ignored.
class GzipDecoder final : public StreamDecoder {
public:
    GzipDecoder() : m_out(kOutBlock)
    {
        std::memset(&m_stream, 0, sizeof(m_stream));
        if (zng_inflateInit2(&m_stream, 15 + 16) != Z_OK) throw Error("zlib-ng inflate initialisation failed");
    }
    ~GzipDecoder() override { zng_inflateEnd(&m_stream); }
    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        m_stream.next_in = data;
        m_stream.avail_in = std::uint32_t(size);
        for (;;) {
            if (!m_inMember) {
                while (m_stream.avail_in && *m_stream.next_in == 0) {
                    ++m_stream.next_in;
                    --m_stream.avail_in;
                    m_padding = true;
                }
                if (!m_stream.avail_in) break;
                if (m_padding) throw Error("unexpected data after the end of the gzip file");
                if (m_members && zng_inflateReset(&m_stream) != Z_OK) throw Error("zlib-ng inflate reset failed");
                m_inMember = true;
            }
            m_stream.next_out = m_out.data();
            m_stream.avail_out = std::uint32_t(m_out.size());
            const int rc = zng_inflate(&m_stream, Z_NO_FLUSH);
            const std::size_t produced = m_out.size() - m_stream.avail_out;
            if (produced) sink(m_out.data(), produced);
            if (rc == Z_STREAM_END) {
                m_inMember = false;
                ++m_members;
                continue;
            }
            if (rc == Z_BUF_ERROR || (rc == Z_OK && !m_stream.avail_in && m_stream.avail_out)) {
                if (!m_stream.avail_in) break; // needs more input
                continue;
            }
            if (rc != Z_OK) throw Error(rc == Z_DATA_ERROR && m_stream.msg ? std::string("corrupt gzip data: ") + m_stream.msg : "corrupt gzip data");
        }
        if (end && (m_inMember || m_members == 0)) throw Error(m_members ? "truncated gzip file" : "not a gzip file");
    }

private:
    zng_stream m_stream;
    std::vector<std::uint8_t> m_out;
    bool m_inMember = false;
    bool m_padding = false;
    std::size_t m_members = 0;
};

class LzmaDecoder final : public StreamDecoder {
public:
    LzmaDecoder(const std::vector<std::uint8_t> &props, std::uint64_t unpackSize, bool lzma2)
        : m_lzma2(lzma2), m_remaining(unpackSize), m_out(kOutBlock)
    {
        if (lzma2) {
            if (props.size() != 1) throw Error("invalid LZMA2 properties");
            Lzma2Dec_CONSTRUCT(&m_dec2);
            if (Lzma2Dec_Allocate(&m_dec2, props[0], &kLzmaAlloc) != SZ_OK) throw Error("invalid LZMA2 properties");
            Lzma2Dec_Init(&m_dec2);
        } else {
            if (props.size() != 5) throw Error("invalid LZMA properties");
            LzmaDec_CONSTRUCT(&m_dec);
            if (LzmaDec_Allocate(&m_dec, props.data(), 5, &kLzmaAlloc) != SZ_OK) throw Error("invalid LZMA properties");
            LzmaDec_Init(&m_dec);
        }
    }
    ~LzmaDecoder() override
    {
        if (m_lzma2) Lzma2Dec_Free(&m_dec2, &kLzmaAlloc);
        else LzmaDec_Free(&m_dec, &kLzmaAlloc);
    }
    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        while (m_remaining > 0) {
            SizeT outLen = SizeT(std::min<std::uint64_t>(m_out.size(), m_remaining));
            SizeT inLen = size;
            ELzmaStatus status;
            const SRes rc = m_lzma2
                ? Lzma2Dec_DecodeToBuf(&m_dec2, m_out.data(), &outLen, data, &inLen, LZMA_FINISH_ANY, &status)
                : LzmaDec_DecodeToBuf(&m_dec, m_out.data(), &outLen, data, &inLen, LZMA_FINISH_ANY, &status);
            if (rc != SZ_OK) throw Error("corrupt LZMA data");
            data += inLen;
            size -= inLen;
            if (outLen) {
                sink(m_out.data(), outLen);
                m_remaining -= outLen;
            }
            if (status == LZMA_STATUS_FINISHED_WITH_MARK) break;
            if (inLen == 0 && outLen == 0) {
                if (end) throw Error("truncated LZMA stream");
                break;
            }
        }
        if (end && m_remaining) throw Error("truncated LZMA stream");
    }

private:
    bool m_lzma2;
    CLzmaDec m_dec{};
    CLzma2Dec m_dec2{};
    std::uint64_t m_remaining;
    std::vector<std::uint8_t> m_out;
};

class Lz4StreamDecoder final : public StreamDecoder {
public:
    Lz4StreamDecoder() : m_out(4 << 20)
    {
        if (LZ4F_isError(LZ4F_createDecompressionContext(&m_ctx, LZ4F_VERSION))) throw Error("LZ4 initialisation failed");
    }
    ~Lz4StreamDecoder() override { LZ4F_freeDecompressionContext(m_ctx); }
    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        while (size > 0) {
            std::size_t outLen = m_out.size();
            std::size_t inLen = size;
            const std::size_t hint = LZ4F_decompress(m_ctx, m_out.data(), &outLen, data, &inLen, nullptr);
            if (LZ4F_isError(hint)) throw Error(std::string("corrupt LZ4 data: ") + LZ4F_getErrorName(hint));
            data += inLen;
            size -= inLen;
            if (outLen) sink(m_out.data(), outLen);
            m_idle = hint == 0;
            if (inLen == 0 && outLen == 0) break;
        }
        // Drain output still buffered inside the context.
        for (;;) {
            std::size_t outLen = m_out.size(), inLen = 0;
            const std::size_t hint = LZ4F_decompress(m_ctx, m_out.data(), &outLen, nullptr, &inLen, nullptr);
            if (LZ4F_isError(hint)) throw Error("corrupt LZ4 data");
            if (!outLen) break;
            sink(m_out.data(), outLen);
        }
        if (end && !m_idle) throw Error("truncated LZ4 stream");
    }

private:
    LZ4F_dctx *m_ctx = nullptr;
    std::vector<std::uint8_t> m_out;
    bool m_idle = true;
};

class ZstdStreamDecoder final : public StreamDecoder {
public:
    ZstdStreamDecoder() : m_out(ZSTD_DStreamOutSize())
    {
        m_ctx = ZSTD_createDStream();
        if (!m_ctx) throw Error("Zstd initialisation failed");
        ZSTD_DCtx_setParameter(m_ctx, ZSTD_d_windowLogMax, 31);
    }
    ~ZstdStreamDecoder() override { ZSTD_freeDStream(m_ctx); }
    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        ZSTD_inBuffer in{data, size, 0};
        for (;;) {
            ZSTD_outBuffer out{m_out.data(), m_out.size(), 0};
            const std::size_t rc = ZSTD_decompressStream(m_ctx, &out, &in);
            if (ZSTD_isError(rc)) throw Error(std::string("corrupt Zstd data: ") + ZSTD_getErrorName(rc));
            if (out.pos) sink(m_out.data(), out.pos);
            m_frameDone = rc == 0;
            if (in.pos == in.size && out.pos < out.size) break;
        }
        if (end && !m_frameDone) throw Error("truncated Zstd stream");
    }

private:
    ZSTD_DStream *m_ctx = nullptr;
    std::vector<std::uint8_t> m_out;
    bool m_frameDone = true;
};

// Growable byte buffer whose storage comes from the backend (pinned memory
// for the GPU, so uploads run at full speed).
class StagingBuffer {
public:
    explicit StagingBuffer(Backend &backend) : m_backend(backend) {}
    std::uint8_t *data() const { return m_buffer.data(); }
    std::size_t size() const { return m_size; }
    void clear() { m_size = 0; }
    void append(const std::uint8_t *p, std::size_t n)
    {
        reserve(m_size + n);
        if (n) std::memcpy(m_buffer.data() + m_size, p, n);
        m_size += n;
    }
    void consume(std::size_t n)
    {
        if (n >= m_size) { m_size = 0; return; }
        std::memmove(m_buffer.data(), m_buffer.data() + n, m_size - n);
        m_size -= n;
    }
    void reserve(std::size_t n)
    {
        if (n <= m_buffer.size()) return;
        HostBuffer grown(m_backend, std::max(n, m_buffer.size() * 2));
        if (m_size) std::memcpy(grown.data(), m_buffer.data(), m_size);
        m_buffer = std::move(grown);
    }

private:
    Backend &m_backend;
    HostBuffer m_buffer;
    std::size_t m_size = 0;
};

// Splits LZ4/Zstd frames into independent chunks and decodes them in large
// batches on the backend. Switches to a streaming decoder at the first frame
// that cannot be split.
//
// Pipelined, batches ("jobs") decode on worker threads (several at once on a
// GPU, which overlaps their transfers and kernels) while the caller reads on
// and hands finished jobs to the sink in order. With setChecked() the
// backend also computes the CRC32 of every piece of the decoded stream
// between item boundaries, so the consumer only combines CRCs, and in a
// verification pass the GPU never sends the decoded bytes back.
class ChunkedDecoder final : public StreamDecoder {
public:
    ChunkedDecoder(Method method, Backend &backend, std::size_t batchBytes, bool pipelined)
        : m_method(method), m_backend(backend), m_batchBytes(batchBytes),
          // Smaller reads per job when pipelined, so reading overlaps decoding
          // from the first job on (a quarter batch of compressed input is
          // about one batch decoded for typical data).
          m_fillBytes(pipelined ? std::max<std::size_t>(batchBytes / 4, std::size_t(1) << 20) : batchBytes),
          m_parser(method == Method::LZ4 ? FrameParser::Kind::LZ4 : FrameParser::Kind::Zstd)
    {
        m_gpuLost.store(!backend.alive(), std::memory_order_relaxed);
        m_deviceChecks = !m_gpuLost.load(std::memory_order_relaxed) && backend.info().gpu;
        if (pipelined) m_workerCount = workersFor(m_deviceChecks);
        m_pending = takeFill();
    }
    ~ChunkedDecoder() override
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
            m_todo.clear();
        }
        m_changed.notify_all();
        for (auto &t : m_workers) t.join();
    }


    bool setChecked(std::vector<std::uint64_t> cuts, bool keepData, CheckedSink checked) override
    {
        m_cuts = std::move(cuts);
        m_keepData = keepData;
        m_checked = std::move(checked);
        m_predict = static_cast<bool>(m_checked);
        return true;
    }

    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        if (m_fallback) { m_fallback->feed(data, size, end, sink); return; }
        m_pending->buffer.append(data, size);
        deliverDone(sink, false);
        if (!end && m_pending->buffer.size() < m_fillBytes) return;
        process(end, sink);
    }

    // The caller's block becomes a fill as it is, with the unparsed end of
    // the previous input moved into its headroom.
    bool feedShared(std::shared_ptr<void> owner, std::uint8_t *data, std::size_t headroom, std::size_t size, bool end,
                    const Sink &sink) override
    {
        const std::size_t carried = m_pending->buffer.size();
        if (m_fallback || carried > headroom) {
            feed(data, size, end, sink);
            return true;
        }
        deliverDone(sink, false);
        std::uint8_t *start = data - carried;
        if (carried) std::memcpy(start, m_pending->buffer.data(), carried);
        m_pending->buffer.clear();
        auto fill = std::make_shared<Fill>(m_backend);
        fill->owner = std::move(owner);
        fill->external = start;
        fill->externalSize = carried + size;
        std::vector<FramedChunk> chunks;
        const std::size_t consumed = m_parser.parse(fill->data(), fill->size(), chunks);
        m_pending->buffer.append(fill->data() + consumed, fill->size() - consumed);
        if (!chunks.empty()) {
            fill->chunks = std::move(chunks);
            submit(std::move(fill), sink);
        }
        if (m_parser.fallback()) {
            startFallback(end, sink);
            return true;
        }
        if (end || m_pending->buffer.size() >= m_fillBytes) process(end, sink);
        return true;
    }

private:
    // Parses and submits what m_pending holds (at least a fill, or the end).
    void process(bool end, const Sink &sink)
    {
        for (;;) {
            std::vector<FramedChunk> chunks;
            const std::size_t consumed = m_parser.parse(m_pending->buffer.data(), m_pending->buffer.size(), chunks);
            if (!chunks.empty()) {
                // The parsed bytes stay with their jobs; the rest starts the next fill.
                std::shared_ptr<Fill> fill = m_pending;
                fill->chunks = std::move(chunks);
                m_pending = takeFill();
                m_pending->buffer.append(fill->buffer.data() + consumed, fill->buffer.size() - consumed);
                submit(std::move(fill), sink);
            } else {
                m_pending->buffer.consume(consumed);
            }
            if (m_parser.fallback()) {
                startFallback(end, sink);
                return;
            }
            if (consumed == 0) break;
            if (!end && m_pending->buffer.size() < m_fillBytes) break;
        }
        if (end) {
            drain(sink);
            if (m_pending->buffer.size() || !m_parser.betweenFrames()) throw Error("truncated compressed stream");
        }
    }

    // From the first frame that cannot be split on: a streaming decoder.
    void startFallback(bool end, const Sink &sink)
    {
        drain(sink);
        m_fallback = m_method == Method::LZ4 ? std::unique_ptr<StreamDecoder>(new Lz4StreamDecoder)
                                             : std::unique_ptr<StreamDecoder>(new ZstdStreamDecoder);
        m_fallback->feed(m_pending->buffer.data(), m_pending->buffer.size(), end, sink);
        m_pending->buffer.clear();
    }

    // Compressed input and the chunks parsed from it: in the decoder's own
    // buffer, or in the caller's memory (feedShared).
    struct Fill {
        explicit Fill(Backend &backend) : buffer(backend) {}
        const std::uint8_t *data() const { return external ? external : buffer.data(); }
        std::size_t size() const { return external ? externalSize : buffer.size(); }
        StagingBuffer buffer;
        std::shared_ptr<void> owner; // holds `external`
        const std::uint8_t *external = nullptr;
        std::size_t externalSize = 0;
        std::vector<FramedChunk> chunks;
        int jobsLeft = 0;
    };
    // One backend call: chunks [first, last) of a fill.
    struct Job {
        std::shared_ptr<Fill> fill;
        std::size_t first = 0, last = 0, capacity = 0;
        std::unique_ptr<HostBuffer> out;
        std::vector<std::size_t> slot, produced;
        // CRC pieces, placed at submission by the expected decoded sizes
        // (exact for Zstd frames, full LZ4 blocks and stored blocks) from
        // the expected start of the job; checked when the job is delivered.
        bool hasPieces = false;
        std::uint64_t start = 0;
        std::uint64_t generation = 0; // m_generation when placed
        std::vector<std::size_t> expected;
        std::vector<ChunkPiece> pieces; // chunk = index within the job
        std::vector<std::uint32_t> crcs;
        bool computed = false; // the backend computed the CRCs
        std::exception_ptr error;
    };

    // The CPU backend already uses every core for one job; a GPU overlaps
    // the transfers and kernels of several.
    static std::size_t workersFor(bool gpu)
    {
        int workers = gpu ? 3 : 1;
        if (const char *v = std::getenv("VYRA_DECODE_WORKERS")) workers = std::clamp(std::atoi(v), 1, 4);
        return std::size_t(workers);
    }

    std::shared_ptr<Fill> takeFill()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_freeFills.empty()) return std::make_shared<Fill>(m_backend);
        std::shared_ptr<Fill> fill = std::move(m_freeFills.back());
        m_freeFills.pop_back();
        fill->buffer.clear();
        fill->chunks.clear();
        return fill;
    }
    std::unique_ptr<HostBuffer> takeOutput(std::size_t bytes)
    {
        std::unique_ptr<HostBuffer> out;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_freeOutputs.empty()) {
                out = std::move(m_freeOutputs.back());
                m_freeOutputs.pop_back();
            }
        }
        if (!out) out = std::make_unique<HostBuffer>();
        if (out->size() < bytes) out->reset(m_backend, std::max(bytes, m_batchBytes));
        return out;
    }
    std::size_t maxInflight() const { return m_workerCount + 1; }

    void submit(std::shared_ptr<Fill> fill, const Sink &sink)
    {
        // Group chunks so the decoded batch stays within the batch size.
        std::vector<std::unique_ptr<Job>> jobs;
        const auto &chunks = fill->chunks;
        for (std::size_t first = 0; first < chunks.size();) {
            auto job = std::make_unique<Job>();
            std::size_t last = first, capacity = 0;
            while (last < chunks.size() && (last == first || capacity + chunks[last].capacity <= m_batchBytes))
                capacity += chunks[last++].capacity;
            job->fill = fill;
            job->first = first;
            job->last = last;
            job->capacity = capacity;
            if (m_predict) placePieces(*job);
            jobs.push_back(std::move(job));
            first = last;
        }
        fill->jobsLeft = int(jobs.size());
        fill.reset();
        for (auto &job : jobs) {
            if (m_workerCount == 0) {
                runJob(*job);
                deliver(std::move(job), sink);
                continue;
            }
            while (m_workers.size() < m_workerCount) m_workers.emplace_back([this] { workLoop(); });
            while (inflight() >= maxInflight()) deliverDone(sink, true);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_todo.push_back(std::move(job));
                ++m_inflight;
            }
            m_changed.notify_all();
        }
    }

    void placePieces(Job &job)
    {
        const auto &chunks = job.fill->chunks;
        const std::size_t n = job.last - job.first;
        job.hasPieces = true;
        job.start = m_expectedPosition;
        job.generation = m_generation;
        job.expected.resize(n);
        for (std::size_t k = 0; k < n; ++k) {
            const FramedChunk &c = chunks[job.first + k];
            job.expected[k] = c.raw ? c.size : c.capacity;
            m_expectedPosition += job.expected[k];
        }
        piecesAt(job.start, job.expected, job.pieces);
    }

    // CRC pieces of chunks of the given decoded sizes starting at `start`
    // in the stream: each chunk split where an item ends inside it.
    void piecesAt(std::uint64_t start, const std::vector<std::size_t> &sizes, std::vector<ChunkPiece> &pieces) const
    {
        pieces.clear();
        for (std::size_t k = 0; k < sizes.size(); ++k) {
            const std::size_t size = sizes[k];
            std::uint32_t begin = 0;
            for (auto cut = std::upper_bound(m_cuts.begin(), m_cuts.end(), start); cut != m_cuts.end() && *cut < start + size; ++cut) {
                const auto at = std::uint32_t(*cut - start);
                pieces.push_back({std::uint32_t(k), begin, at});
                begin = at;
            }
            pieces.push_back({std::uint32_t(k), begin, std::uint32_t(size)});
            start += size;
        }
    }

    std::size_t inflight()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_inflight;
    }

    // Hands finished jobs to the sink in submission order; with wait, at
    // least one.
    void deliverDone(const Sink &sink, bool wait)
    {
        for (;;) {
            std::unique_ptr<Job> job;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                auto ready = [&] { return !m_done.empty() && m_doneReady.front(); };
                if (wait) m_changed.wait(lock, [&] { return ready() || m_inflight == 0; });
                if (!ready()) return;
                job = std::move(m_done.front());
                m_done.pop_front();
                m_doneReady.pop_front();
                ++m_delivered;
                --m_inflight;
            }
            deliver(std::move(job), sink);
            wait = false;
        }
    }
    void drain(const Sink &sink)
    {
        while (inflight() > 0) deliverDone(sink, true);
    }

    // Workers finish out of order; m_done keeps submission order (a slot is
    // reserved when a job is taken, filled when it is done).
    void workLoop()
    {
        for (;;) {
            std::unique_ptr<Job> job;
            std::size_t place = 0;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_changed.wait(lock, [&] { return m_stop || !m_todo.empty(); });
                if (m_stop) return;
                job = std::move(m_todo.front());
                m_todo.pop_front();
                place = m_taken++;
                m_done.emplace_back();
                m_doneReady.push_back(false);
            }
            try {
                runJob(*job);
            } catch (...) {
                job->error = std::current_exception();
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const std::size_t i = place - m_delivered;
                m_done[i] = std::move(job);
                m_doneReady[i] = true;
            }
            m_changed.notify_all();
        }
    }

    Backend &fallbackCpuLocked()
    {
        if (!m_fallbackPool) {
            m_fallbackPool = std::make_unique<ThreadPool>();
            m_fallbackBackend = createCpuBackend(*m_fallbackPool);
        }
        return *m_fallbackBackend;
    }

    void runFallbackDecompress(const std::uint8_t *base, const std::vector<Span> &in, std::uint8_t *out,
                               const std::vector<Span> &outs, std::vector<std::size_t> &actual,
                               const std::vector<ChunkPiece> *pieces, std::vector<std::uint32_t> *crcs,
                               bool &computed)
    {
        std::lock_guard<std::mutex> lock(m_fallbackMutex);
        Backend &cpu = fallbackCpuLocked();
        if (pieces && crcs) {
            DecompressExtras extras;
            extras.pieces = pieces;
            extras.crcs = crcs;
            extras.discardOutput = false;
            computed = cpu.decompressChecked(m_method, base, in, out, outs, actual, extras);
        } else {
            cpu.decompress(m_method, base, in, out, outs, actual);
        }
    }

    // Decodes a job (on a worker when pipelined).
    void runJob(Job &job)
    {
        const auto &chunks = job.fill->chunks;
        const std::uint8_t *base = job.fill->data();
        const std::size_t n = job.last - job.first;
        const bool useFallback = m_gpuLost.load(std::memory_order_acquire) || !m_backend.alive();
        if (useFallback) m_gpuLost.store(true, std::memory_order_release);
        // Verification on a GPU: decoded bytes stay on the device, so no
        // host output (stored blocks are checked where they are).
        const bool hostOutput = !(job.hasPieces && !m_keepData && m_deviceChecks && !useFallback);
        std::uint8_t *out = nullptr;
        if (hostOutput) {
            job.out = takeOutput(job.capacity);
            out = job.out->data();
        }
        job.slot.assign(n, 0);
        job.produced.assign(n, 0);
        std::vector<Span> in, outs;
        std::vector<std::size_t> index; // job chunk of each backend chunk
        std::vector<std::size_t> backendOf(n, SIZE_MAX);
        std::size_t offset = 0;
        for (std::size_t k = 0; k < n; ++k) {
            const FramedChunk &c = chunks[job.first + k];
            job.slot[k] = offset;
            if (c.raw) {
                if (c.size > c.capacity) throw Error("invalid stored block");
                if (out) std::memcpy(out + offset, base + c.offset, c.size);
                job.produced[k] = c.size;
            } else if (c.capacity) {
                backendOf[k] = in.size();
                in.push_back({c.offset, c.size});
                outs.push_back({offset, c.capacity});
                index.push_back(k);
            }
            offset += c.capacity;
        }
        std::vector<ChunkPiece> backendPieces;
        std::vector<std::size_t> backendPieceOf(job.pieces.size(), SIZE_MAX);
        for (std::size_t p = 0; p < job.pieces.size(); ++p) {
            const ChunkPiece &piece = job.pieces[p];
            if (backendOf[piece.chunk] == SIZE_MAX) continue;
            backendPieceOf[p] = backendPieces.size();
            backendPieces.push_back({std::uint32_t(backendOf[piece.chunk]), piece.begin, piece.end});
        }
        std::vector<std::size_t> actual;
        std::vector<std::uint32_t> backendCrcs;
        job.computed = in.empty(); // stored blocks only: CRCs below
        if (!in.empty()) {
            const auto *piecesPtr = job.hasPieces ? &backendPieces : nullptr;
            auto *crcsPtr = job.hasPieces ? &backendCrcs : nullptr;
            if (useFallback) {
                runFallbackDecompress(base, in, out, outs, actual, piecesPtr, crcsPtr, job.computed);
            } else {
                try {
                    if (job.hasPieces) {
                        DecompressExtras extras;
                        extras.pieces = &backendPieces;
                        extras.crcs = &backendCrcs;
                        extras.discardOutput = !m_keepData;
                        job.computed = m_backend.decompressChecked(m_method, base, in, out, outs, actual, extras);
                    } else {
                        m_backend.decompress(m_method, base, in, out, outs, actual);
                    }
                } catch (const BackendLost &) {
                    m_gpuLost.store(true, std::memory_order_release);
                    if (!out) {
                        job.out = takeOutput(job.capacity);
                        out = job.out->data();
                        for (std::size_t k = 0; k < n; ++k) {
                            const FramedChunk &c = chunks[job.first + k];
                            if (c.raw && c.size) std::memcpy(out + job.slot[k], base + c.offset, c.size);
                        }
                    }
                    runFallbackDecompress(base, in, out, outs, actual, piecesPtr, crcsPtr, job.computed);
                }
            }
            for (std::size_t k = 0; k < index.size(); ++k) job.produced[index[k]] = actual[k];
        }
        if (job.hasPieces && job.computed) {
            job.crcs.assign(job.pieces.size(), 0);
            for (std::size_t p = 0; p < job.pieces.size(); ++p) {
                const ChunkPiece &piece = job.pieces[p];
                if (backendPieceOf[p] != SIZE_MAX) {
                    job.crcs[p] = backendCrcs[backendPieceOf[p]];
                } else {
                    const std::size_t produced = job.produced[piece.chunk];
                    const std::size_t b = std::min<std::size_t>(piece.begin, produced), e = std::min<std::size_t>(piece.end, produced);
                    // Stored block: its bytes are the input's.
                    const std::uint8_t *bytes = out ? out + job.slot[piece.chunk] : base + chunks[job.first + piece.chunk].offset;
                    if (e > b) job.crcs[p] = crc32Update(0, bytes + b, e - b);
                }
            }
        }
    }

    // Whether the job's pieces were placed right: they split its chunks
    // where items end, counted from where the stream really was (a job
    // placed from a wrong start is still right when no item ends inside it
    // or they all end at the same offsets), and a chunk shorter than
    // expected is the job's last (the end of an LZ4 frame) with no item
    // ending in the missing part.
    bool piecesValid(const Job &job) const
    {
        if (!job.hasPieces || !job.computed) return false;
        if (job.start != m_position) {
            std::vector<ChunkPiece> actual;
            piecesAt(m_position, job.expected, actual);
            if (actual.size() != job.pieces.size()) return false;
            for (std::size_t p = 0; p < actual.size(); ++p)
                if (actual[p].chunk != job.pieces[p].chunk || actual[p].begin != job.pieces[p].begin || actual[p].end != job.pieces[p].end)
                    return false;
        }
        const std::size_t n = job.last - job.first;
        std::uint64_t start = m_position;
        for (std::size_t k = 0; k < n; ++k) {
            if (job.produced[k] != job.expected[k]) {
                if (k + 1 != n || job.produced[k] > job.expected[k]) return false;
                auto cut = std::upper_bound(m_cuts.begin(), m_cuts.end(), start + job.produced[k]);
                if (cut != m_cuts.end() && *cut <= start + job.expected[k]) return false;
            }
            start += job.expected[k];
        }
        return true;
    }

    void deliver(std::unique_ptr<Job> job, const Sink &sink)
    {
        struct Release {
            ChunkedDecoder &self;
            Job &job;
            ~Release()
            {
                std::lock_guard<std::mutex> lock(self.m_mutex);
                // The caller's memory goes back as soon as its last job is done.
                if (job.fill && --job.fill->jobsLeft == 0 && !job.fill->owner && self.m_freeFills.size() < 4)
                    self.m_freeFills.push_back(std::move(job.fill));
                job.fill.reset();
                if (job.out && self.m_freeOutputs.size() < self.maxInflight() + 1) self.m_freeOutputs.push_back(std::move(job.out));
            }
        } release{*this, *job};
        if (job->error) std::rethrow_exception(job->error);
        const std::size_t n = job->last - job->first;
        std::uint64_t total = 0;
        for (std::size_t p : job->produced) total += p;
        const bool valid = piecesValid(*job);
        if (job->hasPieces) {
            // Later jobs are placed from where the stream really is: a short
            // LZ4 block (a frame or an encoder batch ended there) only costs
            // the jobs already placed that it moved an item end in.
            std::uint64_t expectedTotal = 0;
            for (std::size_t e : job->expected) expectedTotal += e;
            const bool rightStart = job->generation == m_generation; // no correction since it was placed
            if (expectedTotal != total) {
                m_expectedPosition = m_expectedPosition - expectedTotal + total;
                ++m_generation;
            }
            // The backend does not compute CRCs, or jobs placed from the
            // right start are still wrong (LZ4 blocks often shorter than
            // their maximum): stop placing pieces.
            if (valid) m_failures = 0;
            else if (!job->computed || (rightStart && ++m_failures >= 3)) m_predict = false;
        }
        if (job->hasPieces && !valid) {
            // This job's decoded bytes may not be here (verification on the
            // GPU): decode them again, plainly.
            if (!m_keepData && job->computed) {
                if (!job->out) job->out = takeOutput(job->capacity);
                std::vector<Span> in, outs;
                std::vector<std::size_t> index, actual;
                for (std::size_t k = 0; k < n; ++k) {
                    const FramedChunk &c = job->fill->chunks[job->first + k];
                    if (!c.capacity) continue;
                    if (c.raw) {
                        std::memcpy(job->out->data() + job->slot[k], job->fill->data() + c.offset, c.size);
                        continue;
                    }
                    in.push_back({c.offset, c.size});
                    outs.push_back({job->slot[k], c.capacity});
                    index.push_back(k);
                }
                if (!in.empty()) {
                    bool dummyComputed = false;
                    if (m_gpuLost.load(std::memory_order_acquire) || !m_backend.alive()) {
                        m_gpuLost.store(true, std::memory_order_release);
                        runFallbackDecompress(job->fill->data(), in, job->out->data(), outs, actual, nullptr, nullptr, dummyComputed);
                    } else {
                        try {
                            m_backend.decompress(m_method, job->fill->data(), in, job->out->data(), outs, actual);
                        } catch (const BackendLost &) {
                            m_gpuLost.store(true, std::memory_order_release);
                            runFallbackDecompress(job->fill->data(), in, job->out->data(), outs, actual, nullptr, nullptr, dummyComputed);
                        }
                    }
                }
            }
        }
        const std::uint8_t *out = job->out ? job->out->data() : nullptr;
        if (valid) {
            for (std::size_t p = 0; p < job->pieces.size(); ++p) {
                const ChunkPiece &piece = job->pieces[p];
                const std::size_t produced = job->produced[piece.chunk];
                const std::size_t b = std::min<std::size_t>(piece.begin, produced), e = std::min<std::size_t>(piece.end, produced);
                if (e > b) m_checked(m_keepData && out ? out + job->slot[piece.chunk] + b : nullptr, e - b, job->crcs[p]);
            }
        } else {
            for (std::size_t k = 0; k < n; ++k)
                if (job->produced[k]) sink(out + job->slot[k], job->produced[k]);
        }
        m_position += total;
    }

    Method m_method;
    Backend &m_backend;
    std::size_t m_batchBytes;
    std::size_t m_fillBytes;
    std::size_t m_workerCount = 0; // 0: jobs run on the caller
    FrameParser m_parser;
    std::shared_ptr<Fill> m_pending;
    std::unique_ptr<StreamDecoder> m_fallback;
    // setChecked
    std::vector<std::uint64_t> m_cuts;
    bool m_keepData = true;
    CheckedSink m_checked;
    bool m_predict = false;                 // place CRC pieces for new jobs
    bool m_deviceChecks = false;            // the backend is a GPU (computes CRCs where it decodes)
    std::uint64_t m_expectedPosition = 0;   // where the next job starts, by expected sizes (caller)
    std::uint64_t m_generation = 0;         // corrections of m_expectedPosition so far
    int m_failures = 0;                     // jobs in a row placed wrong from a right start
    std::uint64_t m_position = 0;           // decoded bytes delivered so far (caller)
    // workers
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<std::unique_ptr<Job>> m_todo, m_done;
    std::deque<bool> m_doneReady;
    std::size_t m_inflight = 0, m_taken = 0, m_delivered = 0;
    bool m_stop = false;
    std::vector<std::shared_ptr<Fill>> m_freeFills;
    std::vector<std::unique_ptr<HostBuffer>> m_freeOutputs;
    std::vector<std::thread> m_workers;
    std::atomic<bool> m_gpuLost{false};
    std::mutex m_fallbackMutex;
    std::unique_ptr<ThreadPool> m_fallbackPool;
    std::unique_ptr<Backend> m_fallbackBackend;
};

class BcjDecoder final : public StreamDecoder {
public:
    explicit BcjDecoder(std::unique_ptr<StreamDecoder> inner) : m_inner(std::move(inner)) {}
    void feed(const std::uint8_t *data, std::size_t size, bool end, const Sink &sink) override
    {
        m_inner->feed(data, size, end, [&](const std::uint8_t *p, std::size_t n) {
            m_buffer.insert(m_buffer.end(), p, p + n);
            Byte *begin = m_buffer.data();
            Byte *stop = z7_BranchConvSt_X86_Dec(begin, m_buffer.size(), m_pc, &m_state);
            const std::size_t done = std::size_t(stop - begin);
            if (done) {
                sink(m_buffer.data(), done);
                m_pc += std::uint32_t(done);
                m_buffer.erase(m_buffer.begin(), m_buffer.begin() + std::ptrdiff_t(done));
            }
        });
        if (end && !m_buffer.empty()) {
            sink(m_buffer.data(), m_buffer.size()); // trailing bytes shorter than an instruction
            m_buffer.clear();
        }
    }

private:
    std::unique_ptr<StreamDecoder> m_inner;
    std::vector<std::uint8_t> m_buffer;
    std::uint32_t m_pc = 0;
    std::uint32_t m_state = Z7_BRANCH_CONV_ST_X86_STATE_INIT_VAL;
};

} // namespace

std::unique_ptr<StreamDecoder> createGzipDecoder() { return std::make_unique<GzipDecoder>(); }

bool canDecode(Method method)
{
    switch (method) {
    case Method::Store: case Method::Deflate: case Method::LZ4: case Method::Zstd:
    case Method::LZMA: case Method::LZMA2: case Method::BCJ:
        return true;
    default:
        return false;
    }
}

std::unique_ptr<StreamDecoder> createStreamDecoder(const DecoderSpec &spec, Backend *backend, std::size_t batchBytes, bool pipelined)
{
    switch (spec.method) {
    case Method::Store: return std::make_unique<CopyDecoder>();
    case Method::Deflate: return std::make_unique<DeflateDecoder>();
    case Method::LZMA: return std::make_unique<LzmaDecoder>(spec.properties, spec.unpackSize, false);
    case Method::LZMA2: return std::make_unique<LzmaDecoder>(spec.properties, spec.unpackSize, true);
    case Method::LZ4:
        if (backend) return std::make_unique<ChunkedDecoder>(Method::LZ4, *backend, batchBytes, pipelined);
        return std::make_unique<Lz4StreamDecoder>();
    case Method::Zstd:
        if (backend) return std::make_unique<ChunkedDecoder>(Method::Zstd, *backend, batchBytes, pipelined);
        return std::make_unique<ZstdStreamDecoder>();
    default:
        throw Error(std::string("unsupported compression method: ") + methodName(spec.method));
    }
}

std::unique_ptr<StreamDecoder> createBcjDecoder(std::unique_ptr<StreamDecoder> inner)
{
    return std::make_unique<BcjDecoder>(std::move(inner));
}

} // namespace vyra
