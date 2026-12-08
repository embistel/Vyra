// Core round-trip tests: every format x method x backend (gz / lz4: one
// output per file), plus the Deflate joiner, path safety and cancellation.
// Usage: vyra_tests <work-dir>
#include "core/archive.h"
#include "core/backend.h"
#include "core/crc32.h"
#include "core/deflatestream.h"
#include "core/fileio.h"
#include "core/framing.h"
#include "core/sevenz.h"
#include "core/streamdecoder.h"
#include "core/threadpool.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

using namespace vyra;

namespace {
int g_failures = 0;

#define CHECK(cond) do { if (!(cond)) { ++g_failures; std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; } } while (0)

std::vector<std::uint8_t> textLike(std::size_t size, unsigned seed)
{
    static const char *words[] = {"vyra ", "gpu ", "archive ", "nvcomp ", "deflate ", "lz4 ", "zstd ", "7z ", "zip ", "\n"};
    std::mt19937 rng(seed);
    std::vector<std::uint8_t> out;
    out.reserve(size);
    while (out.size() < size) {
        const char *w = words[rng() % 10];
        out.insert(out.end(), w, w + std::strlen(w));
        if (rng() % 17 == 0) out.push_back(std::uint8_t(rng()));
    }
    out.resize(size);
    return out;
}

std::vector<std::uint8_t> randomBytes(std::size_t size, unsigned seed)
{
    std::mt19937 rng(seed);
    std::vector<std::uint8_t> out(size);
    for (auto &b : out) b = std::uint8_t(rng());
    return out;
}

void writeFile(const fs::path &path, const std::vector<std::uint8_t> &data)
{
    fs::create_directories(path.parent_path());
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
}

std::vector<std::uint8_t> readFile(const fs::path &path)
{
    std::ifstream f(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), {});
}

// Snapshot of a tree: relative path -> content ("<dir>" for directories).
std::map<std::string, std::vector<std::uint8_t>> snapshot(const fs::path &root)
{
    std::map<std::string, std::vector<std::uint8_t>> out;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
        const std::string rel = it->path().lexically_relative(root).generic_u8string();
        if (it->is_directory()) out[rel] = {'<', 'd', 'i', 'r', '>'};
        else out[rel] = readFile(it->path());
    }
    return out;
}

void buildFixture(const fs::path &root)
{
    fs::remove_all(root);
    writeFile(root / "text.txt", textLike(300000, 1));
    writeFile(root / "random.bin", randomBytes(200000, 2));
    writeFile(root / "empty.txt", {});
    writeFile(root / "sub" / "exact64k.bin", textLike(65536, 3));
    writeFile(root / "sub" / "multi.bin", textLike(65536 * 5, 4));
    writeFile(root / "sub" / "deeper" / "big.txt", textLike(3 * 1024 * 1024 + 123, 5));
    writeFile(root / fs::u8path(u8"한글 폴더") / fs::u8path(u8"파일 이름.txt"), textLike(5000, 6));
    fs::create_directories(root / "empty dir");
    for (int i = 0; i < 40; ++i) writeFile(root / "many" / ("f" + std::to_string(i) + ".txt"), textLike(std::size_t(i) * 37, 100 + unsigned(i)));
}

void testDeflateJoin(Backend &backend, ThreadPool &pool)
{
    const auto data = textLike(1 << 20, 7);
    std::vector<Span> chunks;
    for (std::size_t off = 0; off < data.size(); off += 65536) chunks.push_back({off, std::min<std::size_t>(65536, data.size() - off)});
    ChunkOutput out, scratch;
    backend.compress(Method::Deflate, 1, data.data(), chunks, out);
    std::vector<std::uint8_t> ends(chunks.size(), 0);
    ends.back() = 1;
    joinDeflateChunks(out, ends, backend.deflateShape(), pool, scratch);
    auto decoder = createStreamDecoder({Method::Deflate, {}, data.size()}, nullptr, 0);
    std::vector<std::uint8_t> decoded;
    decoder->feed(out.data.data(), out.data.size(), true, [&](const std::uint8_t *p, std::size_t n) { decoded.insert(decoded.end(), p, p + n); });
    CHECK(decoded == data);
}

