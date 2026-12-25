// Self-contained unit tests (no external framework needed).
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <cmath>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "huffzip/archive.hpp"
#include "huffzip/crc32.hpp"
#include "huffzip/huffman.hpp"
#include "huffzip/min_heap.hpp"

using namespace hz;
using Bytes = std::vector<std::uint8_t>;

static int g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) { ++g_failed; std::fprintf(stderr, "    FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)
#define CHECK_THROWS(expr)                                                       \
    do {                                                                         \
        ++g_checks;                                                              \
        bool thrown = false;                                                     \
        try { expr; } catch (const hz::Error&) { thrown = true; }                \
        if (!thrown) { ++g_failed; std::fprintf(stderr, "    FAIL %s:%d  expected hz::Error from: %s\n", __FILE__, __LINE__, #expr); } \
    } while (0)

struct Registry { std::vector<std::pair<const char*, void (*)()>> tests; };
static Registry& registry() { static Registry r; return r; }
struct Reg { Reg(const char* n, void (*f)()) { registry().tests.push_back({n, f}); } };
#define TEST(name) static void name(); static Reg reg_##name(#name, name); static void name()

// ---------- helpers ----------
struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("huffzip_test_" + std::to_string(rd()) + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};

static void writeAll(const fs::path& p, const Bytes& d) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream o(p, std::ios::binary);
    o.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
}
static Bytes readAll(const fs::path& p) {
    std::ifstream i(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(i), std::istreambuf_iterator<char>());
}
static Bytes fromString(const std::string& s) { return Bytes(s.begin(), s.end()); }

static Mode roundtrip(const Bytes& data, bool forceStore = false) {
    TempDir td;
    fs::path in = td.path / "input.bin", arc = td.path / "a.hz", out = td.path / "out";
    writeAll(in, data);
    Options o;
    o.forceStore = forceStore;
    createArchive(arc, {in}, o);
    auto entries = listArchive(arc);
    CHECK(entries.size() == 1);
    CHECK(entries[0].origSize == data.size());
    extractArchive(arc, out, {}, Options{});
    CHECK(readAll(out / "input.bin") == data);
    testArchive(arc);
    return entries[0].mode;
}

static Bytes textSample(std::size_t n) {
    const std::string s = "the quick brown fox jumps over the lazy dog. Huffman coding is fun! ";
    Bytes b;
    for (std::size_t i = 0; i < n; ++i) b.push_back(static_cast<std::uint8_t>(s[(i * 7 + i / 13) % s.size()]));
    return b;
}

// ---------- heap ----------
TEST(heap_pops_in_sorted_order) {
    MinHeap<int> h;
    for (int v : {5, 3, 9, 1, 7, 1, 8, 2}) h.push(v);
    std::vector<int> out;
    while (!h.empty()) out.push_back(h.pop());
    CHECK(std::is_sorted(out.begin(), out.end()));
    CHECK(out.size() == 8);
}
TEST(heap_matches_std_sort_on_random_data) {
    std::mt19937 rng(1);
    MinHeap<int> h;
    std::vector<int> ref;
    for (int i = 0; i < 5000; ++i) { int v = static_cast<int>(rng() % 1000); h.push(v); ref.push_back(v); }
    std::sort(ref.begin(), ref.end());
    for (int v : ref) CHECK(h.pop() == v);
}
TEST(heap_empty_throws) {
    MinHeap<int> h;
    CHECK_THROWS(h.pop());
    CHECK_THROWS(h.top());
}

// ---------- crc / entropy ----------
TEST(crc32_known_vector) {
    Crc32 c;
    c.update("123456789", 9);
    CHECK(c.value() == 0xCBF43926u);
    Crc32 split;  // incremental == one-shot
    split.update("12345", 5);
    split.update("6789", 4);
    CHECK(split.value() == 0xCBF43926u);
}
TEST(entropy_values) {
    Freqs f{};
    for (auto& x : f) x = 10;
    CHECK(std::abs(entropyBitsPerSymbol(f) - 8.0) < 1e-9);
    Freqs g{};
    g[65] = 100;
    CHECK(entropyBitsPerSymbol(g) == 0.0);
}

// ---------- huffman core ----------
TEST(textbook_example_lengths) {
    Freqs f{};
    f['a'] = 5; f['b'] = 2; f['c'] = 1; f['d'] = 1;
    Lengths l = buildCodeLengths(f);
    CHECK(l['a'] == 1 && l['b'] == 2 && l['c'] == 3 && l['d'] == 3);
    CHECK(encodedBits(f, l) == 5 * 1 + 2 * 2 + 3 + 3);
}
TEST(single_symbol_gets_one_bit) {
    Freqs f{};
    f[7] = 1000;
    Lengths l = buildCodeLengths(f);
    CHECK(l[7] == 1 && symbolCount(l) == 1);
}
TEST(codes_are_prefix_free_and_complete) {
    std::mt19937 rng(42);
    for (int round = 0; round < 50; ++round) {
        Freqs f{};
        int k = 2 + static_cast<int>(rng() % 255);
        for (int i = 0; i < k; ++i) f[rng() % 256] += 1 + rng() % 10000;
        Lengths l = buildCodeLengths(f);
        Codes c = canonicalCodes(l);
        if (symbolCount(l) < 2) continue;
        double kraft = 0;
        for (std::size_t s = 0; s < 256; ++s) if (l[s]) kraft += std::ldexp(1.0, -static_cast<int>(l[s]));
        CHECK(std::abs(kraft - 1.0) < 1e-12);  // full binary tree
        for (std::size_t a = 0; a < 256; ++a)
            for (std::size_t b = 0; b < 256; ++b) {
                if (a == b || !l[a] || !l[b] || l[a] > l[b]) continue;
                CHECK((c[b] >> (l[b] - l[a])) != c[a]);  // a is never a prefix of b
            }
    }
}
TEST(huffman_is_within_one_bit_of_entropy) {
    Bytes d = textSample(50000);
    Freqs f{};
    for (auto b : d) ++f[b];
    Lengths l = buildCodeLengths(f);
    double avg = static_cast<double>(encodedBits(f, l)) / static_cast<double>(d.size());
    double h = entropyBitsPerSymbol(f);
    CHECK(avg >= h - 1e-9 && avg < h + 1.0);
}
TEST(build_is_deterministic) {
    Freqs f{};
    for (int i = 0; i < 256; ++i) f[static_cast<std::size_t>(i)] = static_cast<std::uint64_t>(1 + (i % 5));
    CHECK(buildCodeLengths(f) == buildCodeLengths(f));
}
TEST(table_serialization_roundtrip) {
    Freqs f{};
    f[0] = 3; f[1] = 9; f[200] = 4; f[255] = 1;
    Lengths l = buildCodeLengths(f);
    auto bytes = serializeLengths(l);
    CHECK(bytes.size() < 20);  // run-length compressed, not 256 bytes
    std::string s(bytes.begin(), bytes.end());
    std::istringstream in(s);
    CHECK(deserializeLengths(in) == l);
}
TEST(table_deserialize_rejects_garbage) {
    { std::istringstream in(std::string("\x00", 1)); CHECK_THROWS(deserializeLengths(in)); }          // truncated run
    { std::istringstream in(std::string("\x00\x00", 2)); CHECK_THROWS(deserializeLengths(in)); }      // run of 0
    { std::istringstream in(std::string("\x00\xFF\x00\xFF", 4)); CHECK_THROWS(deserializeLengths(in)); } // overruns 256
}
TEST(decoder_rejects_invalid_tables) {
    Lengths bad{};
    bad[0] = bad[1] = bad[2] = 1;  // three 1-bit codes: impossible
    CHECK_THROWS(Decoder{bad});
    Lengths empty{};
    CHECK_THROWS(Decoder{empty});
    Lengths huge{};
    huge[0] = 200;
    CHECK_THROWS(validateLengths(huge));
}
TEST(bitwriter_reader_roundtrip) {
    std::ostringstream os;
    BitWriter bw(os);
    std::mt19937_64 rng(7);
    std::vector<std::pair<std::uint64_t, unsigned>> items;
    for (int i = 0; i < 20000; ++i) {
        unsigned len = 1 + static_cast<unsigned>(rng() % 64);
        std::uint64_t v = len == 64 ? rng() : rng() & ((1ull << len) - 1);
        items.push_back({v, len});
        bw.write(v, len);
    }
    bw.finish();
    std::string s = os.str();
    std::istringstream is(s);
    BitReader br(is, s.size());
    for (auto& [v, len] : items) {
        std::uint64_t got = 0;
        for (unsigned i = 0; i < len; ++i) got = (got << 1) | br.readBit();
        CHECK(got == v);
    }
}

// ---------- end-to-end round trips ----------
TEST(roundtrip_empty_file)        { CHECK(roundtrip({}) == Mode::Stored); }
TEST(roundtrip_one_byte)          { roundtrip({42}); }
TEST(roundtrip_same_byte_repeated){ CHECK(roundtrip(Bytes(100000, 'A')) == Mode::Huffman); }
TEST(roundtrip_text)              { CHECK(roundtrip(textSample(200000)) == Mode::Huffman); }
TEST(roundtrip_force_store)       { CHECK(roundtrip(textSample(5000), true) == Mode::Stored); }
TEST(roundtrip_random_is_stored) {
    std::mt19937 rng(3);
    Bytes d(100000);
    for (auto& b : d) b = static_cast<std::uint8_t>(rng());
    CHECK(roundtrip(d) == Mode::Stored);  // incompressible data must never grow much
}
TEST(roundtrip_all_byte_values) {
    Bytes d;
    for (int r = 0; r < 40; ++r) for (int i = 0; i < 256; ++i) d.push_back(static_cast<std::uint8_t>(i));
    roundtrip(d);
}
TEST(roundtrip_fibonacci_deep_tree) {
    Bytes d;
    std::uint64_t a = 1, b = 1;
    for (int s = 0; s < 22; ++s) {
        for (std::uint64_t i = 0; i < a; ++i) d.push_back(static_cast<std::uint8_t>(s));
        std::uint64_t n = a + b; a = b; b = n;
    }
    std::mt19937 rng(5);
    std::shuffle(d.begin(), d.end(), rng);
    Freqs f{};
    for (auto x : d) ++f[x];
    CHECK(maxCodeLength(buildCodeLengths(f)) >= 18);  // genuinely deep tree
    roundtrip(d);
}
TEST(roundtrip_crosses_1MiB_buffer_boundary) {
    std::mt19937 rng(9);
    Bytes d(3 * 1024 * 1024 + 123);
    for (auto& b : d) b = static_cast<std::uint8_t>((rng() % 7 == 0) ? rng() % 256 : rng() % 4);
    CHECK(roundtrip(d) == Mode::Huffman);
}

// ---------- archive behaviour ----------
TEST(directory_roundtrip_and_filtering) {
    TempDir td;
    fs::path root = td.path / "proj";
    writeAll(root / "a.txt", textSample(3000));
    writeAll(root / "sub" / "b.txt", textSample(5000));
    writeAll(root / "sub" / "deep" / "c.bin", Bytes(2000, 0));
    fs::path arc = td.path / "p.hz";
    Stats st = createArchive(arc, {root}, Options{});
    CHECK(st.files == 3);
    auto entries = listArchive(arc);
    CHECK(entries.size() == 3);
    CHECK(entries[0].name == "proj/a.txt");

    fs::path all = td.path / "all";
    extractArchive(arc, all, {}, Options{});
    CHECK(readAll(all / "proj/sub/deep/c.bin") == Bytes(2000, 0));
    CHECK(readAll(all / "proj/a.txt") == textSample(3000));

    fs::path part = td.path / "part";
    extractArchive(arc, part, {"proj/sub"}, Options{});
    CHECK(fs::exists(part / "proj/sub/b.txt"));
    CHECK(fs::exists(part / "proj/sub/deep/c.bin"));
    CHECK(!fs::exists(part / "proj/a.txt"));
    CHECK_THROWS(extractArchive(arc, td.path / "x", {"nope.txt"}, Options{}));
}
TEST(refuses_to_overwrite_without_force) {
    TempDir td;
    fs::path in = td.path / "f.txt", arc = td.path / "f.hz", out = td.path / "out";
    writeAll(in, textSample(1000));
    createArchive(arc, {in}, Options{});
    CHECK_THROWS(createArchive(arc, {in}, Options{}));
    Options force; force.overwrite = true;
    createArchive(arc, {in}, force);
    extractArchive(arc, out, {}, Options{});
    CHECK_THROWS(extractArchive(arc, out, {}, Options{}));
    extractArchive(arc, out, {}, force);
}
TEST(missing_input_is_an_error) {
    TempDir td;
    CHECK_THROWS(createArchive(td.path / "x.hz", {td.path / "ghost.txt"}, Options{}));
    CHECK(!fs::exists(td.path / "x.hz"));
    CHECK(!fs::exists(td.path / "x.hz.tmp"));
}
TEST(entry_name_validation_blocks_zip_slip) {
    validateEntryName("ok.txt");
    validateEntryName("dir/sub/file.txt");
    CHECK_THROWS(validateEntryName(""));
    CHECK_THROWS(validateEntryName("../evil"));
    CHECK_THROWS(validateEntryName("a/../../evil"));
    CHECK_THROWS(validateEntryName("/etc/passwd"));
    CHECK_THROWS(validateEntryName("C:/Windows/x"));
    CHECK_THROWS(validateEntryName("a\\b"));
    CHECK_THROWS(validateEntryName("a//b"));
    CHECK_THROWS(validateEntryName("dir/"));
}

// ---------- corruption handling ----------
static fs::path makeTextArchive(const TempDir& td) {
    fs::path in = td.path / "t.txt", arc = td.path / "t.hz";
    writeAll(in, textSample(20000));
    createArchive(arc, {in}, Options{});
    return arc;
}
TEST(detects_flipped_payload_bit) {
    TempDir td;
    fs::path arc = makeTextArchive(td);
    auto e = listArchive(arc)[0];
    CHECK(e.mode == Mode::Huffman);
    {
        std::fstream f(arc, std::ios::in | std::ios::out | std::ios::binary);
        f.seekg(static_cast<std::streamoff>(e.dataOffset + e.packedSize / 2));
        char c; f.get(c);
        f.seekp(static_cast<std::streamoff>(e.dataOffset + e.packedSize / 2));
        f.put(static_cast<char>(c ^ 0x10));
    }
    CHECK_THROWS(testArchive(arc));
    CHECK_THROWS(extractArchive(arc, td.path / "out", {}, Options{}));
    CHECK(!fs::exists(td.path / "out" / "t.txt"));  // corrupt output is deleted
}
TEST(detects_truncated_archive) {
    TempDir td;
    fs::path arc = makeTextArchive(td);
    fs::resize_file(arc, fs::file_size(arc) - 7);
    CHECK_THROWS(listArchive(arc));
}
TEST(rejects_non_archives) {
    TempDir td;
    writeAll(td.path / "junk.hz", fromString("this is definitely not an archive"));
    CHECK_THROWS(listArchive(td.path / "junk.hz"));
    CHECK_THROWS(listArchive(td.path / "missing.hz"));
    writeAll(td.path / "short.hz", fromString("HU"));
    CHECK_THROWS(listArchive(td.path / "short.hz"));
}

// ---------- analyze ----------
TEST(analyze_reports_sane_numbers) {
    TempDir td;
    fs::path in = td.path / "t.txt";
    writeAll(in, textSample(30000));
    Analysis a = analyzeFile(in);
    CHECK(a.size == 30000);
    CHECK(a.avgCodeLength >= a.entropy - 1e-9 && a.avgCodeLength < a.entropy + 1.0);
    CHECK(a.tableBytes + a.payloadBytes < a.size);
    CHECK(toDot(a.lengths, a.freq).find("digraph") != std::string::npos);
}

int main() {
    int failedTests = 0;
    for (auto& [name, fn] : registry().tests) {
        int before = g_failed;
        try {
            fn();
        } catch (const std::exception& e) {
            ++g_failed;
            std::fprintf(stderr, "    EXCEPTION: %s\n", e.what());
        }
        bool ok = g_failed == before;
        if (!ok) ++failedTests;
        std::printf("[%s] %s\n", ok ? " OK " : "FAIL", name);
    }
    std::printf("\n%zu tests, %d checks, %d failed\n", registry().tests.size(), g_checks, g_failed);
    return g_failed ? 1 : 0;
}
