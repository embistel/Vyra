// Backend micro-benchmark: compresses one in-memory batch repeatedly, from one
// or more threads (one backend instance each), then decompresses the chunks
// repeatedly, with no file I/O. GPU times include the PCIe transfers to and
// from page-locked host memory (what the archive pipeline pays), not CUDA
// start-up.
// usage: vyra_backend_bench <file> [threads] [batchMiB] [d = decompression only]
#include "core/backend.h"
#include "core/crc32.h"
#include "core/threadpool.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace vyra;

namespace {
std::size_t packedSize(const ChunkOutput &out)
{
    std::size_t total = 0;
    for (std::size_t i = 0; i < out.count(); ++i) total += out.chunkSize(i);
    return total;
}

// Decompresses chunks made once by `producer` with `backend`, `rounds` times.
void benchDecompress(Method method, Backend &producer, Backend &backend, const char *name, const std::vector<std::uint8_t> &data,
                     const std::vector<Span> &chunks)
{
    HostBuffer source(producer, data.size());
    std::memcpy(source.data(), data.data(), data.size());
    ChunkOutput packed;
    packed.data.setAllocator(&producer);
    producer.compress(method, 1, source.data(), chunks, packed);

    // Compressed chunks back to back in page-locked memory, like the decoder's staging buffer.
    HostBuffer input(backend, packedSize(packed)), output(backend, data.size());
    std::vector<Span> in, out;
    std::size_t at = 0;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        std::memcpy(input.data() + at, packed.chunk(i), packed.chunkSize(i));
        in.push_back({at, packed.chunkSize(i)});
        out.push_back({chunks[i].offset, chunks[i].size});
        at += packed.chunkSize(i);
    }
    std::vector<std::size_t> actual;
    backend.decompress(method, input.data(), in, output.data(), out, actual); // warm-up
    const bool correct = std::memcmp(output.data(), data.data(), data.size()) == 0;
    const int rounds = 8;
    const auto start = std::chrono::steady_clock::now();
    for (int r = 0; r < rounds; ++r) backend.decompress(method, input.data(), in, output.data(), out, actual);
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%-4s decompress %-8s %7.2f GiB/s%s\n", name, methodName(method), double(data.size()) * rounds / s / double(1u << 30),
                correct ? "" : "  OUTPUT DIFFERS");

    // Verification: CRC32 of every chunk computed by the backend, decoded
    // bytes not needed (the GPU keeps them on the device). From 1 and 3
    // threads at once (the GPU overlaps calls on different slots).
    std::vector<ChunkPiece> pieces;
    for (std::size_t i = 0; i < chunks.size(); ++i) pieces.push_back({std::uint32_t(i), 0, std::uint32_t(chunks[i].size)});
    for (int threads : {1, 3}) {
        std::vector<HostBuffer> outs;
        for (int t = 0; t < threads; ++t) outs.emplace_back(backend, data.size());
        std::atomic<bool> crcOk{true};
        auto verify = [&](int t, int count) {
            std::vector<std::size_t> sizes;
            std::vector<std::uint32_t> crcs;
            DecompressExtras extras;
            extras.pieces = &pieces;
            extras.crcs = &crcs;
            extras.discardOutput = true;
            for (int r = 0; r < count; ++r) {
                const bool computed = backend.decompressChecked(method, input.data(), in, outs[std::size_t(t)].data(), out, sizes, extras);
                if (r == 0 && computed && crcs.size() == chunks.size())
                    for (std::size_t i = 0; i < chunks.size(); i += 97)
                        if (crcs[i] != crc32Update(0, data.data() + chunks[i].offset, chunks[i].size)) crcOk = false;
            }
        };
        verify(0, 1); // warm-up
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<std::thread> ts;
        for (int t = 0; t < threads; ++t) ts.emplace_back(verify, t, rounds);
        for (auto &t : ts) t.join();
        const double sv = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%-4s verify x%d %-8s %7.2f GiB/s%s\n", name, threads, methodName(method),
                    double(data.size()) * rounds * threads / sv / double(1u << 30), crcOk ? "" : "  CRC DIFFERS");
    }
}
} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) { std::printf("usage: %s <file> [threads] [batchMiB]\n", argv[0]); return 1; }
    const int threads = argc > 2 ? std::atoi(argv[2]) : 1;
    const std::size_t batch = (argc > 3 ? std::size_t(std::atoi(argv[3])) : 128) << 20;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<std::uint8_t> data(batch);
    f.read(reinterpret_cast<char *>(data.data()), std::streamsize(batch));
    data.resize(std::size_t(f.gcount()));
    std::vector<Span> chunks;
    for (std::size_t off = 0; off < data.size(); off += 65536) chunks.push_back({off, std::min<std::size_t>(65536, data.size() - off)});

    ThreadPool pool;
    const bool decodeOnly = argc > 4 && std::string(argv[4]) == "d"; // 4th argument "d": skip compression
    for (Method method : {Method::LZ4, Method::Zstd, Method::Deflate}) {
        if (decodeOnly) break;
        for (bool gpu : {true, false}) {
            std::vector<std::unique_ptr<Backend>> backends;
            for (int t = 0; t < (gpu ? threads : 1); ++t) {
                auto b = gpu ? createGpuBackend(0) : createCpuBackend(pool);
                if (!b) break;
                backends.push_back(std::move(b));
            }
            if (backends.empty()) continue;
            // Pinned input per backend, like the real pipeline.
            std::vector<HostBuffer> inputs;
            for (auto &b : backends) {
                inputs.emplace_back(*b, data.size());
                std::copy(data.begin(), data.end(), inputs.back().data());
            }
            const int rounds = 8;
            std::atomic<std::uint64_t> outBytes{0};
            auto worker = [&](std::size_t k, bool measure) {
                ChunkOutput out;
                out.data.setAllocator(backends[k].get());
                for (int r = 0; r < rounds; ++r) {
                    backends[k]->compress(method, 1, inputs[k].data(), chunks, out);
                    if (measure && r == 0) outBytes += packedSize(out);
                }
            };
            worker(0, false); // warm-up
            const auto start = std::chrono::steady_clock::now();
            std::vector<std::thread> ts;
            for (std::size_t k = 0; k < backends.size(); ++k) ts.emplace_back(worker, k, true);
            for (auto &t : ts) t.join();
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            const double total = double(data.size()) * rounds * double(backends.size());
            std::printf("%-4s x%zu %-8s %7.2f GiB/s  ratio %.1f%%\n", gpu ? "GPU" : "CPU", backends.size(), methodName(method),
                        total / s / double(1u << 30), 100.0 * double(outBytes) / double(data.size()) / double(backends.size()));
        }
    }

    // Decompression of the same data. The GPU's chunks serve both decoders
    // (complete streams; CPU Deflate chunks are sync-flushed, not final).
    auto gpu = createGpuBackend(0);
    auto cpu = createCpuBackend(pool);
    for (Method method : {Method::LZ4, Method::Zstd, Method::Deflate}) {
        Backend &producer = gpu ? *gpu : *cpu;
        if (gpu) benchDecompress(method, producer, *gpu, "GPU", data, chunks);
        benchDecompress(method, producer, *cpu, "CPU", data, chunks);
    }
    return 0;
}