// Device-side framing (GPU compressFramed): several streams of varied data in
// one batch, each decoded on its own. Run with VYRA_VERIFY_DEFLATE_SCAN set
// (main does), so every fast Deflate end-of-block result is cross-checked by
// the full Huffman walk.
void testFramed(Backend &backend)
{
    std::vector<std::vector<std::uint8_t>> streams;
    streams.push_back(textLike(5 * 1024 * 1024, 11));
    streams.push_back(randomBytes(3 * 1024 * 1024 + 123, 12));
    streams.push_back(textLike(1, 13));
    streams.push_back(textLike(65536, 14));
    std::vector<std::uint8_t> dna(7 * 1024 * 1024);
    std::mt19937 rng(15);
    for (auto &b : dna) b = std::uint8_t("ACGT"[rng() % 4]);
    streams.push_back(dna);
    streams.push_back(std::vector<std::uint8_t>(2 * 1024 * 1024 + 77, 0));
    std::vector<std::uint8_t> input;
    std::vector<Span> chunks;
    std::vector<std::uint8_t> starts, ends;
    std::vector<std::size_t> firstChunk;
    for (const auto &st : streams) {
        input.resize((input.size() + 255) & ~std::size_t(255));
        const std::size_t base = input.size();
        input.insert(input.end(), st.begin(), st.end());
        firstChunk.push_back(chunks.size());
        for (std::size_t off = 0; off < st.size(); off += 65536) {
            chunks.push_back({base + off, std::min<std::size_t>(65536, st.size() - off)});
            starts.push_back(off == 0);
            ends.push_back(off + 65536 >= st.size());
        }
    }
    firstChunk.push_back(chunks.size());
    for (Method method : {Method::Deflate, Method::LZ4, Method::Zstd}) {
        CompressExtras extras;
        extras.streamStart = &starts;
        extras.streamEnd = &ends;
        extras.lz4BlockMaximum = 65536;
        std::vector<Span> ranges;
        for (std::size_t k = 0; k < streams.size(); ++k)
            ranges.push_back({chunks[firstChunk[k]].offset, streams[k].size()});
        std::vector<std::uint32_t> crcs;
        extras.crcRanges = &ranges;
        extras.crcs = &crcs;
        ChunkOutput out;
        try {
            CHECK(backend.compressFramed(method, 1, input.data(), chunks, extras, out));
        } catch (const std::exception &e) {
            ++g_failures;
            std::cerr << "FAIL framed " << methodName(method) << ": " << e.what() << "\n";
            continue;
        }
        CHECK(crcs.size() == streams.size());
        for (std::size_t k = 0; k < streams.size(); ++k) {
            const std::size_t from = out.offsets[firstChunk[k]], to = out.offsets[firstChunk[k + 1]];
            auto decoder = createStreamDecoder({method, {}, streams[k].size()}, nullptr, 0);
            std::vector<std::uint8_t> decoded;
            decoder->feed(out.data.data() + from, to - from, true,
                          [&](const std::uint8_t *p, std::size_t n) { decoded.insert(decoded.end(), p, p + n); });
            if (decoded != streams[k]) std::cerr << "  framed " << methodName(method) << " stream " << k << " differs\n";
            CHECK(decoded == streams[k]);
            if (k < crcs.size()) CHECK(crcs[k] == crc32(streams[k].data(), streams[k].size()));
        }
        std::cout << "ok   framed " << methodName(method) << "\n";
    }
}

// A framed stream of `data` as Vyra writes it: Zstd, one frame per 64 KiB
// chunk; LZ4, one frame (independent 64 KiB blocks) per entry of `frames`
// (sizes adding up to data.size()), so every frame but a 64 KiB multiple
// ends in a short block.
std::vector<std::uint8_t> framedStream(Backend &cpu, Method method, const std::vector<std::uint8_t> &data, const std::vector<std::size_t> &frames)
{
    std::vector<Span> chunks;
    std::vector<bool> starts, ends;
    std::size_t at = 0;
    for (std::size_t f : frames) {
        for (std::size_t off = 0; off < f; off += 65536) {
            chunks.push_back({at + off, std::min<std::size_t>(65536, f - off)});
            starts.push_back(off == 0);
            ends.push_back(off + 65536 >= f);
        }
        at += f;
    }
    ChunkOutput out;
    cpu.compress(method, 1, data.data(), chunks, out);
    std::vector<std::uint8_t> stream;
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        if (method == Method::Zstd) {
            stream.insert(stream.end(), out.chunk(i), out.chunk(i) + out.chunkSize(i));
            continue;
        }
        std::uint8_t buffer[16];
        if (starts[i]) stream.insert(stream.end(), buffer, buffer + writeLz4FrameHeader(buffer, 65536));
        const std::size_t at0 = stream.size();
        stream.resize(at0 + lz4BlockSize(out.chunkSize(i), chunks[i].size));
        writeLz4Block(stream.data() + at0, out.chunk(i), out.chunkSize(i), data.data() + chunks[i].offset, chunks[i].size);
        if (ends[i]) stream.insert(stream.end(), buffer, buffer + writeLz4EndMark(buffer));
    }
    return stream;
}

// Batch decoding with backend-computed CRC pieces (setChecked), fed in
// pieces (feed) or as caller-owned blocks (feedShared, with headroom too
// small for the carried bytes now and then), keeping the decoded bytes or
// not (verification: a GPU keeps them on the device). Item boundaries
// right after the short last block of an LZ4 frame make the pieces placed
// ahead wrong, which must be noticed and redone.
void testCheckedDecoding(Backend &backend, Backend &cpu, const char *tag)
{
    const auto data = textLike((10u << 20) + 12345, 31);
    const std::vector<std::size_t> frames = {3000001, 2500000, 65536 * 9, data.size() - 3000001 - 2500000 - 65536 * 9};
    // Item ends: assorted, right at and just after frame ends, and the end.
    std::vector<std::uint64_t> cuts = {1, 65535, 65536, 700000, 3000001, 3000002, 3000001 + 10, 4200000, 5500001, 5500002 + 4096,
                                       5500001 + 65536 * 9, 9000000};
    cuts.push_back(data.size());
    for (Method method : {Method::LZ4, Method::Zstd}) {
        const auto stream = framedStream(cpu, method, data, frames);
        for (bool keep : {true, false})
            for (int mode = 0; mode < 3; ++mode) { // 0: feed, 1: feedShared, 2: feedShared with 16 bytes of headroom
                auto decoder = createStreamDecoder({method, {}, data.size()}, &backend, 256u << 10, true);
                std::uint64_t pos = 0;
                std::vector<std::uint32_t> crc(cuts.size(), 0);
                bool ok = true;
                auto segment = [&](std::uint64_t at) { return std::size_t(std::upper_bound(cuts.begin(), cuts.end(), at) - cuts.begin()); };
                const Sink sink = [&](const std::uint8_t *p, std::size_t n) {
                    if (!p || pos + n > data.size() || std::memcmp(p, data.data() + pos, n) != 0) ok = false;
                    while (n && ok) {
                        const std::size_t k = segment(pos);
                        const std::size_t take = std::size_t(std::min<std::uint64_t>(n, cuts[k] - pos));
                        crc[k] = crc32Update(crc[k], p, take);
                        p += take;
                        n -= take;
                        pos += take;
                    }
                };
                CHECK(decoder->setChecked(cuts, keep, [&](const std::uint8_t *p, std::size_t n, std::uint32_t c) {
                    const std::size_t k = segment(pos);
                    if (k >= cuts.size() || pos + n > cuts[k]) ok = false; // crosses an item end
                    if (keep && (!p || std::memcmp(p, data.data() + pos, n) != 0)) ok = false;
                    if (ok) crc[k] = crc32Combine(crc[k], c, n);
                    pos += n;
                }));
                std::mt19937 rng(41 + mode);
                for (std::size_t off = 0; off < stream.size();) {
                    const std::size_t n = std::min<std::size_t>(stream.size() - off, 100000 + rng() % 900000);
                    const bool end = off + n == stream.size();
                    if (mode == 0) {
                        decoder->feed(stream.data() + off, n, end, sink);
                    } else {
                        const std::size_t headroom = mode == 1 ? (std::size_t(4) << 20) : 16;
                        auto block = std::make_shared<std::vector<std::uint8_t>>(headroom + n);
                        std::memcpy(block->data() + headroom, stream.data() + off, n);
                        std::uint8_t *at = block->data() + headroom;
                        if (!decoder->feedShared(block, at, headroom, n, end, sink)) decoder->feed(at, n, end, sink);
                    }
                    off += n;
                }
                bool crcsMatch = pos == data.size();
                for (std::size_t k = 0; k < cuts.size() && crcsMatch; ++k) {
                    const std::uint64_t from = k ? cuts[k - 1] : 0;
                    crcsMatch = crc[k] == crc32(data.data() + from, std::size_t(cuts[k] - from));
                }
                if (!ok || !crcsMatch)
                    std::cerr << "  checked decoding " << tag << " " << methodName(method) << " keep " << keep << " mode " << mode << " differs\n";
                CHECK(ok && crcsMatch);
            }
        // An x86 BCJ filter on top (it takes neither pieces nor shared
        // blocks): same output as on the streaming decoder.
        std::vector<std::uint8_t> viaBatches, viaStream;
        auto batched = createBcjDecoder(createStreamDecoder({method, {}, data.size()}, &backend, 256u << 10, true));
        auto streaming = createBcjDecoder(createStreamDecoder({method, {}, data.size()}, nullptr, 0));
        CHECK(!batched->setChecked(cuts, true, [](const std::uint8_t *, std::size_t, std::uint32_t) {}));
        auto block = std::make_shared<std::vector<std::uint8_t>>(stream);
        if (!batched->feedShared(block, block->data(), 0, block->size(), true,
                                 [&](const std::uint8_t *p, std::size_t n) { viaBatches.insert(viaBatches.end(), p, p + n); }))
            batched->feed(stream.data(), stream.size(), true, [&](const std::uint8_t *p, std::size_t n) { viaBatches.insert(viaBatches.end(), p, p + n); });
        streaming->feed(stream.data(), stream.size(), true, [&](const std::uint8_t *p, std::size_t n) { viaStream.insert(viaStream.end(), p, p + n); });
        CHECK(viaBatches == viaStream && viaStream.size() == data.size());
        std::cout << "ok   checked decoding " << tag << " " << methodName(method) << "\n";
    }
}

// Two big 7z blocks read ahead by one reader: the first one broken at its
// start (its second read-ahead block still unread when it fails), the second
// one must still come out whole.
void testBrokenBigBlock(const fs::path &work, BackendKind backend, const char *tag)
{
    const fs::path src = work / "bigblocks";
    fs::remove_all(src);
    const auto a = randomBytes(72u << 20, 51); // stays ~72 MiB packed: two read-ahead blocks
    const auto b = textLike(6u << 20, 52);
    writeFile(src / "a.bin", a);
    writeFile(src / "b.txt", b);
    const fs::path archive = work / (std::string("bigblocks-") + tag + ".7z");
    const fs::path out = work / (std::string("bigblocks-") + tag + "-out");
    fs::remove_all(out);
    try {
        CompressOptions o;
        o.format = Format::SevenZip;
        o.method = Method::Zstd;
        o.backend = BackendKind::Cpu;
        o.solidBlockSize = 16u << 20; // a.bin and b.txt in blocks of their own
        createArchive(archive, {src}, o);
        ExtractOptions x;
        x.backend = backend;
        x.batchSize = 1u << 20; // both blocks are big ones
        {
            const OperationResult whole = extractArchive(archive, out, x);
            CHECK(whole.warnings.empty());
            CHECK(readFile(out / "bigblocks" / "a.bin") == a);
            CHECK(readFile(out / "bigblocks" / "b.txt") == b);
            fs::remove_all(out);
        }
        {
            // The first packed stream starts right after the 32-byte signature
            // header: break the magic of its first Zstd frame.
            std::fstream f(archive, std::ios::in | std::ios::out | std::ios::binary);
            f.seekp(32);
            const char zeros[4] = {};
            f.write(zeros, 4);
        }
        const OperationResult r = extractArchive(archive, out, x);
        CHECK(!r.warnings.empty());
        CHECK(readFile(out / "bigblocks" / "b.txt") == b);
        std::cout << "ok   broken big block " << tag << "\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL broken big block " << tag << ": " << e.what() << "\n";
    }
}

// 7z LZ4: a folder that starts inside a batch must not get a short block
// where that batch ends. Only the last block of each folder's frame may
// decode to less than the chunk size, so decoders can place CRC pieces
// ahead (ChunkedDecoder).
void testLz4BatchGrid(const fs::path &work, Backend &cpu, BackendKind backend, const char *tag)
{
    const fs::path src = work / "lz4grid";
    fs::remove_all(src);
    // Folders of about 1 MiB in batches of 1 MiB: most folders start inside a batch.
    const std::size_t sizes[] = {700000, 1500000, 333333, 2300000, 900001, 1200000};
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < std::size(sizes); ++i) {
        writeFile(src / ("f" + std::to_string(i) + ".txt"), textLike(sizes[i], unsigned(60 + i)));
        total += sizes[i];
    }
    const fs::path archive = work / (std::string("lz4grid-") + tag + ".7z");
    try {
        CompressOptions o;
        o.format = Format::SevenZip;
        o.method = Method::LZ4;
        o.backend = backend;
        o.batchSize = 1u << 20;
        o.solidBlockSize = 1u << 20;
        createArchive(archive, {src}, o);
        SevenZReader reader;
        reader.open(archive);
        const auto packed = readFile(archive);
        std::uint64_t decodedTotal = 0;
        std::size_t shortBlocks = 0;
        for (const SevenZFolder &f : reader.folders()) {
            const std::uint8_t *stream = packed.data() + f.packOffsets[0];
            FrameParser parser(FrameParser::Kind::LZ4);
            std::vector<FramedChunk> chunks;
            CHECK(parser.parse(stream, std::size_t(f.packSizes[0]), chunks) == f.packSizes[0]);
            std::vector<Span> in, out;
            std::vector<std::size_t> decoded(chunks.size()), index;
            for (std::size_t k = 0; k < chunks.size(); ++k) {
                if (chunks[k].raw) { decoded[k] = chunks[k].size; continue; }
                in.push_back({chunks[k].offset, chunks[k].size});
                out.push_back({index.size() * 65536, 65536});
                index.push_back(k);
            }
            std::vector<std::uint8_t> buffer(index.size() * 65536);
            std::vector<std::size_t> actual;
            if (!in.empty()) cpu.decompress(Method::LZ4, stream, in, buffer.data(), out, actual);
            for (std::size_t j = 0; j < index.size(); ++j) decoded[index[j]] = actual[j];
            std::uint64_t folderBytes = 0;
            for (std::size_t k = 0; k < chunks.size(); ++k) {
                if (k + 1 < chunks.size() && decoded[k] != 65536) ++shortBlocks;
                folderBytes += decoded[k];
            }
            CHECK(folderBytes == f.unpackSize());
            decodedTotal += folderBytes;
        }
        CHECK(reader.folders().size() >= 4);
        CHECK(decodedTotal == total);
        CHECK(shortBlocks == 0);
        std::cout << "ok   lz4 batch grid " << tag << " (" << reader.folders().size() << " folders)\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL lz4 batch grid " << tag << ": " << e.what() << "\n";
    }
}

void setEnv(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

void testRoundTrip(const fs::path &work, const fs::path &fixture, Format format, Method method, BackendKind backend, std::size_t batch,
                   const std::string &tag)
{
    const std::string name = std::string(formatName(format)) + "-" + methodName(method) + "-" + tag + "-b" + std::to_string(batch >> 10);
    const fs::path archive = work / (name + (format == Format::Zip ? ".zip" : ".7z"));
    const fs::path out = work / (name + "-out");
    fs::remove_all(out);
    CompressOptions o;
    o.format = format;
    o.method = method;
    o.backend = backend;
    o.batchSize = batch;
    o.solidBlockSize = format == Format::SevenZip && batch < (1u << 20) ? (1u << 20) : (4ull << 30); // also exercise several folders
    try {
        createArchive(archive, {fixture}, o);
        ExtractOptions x;
        x.backend = backend;
        x.batchSize = batch;
        const OperationResult r = extractArchive(archive, out, x);
        CHECK(r.warnings.empty());
        for (const auto &w : r.warnings) std::cerr << "  warning: " << w << "\n";
        const auto expected = snapshot(fixture), actual = snapshot(out / fixture.filename());
        const bool same = expected == actual;
        if (!same) {
            std::cerr << "  mismatch in " << name << "\n";
            for (const auto &[path, data] : expected) {
                auto it = actual.find(path);
                if (it == actual.end()) { std::cerr << "    missing " << path << "\n"; continue; }
                if (it->second == data) continue;
                std::size_t at = 0;
                while (at < data.size() && at < it->second.size() && data[at] == it->second[at]) ++at;
                std::cerr << "    differs " << path << ": size " << data.size() << " vs " << it->second.size() << ", first difference at " << at << "\n";
            }
            for (const auto &[path, data] : actual)
                if (!expected.count(path)) std::cerr << "    extra " << path << "\n";
        }
        CHECK(same);
        ExtractOptions t;
        t.testOnly = true;
        t.backend = backend;
        CHECK(extractArchive(archive, {}, t).warnings.empty());
        std::cout << "ok   " << name << "\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL " << name << ": " << e.what() << "\n";
    }
}

// Extracts a gz / lz4 file into `dest` and returns the one file it holds.
std::vector<std::uint8_t> extractSingle(const fs::path &packed, const fs::path &dest, BackendKind backend, std::string *name = nullptr)
{
    fs::remove_all(dest);
    ExtractOptions x;
    x.backend = backend;
    const OperationResult r = extractArchive(packed, dest, x);
    CHECK(r.warnings.empty());
    CHECK(r.files == 1);
    for (const auto &w : r.warnings) std::cerr << "  warning: " << w << "\n";
    for (const auto &entry : fs::directory_iterator(dest)) {
        if (name) *name = entry.path().filename().u8string();
        return readFile(entry.path());
    }
    return {};
}

// gz / lz4: compressEachFile writes <file>.gz / <file>.lz4 next to every file
// (originals kept; an existing output and an already compressed file are
// skipped); each output decodes back to its file, under its name. Then one
// explicit output (createArchive) and its one-file rule.
void testEachFile(const fs::path &work, const fs::path &fixture, Format format, BackendKind backend, std::size_t batch,
                  const std::string &tag)
{
    const std::string ext = std::string(".") + formatName(format);
    const std::string name = std::string(formatName(format)) + "-each-" + tag + "-b" + std::to_string(batch >> 10);
    const fs::path tree = work / (name + "-tree");
    fs::remove_all(tree);
    fs::copy(fixture, tree, fs::copy_options::recursive);
    const std::string conflict = "sub/exact64k.bin";
    const bool hasConflict = fs::exists(tree / conflict);
    if (hasConflict) writeFile(tree / fs::u8path(conflict + ext), {'k', 'e', 'e', 'p'});
    const auto before = snapshot(tree);
    CompressOptions o;
    o.format = format;
    o.method = format == Format::Gzip ? Method::Deflate : Method::LZ4;
    o.backend = backend;
    o.batchSize = batch;
    try {
        const OperationResult r = compressEachFile({tree}, o);
        CHECK(r.warnings.size() == (hasConflict ? 2u : 0u));
        for (const auto &w : r.warnings)
            if (!hasConflict) std::cerr << "  warning: " << w << "\n";
        const auto after = snapshot(tree);
        std::uint64_t outputs = 0;
        for (const auto &[path, data] : before) {
            const auto kept = after.find(path);
            CHECK(kept != after.end() && kept->second == data); // originals stay
            const bool directory = data == std::vector<std::uint8_t>{'<', 'd', 'i', 'r', '>'};
            if (directory || (path.size() > ext.size() && path.compare(path.size() - ext.size(), ext.size(), ext) == 0)) continue;
            const fs::path packed = tree / fs::u8path(path + ext);
            if (hasConflict && path == conflict) {
                CHECK(readFile(packed) == std::vector<std::uint8_t>({'k', 'e', 'e', 'p'}));
                continue;
            }
            ++outputs;
            if (!fs::exists(packed)) {
                ++g_failures;
                std::cerr << "FAIL " << name << ": no output for " << path << "\n";
                continue;
            }
            const ArchiveListing listing = listArchive(packed);
            CHECK(listing.format == format && listing.entries.size() == 1);
            if (!listing.entries.empty()) CHECK(listing.entries[0].size == data.size());
            std::string extracted;
            const auto decoded = extractSingle(packed, work / (name + "-out"), backend, &extracted);
            if (decoded != data) std::cerr << "  " << name << ": " << path << " differs\n";
            CHECK(decoded == data);
            CHECK(extracted == fs::u8path(path).filename().u8string());
            ExtractOptions t;
            t.testOnly = true;
            CHECK(extractArchive(packed, {}, t).warnings.empty());
        }
        CHECK(r.files == outputs);
        CHECK(after.size() == before.size() + outputs);

        // One explicit output; more than one file is refused.
        const fs::path single = work / (name + "-single" + ext);
        fs::path source;
        for (const auto &[path, data] : before)
            if (data.size() > 1000 && path.find(ext) == std::string::npos) source = tree / fs::u8path(path);
        createArchive(single, {source}, o);
        CHECK(extractSingle(single, work / (name + "-out"), backend) == readFile(source));
        const fs::path two = work / (name + "-two" + ext);
        bool refused = false;
        try {
            createArchive(two, {tree}, o);
        } catch (const std::exception &) {
            refused = true;
        }
        CHECK(refused || before.size() < 2);
        CHECK(!fs::exists(two));
        std::cout << "ok   " << name << "\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL " << name << ": " << e.what() << "\n";
    }
}

// Concatenated gzip files ("cat a.gz b.gz > ab.gz", trailing zeros) hold
// the contents one after the other.
void testGzipConcatenation(const fs::path &work, const fs::path &fixture)
{
    CompressOptions o;
    o.format = Format::Gzip;
    o.method = Method::Deflate;
    o.backend = BackendKind::Cpu;
    const fs::path a = work / "concat-a.gz", b = work / "concat-b.gz", ab = work / "concat-ab.gz";
    try {
        createArchive(a, {fixture / "text.txt"}, o);
        createArchive(b, {fixture / "sub" / "multi.bin"}, o);
        auto joined = readFile(a);
        const auto second = readFile(b);
        joined.insert(joined.end(), second.begin(), second.end());
        joined.insert(joined.end(), 512, 0);
        writeFile(ab, joined);
        auto expected = readFile(fixture / "text.txt");
        const auto tail = readFile(fixture / "sub" / "multi.bin");
        expected.insert(expected.end(), tail.begin(), tail.end());
        CHECK(extractSingle(ab, work / "concat-out", BackendKind::Cpu) == expected);
        // A damaged member is reported.
        joined[joined.size() - 512 - 6] ^= 0x55; // inside the second member's CRC32
        writeFile(ab, joined);
        bool failed = false;
        try {
            ExtractOptions t;
            t.testOnly = true;
            failed = !extractArchive(ab, {}, t).warnings.empty();
        } catch (const std::exception &) {
            failed = true;
        }
        CHECK(failed);
        std::cout << "ok   gz concatenation\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL gz concatenation: " << e.what() << "\n";
    }
}

// Cancelling gz / lz4 while files are written leaves complete outputs only:
// files finished before the cancel stay (like gzip), the one in progress
// leaves no partial file. Where a cancel lands is timing dependent, so
// several cancel points are tried.
void testEachFileCancel(const fs::path &work)
{
    const fs::path tree = work / "cancel-each";
    fs::remove_all(tree);
    fs::create_directories(tree);
    const auto block = randomBytes(1u << 20, 31); // repeats beyond any match window
    for (int k = 0; k < 3; ++k) {
        std::ofstream f(tree / ("part" + std::to_string(k) + ".bin"), std::ios::binary);
        for (int i = 0; i < 32; ++i) f.write(reinterpret_cast<const char *>(block.data()), std::streamsize(block.size()));
    }
    for (Format format : {Format::Gzip, Format::Lz4}) {
        const std::string ext = std::string(".") + formatName(format);
        int cancelledRuns = 0, kept = 0;
        for (int point = 1; point <= 3; ++point) {
            for (int k = 0; k < 3; ++k) fs::remove(tree / ("part" + std::to_string(k) + ".bin" + ext));
            CompressOptions o;
            o.format = format;
            o.method = format == Format::Gzip ? Method::Deflate : Method::LZ4;
            o.backend = BackendKind::Cpu;
            o.threads = 2; // slow enough for progress ticks to land inside the job
            o.batchSize = 4u << 20;
            try {
                compressEachFile({tree}, o, [point](const Progress &p) {
                    return p.bytesTotal == 0 || p.bytesDone * 4 < p.bytesTotal * std::uint64_t(point);
                });
            } catch (const Cancelled &) {
                ++cancelledRuns;
            } catch (const std::exception &e) {
                ++g_failures;
                std::cerr << "FAIL cancel " << formatName(format) << ": " << e.what() << "\n";
            }
            for (const auto &entry : fs::directory_iterator(tree)) {
                const std::string name = entry.path().filename().u8string();
                if (name.find(".vyra-partial") != std::string::npos) {
                    ++g_failures;
                    std::cerr << "FAIL cancel " << formatName(format) << ": partial output " << name << " left\n";
                }
            }
            for (int k = 0; k < 3; ++k) {
                const fs::path packed = tree / ("part" + std::to_string(k) + ".bin" + ext);
                if (!fs::exists(packed)) continue;
                ++kept;
                CHECK(extractSingle(packed, work / "cancel-out", BackendKind::Cpu) == readFile(tree / ("part" + std::to_string(k) + ".bin")));
            }
        }
        std::cout << "ok   " << formatName(format) << " cancel (" << cancelledRuns << "/3 cancelled, " << kept
                  << " complete outputs kept, no partial file)\n";
    }
}

void testSelectionAndCancel(const fs::path &work, const fs::path &fixture)
{
    const fs::path archive = work / "select.7z";
    CompressOptions o;
    o.backend = BackendKind::Cpu;
    createArchive(archive, {fixture}, o);
    const fs::path out = work / "select-out";
    fs::remove_all(out);
    ExtractOptions x;
    x.backend = BackendKind::Cpu;
    x.selection = {fixture.filename().u8string() + "/sub"};
    extractArchive(archive, out, x);
    CHECK(fs::exists(out / fixture.filename() / "sub" / "multi.bin"));
    CHECK(!fs::exists(out / fixture.filename() / "text.txt"));

    const fs::path cancelled = work / "cancelled.zip";
    bool threw = false;
    try {
        CompressOptions c;
        c.format = Format::Zip;
        c.method = Method::Deflate;
        c.backend = BackendKind::Cpu;
        c.batchSize = 1 << 16;
        createArchive(cancelled, {fixture}, c, [](const Progress &) { return false; });
    } catch (const Cancelled &) {
        threw = true;
    } catch (const std::exception &) {
    }
    // A job may finish before the first progress tick; either way no partial file stays.
    CHECK(threw || fs::exists(cancelled));
    CHECK(!fs::exists(fs::path(cancelled).concat(".vyra-partial")));
}

// Read-only / hidden outputs of an earlier run would block remove_all.
void removeTree(const fs::path &root)
{
    std::error_code ec;
    if (!fs::exists(root, ec)) return;
    for (auto it = fs::recursive_directory_iterator(root, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
        makeOverwritable(it->path());
    fs::remove_all(root);
}

void setHidden(const fs::path &path)
{
#ifdef _WIN32
    SetFileAttributesW(path.c_str(), GetFileAttributesW(path.c_str()) | FILE_ATTRIBUTE_HIDDEN);
#else
    (void)path;
#endif
}

bool writable(const fs::path &path) { return (fs::status(path).permissions() & fs::perms::owner_write) != fs::perms::none; }

// What the byte-for-byte round trips cannot see, for 7z (one solid block)
// and zip:
// - extracted files and folders get their recorded times;
// - a read-only (and on Windows hidden) file stays read-only;
// - extracting again over that output replaces every file without warnings,
//   and keep-existing leaves a changed file alone;
// - the same path twice in one archive ends up with the later copy (the
//   earlier one with keep-existing).
// The tree mixes hundreds of tiny files with one file above the buffered
// write cutoff, so both write paths run in the same block.
void testExtractMetadata(const fs::path &work)
{
    const fs::path tree = work / "meta-tree";
    removeTree(tree);
    writeFile(tree / "a" / "old.txt", textLike(1000, 31));
    writeFile(tree / "a" / "b" / "deep.txt", textLike(70000, 32));
    writeFile(tree / "ro.txt", textLike(500, 33));
    for (int i = 0; i < 300; ++i) writeFile(tree / "small" / ("s" + std::to_string(i)), textLike(std::size_t(i) * 11, 200 + unsigned(i)));
    writeFile(tree / "small" / "s150-big.bin", textLike(20u << 20, 34));
    const auto daysAgo = [](int days) { return fs::file_time_type::clock::now() - std::chrono::hours(24 * days); };
    fs::last_write_time(tree / "a" / "old.txt", daysAgo(400));
    fs::last_write_time(tree / "a" / "b" / "deep.txt", daysAgo(300));
    fs::last_write_time(tree / "a" / "b", daysAgo(200)); // folders after their contents
    fs::last_write_time(tree / "a", daysAgo(100));
    setHidden(tree / "ro.txt");
    // All write bits: on Windows only that sets the read-only attribute.
    fs::permissions(tree / "ro.txt", fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove);
    CHECK(!writable(tree / "ro.txt"));
    const auto expected = snapshot(tree);
    const char *timed[] = {"a/old.txt", "a/b/deep.txt", "a/b", "a"};

    for (Format format : {Format::SevenZip, Format::Zip}) {
        const std::string name = std::string("meta-") + formatName(format);
        const fs::path archive = work / (name + (format == Format::Zip ? ".zip" : ".7z"));
        const fs::path out = work / (name + "-out");
        removeTree(out);
        try {
            CompressOptions o;
            o.format = format;
            o.method = format == Format::Zip ? Method::Deflate : Method::Zstd;
            o.backend = BackendKind::Cpu;
            createArchive(archive, {tree}, o);
            ExtractOptions x;
            x.backend = BackendKind::Cpu;
            const fs::path root = out / tree.filename();

            OperationResult r = extractArchive(archive, out, x);
            CHECK(r.warnings.empty());
            for (const auto &w : r.warnings) std::cerr << "  warning: " << w << "\n";
            CHECK(snapshot(root) == expected);
            for (const char *rel : timed) {
                const bool same = statPath(root / rel).mtime == statPath(tree / rel).mtime;
                if (!same) std::cerr << "  " << name << ": time of " << rel << " not restored\n";
                CHECK(same);
            }
            CHECK(!writable(root / "ro.txt"));

            // Again over the first output (read-only and hidden file included).
            writeFile(root / "a" / "old.txt", {'c', 'h', 'a', 'n', 'g', 'e', 'd'});
            r = extractArchive(archive, out, x);
            CHECK(r.warnings.empty());
            for (const auto &w : r.warnings) std::cerr << "  warning (overwrite): " << w << "\n";
            CHECK(snapshot(root) == expected);

            // Keep existing: the changed file stays.
            makeOverwritable(root / "a" / "old.txt");
            writeFile(root / "a" / "old.txt", {'c', 'h', 'a', 'n', 'g', 'e', 'd'});
            x.overwrite = false;
            r = extractArchive(archive, out, x);
            CHECK(r.warnings.empty());
            CHECK(readFile(root / "a" / "old.txt") == std::vector<std::uint8_t>({'c', 'h', 'a', 'n', 'g', 'e', 'd'}));
            std::cout << "ok   " << name << "\n";
        } catch (const std::exception &e) {
            ++g_failures;
            std::cerr << "FAIL " << name << ": " << e.what() << "\n";
        }
        removeTree(out);
    }
    removeTree(tree);

    // The same path twice: two inputs named "same".
    const fs::path dup = work / "dup-tree";
    removeTree(dup);
    const auto first = textLike(3000, 41), second = textLike(5000, 42);
    writeFile(dup / "1" / "same" / "x.txt", first);
    writeFile(dup / "1" / "same" / "only1.txt", textLike(100, 43));
    writeFile(dup / "2" / "same" / "x.txt", second);
    const fs::path archive = work / "dup.7z";
    const fs::path out = work / "dup-out";
    try {
        CompressOptions o;
        o.backend = BackendKind::Cpu;
        createArchive(archive, {dup / "1" / "same", dup / "2" / "same"}, o);
        ExtractOptions x;
        x.backend = BackendKind::Cpu;
        removeTree(out);
        OperationResult r = extractArchive(archive, out, x);
        CHECK(r.warnings.empty());
        CHECK(readFile(out / "same" / "x.txt") == second);
        CHECK(fs::exists(out / "same" / "only1.txt"));
        removeTree(out);
        x.overwrite = false;
        r = extractArchive(archive, out, x);
        CHECK(r.warnings.empty());
        CHECK(readFile(out / "same" / "x.txt") == first);
        std::cout << "ok   duplicate paths\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL duplicate paths: " << e.what() << "\n";
    }
    removeTree(out);
    removeTree(dup);
}

// Cancel during extraction of a block of many small files, where background
// writers hold queued files: the call ends with Cancelled (or finishes, if it
// was faster than the first progress tick) and does not hang, and a second
// extraction into the same folder then succeeds.
void testExtractCancel(const fs::path &work)
{
    const fs::path tree = work / "cancel-tree";
    removeTree(tree);
    for (int i = 0; i < 600; ++i)
        writeFile(tree / ("d" + std::to_string(i % 12)) / ("f" + std::to_string(i)), textLike(200 + std::size_t(i % 50) * 30, 300 + unsigned(i)));
    const fs::path archive = work / "cancel.7z";
    const fs::path out = work / "cancel-out";
    removeTree(out);
    try {
        CompressOptions o;
        o.backend = BackendKind::Cpu;
        createArchive(archive, {tree}, o);
        ExtractOptions x;
        x.backend = BackendKind::Cpu;
        x.batchSize = 256u << 10;
        bool cancelled = false;
        try {
            extractArchive(archive, out, x, [](const Progress &) { return false; });
        } catch (const Cancelled &) {
            cancelled = true;
        }
        const OperationResult r = extractArchive(archive, out, x);
        CHECK(r.warnings.empty());
        for (const auto &w : r.warnings) std::cerr << "  warning: " << w << "\n";
        CHECK(snapshot(out / tree.filename()) == snapshot(tree));
        std::cout << "ok   extract cancel (" << (cancelled ? "cancelled" : "finished before the first tick") << ")\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL extract cancel: " << e.what() << "\n";
    }
    removeTree(out);
    removeTree(tree);
}

void testSafePaths()
{
    CHECK(safeRelativePath("../evil.txt").empty());
    CHECK(safeRelativePath("a/../../b").empty());
    CHECK(safeRelativePath("/abs/x.txt") == fs::path("abs") / "x.txt");
    CHECK(safeRelativePath("C:/x.txt") == fs::path("C_") / "x.txt");
    CHECK(safeRelativePath("a\\b\\c") == fs::path("a") / "b" / "c");
}
} // namespace

void testGpuTimeoutFallback(const fs::path &work)
{
    const fs::path src = work / "gpu-timeout-src";
    const fs::path out = work / "gpu-timeout-out";
    const fs::path archive = work / "gpu-timeout.7z";
    removeTree(src);
    removeTree(out);
    const auto data = textLike(2u << 20, 77);
    writeFile(src / "payload.bin", data);
    try {
        CompressOptions o;
        o.format = Format::SevenZip;
        o.method = Method::Zstd;
        o.backend = BackendKind::Cpu;
        createArchive(archive, {src}, o);

        setEnv("VYRA_GPU_DECODE_TIMEOUT_MS", "0");
        ExtractOptions x;
        x.backend = BackendKind::Gpu;
        x.batchSize = 256u << 10;
        x.testOnly = true;
        const OperationResult tested = extractArchive(archive, out, x);
        CHECK(tested.warnings.empty());
        CHECK(gpuHung());
        CHECK(createGpuBackend(0) == nullptr);

        x.backend = BackendKind::Auto;
        x.testOnly = false;
        const OperationResult extracted = extractArchive(archive, out, x);
        CHECK(extracted.warnings.empty());
        CHECK(readFile(out / "gpu-timeout-src" / "payload.bin") == data);
        std::cout << "ok   gpu timeout fallback\n";
    } catch (const std::exception &e) {
        ++g_failures;
        std::cerr << "FAIL gpu timeout fallback: " << e.what() << "\n";
    }
    setEnv("VYRA_GPU_DECODE_TIMEOUT_MS", "");
    removeTree(out);
    removeTree(src);
}

int main(int argc, char **argv)
{
    setEnv("VYRA_VERIFY_DEFLATE_SCAN", "1"); // before the GPU backend is created
    const fs::path work = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "vyra-tests";
    fs::create_directories(work);
    const fs::path fixture = work / "fixture";
    buildFixture(fixture);
    testSafePaths();

    ThreadPool pool;
    auto cpu = createCpuBackend(pool);
    testDeflateJoin(*cpu, pool);
    std::string reason;
    auto gpu = createGpuBackend(0, &reason);
    testCheckedDecoding(*cpu, *cpu, "cpu");
    if (gpu) {
        testDeflateJoin(*gpu, pool);
        testFramed(*gpu);
        testCheckedDecoding(*gpu, *cpu, "gpu");
    }
    else std::cout << "GPU tests skipped: " << reason << "\n";

    // CPU only; GPU only (no CPU worker); GPU + CPU worker (hybrid, the
    // default with a GPU, where both engines' output mixes in one stream).
    struct Pass { BackendKind backend; const char *hybrid; const char *tag; };
    std::vector<Pass> passes = {{BackendKind::Cpu, "2", "cpu"}};
    if (gpu) {
        passes.push_back({BackendKind::Gpu, "0", "gpu"});
        passes.push_back({BackendKind::Gpu, "3", "mixed"}); // CPU and GPU batches in one stream
    }
    gpu.reset();
    for (const Pass &p : passes) {
        setEnv("VYRA_HYBRID", p.hybrid);
        for (std::size_t batch : {std::size_t(128u << 20), std::size_t(256u << 10)}) {
            testRoundTrip(work, fixture, Format::Zip, Method::Deflate, p.backend, batch, p.tag);
            testRoundTrip(work, fixture, Format::Zip, Method::Store, p.backend, batch, p.tag);
            testRoundTrip(work, fixture, Format::SevenZip, Method::LZ4, p.backend, batch, p.tag);
            testRoundTrip(work, fixture, Format::SevenZip, Method::Zstd, p.backend, batch, p.tag);
            testRoundTrip(work, fixture, Format::SevenZip, Method::Deflate, p.backend, batch, p.tag);
            testRoundTrip(work, fixture, Format::SevenZip, Method::Store, p.backend, batch, p.tag);
            testEachFile(work, fixture, Format::Gzip, p.backend, batch, p.tag);
            testEachFile(work, fixture, Format::Lz4, p.backend, batch, p.tag);
        }
    }
    // Big single file, small CPU batches: exercises the mapped-input path
    // (batches of one file >= 4 MiB, mixed with copied ones), asynchronous
    // unmapping, multi-block direct writes (archives > 16 MiB) and unbuffered
    // extraction of files >= 64 MiB from big 7z blocks.
    const fs::path large = work / "large";
    fs::remove_all(large);
    {
        auto data = textLike(64u << 20, 21);
        const auto noise = randomBytes(16u << 20, 22);
        data.insert(data.end(), noise.begin(), noise.end());
        writeFile(large / "big80.bin", data);
    }
    setEnv("VYRA_HYBRID", "2");
    for (Method method : {Method::LZ4, Method::Zstd, Method::Deflate})
        testRoundTrip(work, large, Format::SevenZip, method, BackendKind::Cpu, std::size_t(8) << 20, "cpu-mapped");
    testRoundTrip(work, large, Format::Zip, Method::Deflate, BackendKind::Cpu, std::size_t(8) << 20, "cpu-mapped");
    testEachFile(work, large, Format::Gzip, BackendKind::Cpu, std::size_t(8) << 20, "cpu-mapped");
    testEachFile(work, large, Format::Lz4, BackendKind::Cpu, std::size_t(8) << 20, "cpu-mapped");
    testGzipConcatenation(work, fixture);
    testEachFileCancel(work);
    testBrokenBigBlock(work, BackendKind::Cpu, "cpu");
    if (passes.size() > 1) testBrokenBigBlock(work, BackendKind::Gpu, "gpu");
    testLz4BatchGrid(work, *cpu, BackendKind::Cpu, "cpu");
    if (passes.size() > 1) {
        setEnv("VYRA_HYBRID", "0");
        testLz4BatchGrid(work, *cpu, BackendKind::Gpu, "gpu");
        setEnv("VYRA_HYBRID", "2");
    }

    testSelectionAndCancel(work, fixture);
    testExtractMetadata(work);
    testExtractCancel(work);
    if (passes.size() > 1) testGpuTimeoutFallback(work);
    if (g_failures) {
        std::cerr << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "all core tests passed\n";
    return 0;
}
