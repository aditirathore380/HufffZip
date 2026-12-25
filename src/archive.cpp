#include "huffzip/archive.hpp"

#include <algorithm>
#include <fstream>
#include <set>

#include "huffzip/bitio.hpp"
#include "huffzip/crc32.hpp"

namespace hz {
namespace {

constexpr char kMagic[4] = {'H', 'U', 'F', 'Z'};
constexpr std::uint8_t kFormatVersion = 1;
constexpr std::size_t kChunk = 1 << 20;  // 1 MiB streaming buffer

// ---------- little-endian helpers ----------
void putLE(std::ostream& o, std::uint64_t v, int bytes) {
    char b[8];
    for (int i = 0; i < bytes; ++i) b[i] = static_cast<char>((v >> (8 * i)) & 0xFF);
    o.write(b, bytes);
    if (!o) throw Error("write failed (disk full?)");
}

std::uint64_t getLE(std::istream& in, int bytes) {
    std::uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) {
        int c = in.get();
        if (c == std::istream::traits_type::eof()) throw Error("unexpected end of archive (truncated?)");
        v |= static_cast<std::uint64_t>(c) << (8 * i);
    }
    return v;
}

std::string pathStr(const fs::path& p) { return p.string(); }

// ---------- collecting input files ----------
struct FileItem {
    fs::path path;
    std::string name;
};

std::vector<FileItem> collectInputs(const std::vector<fs::path>& inputs, const fs::path& archive) {
    std::vector<FileItem> items;
    std::set<std::string> seen;
    std::error_code ec;
    const bool archiveExists = fs::exists(archive, ec);

    auto add = [&](const fs::path& file, const std::string& name) {
        if (archiveExists && fs::equivalent(file, archive, ec)) return;  // never pack ourselves
        validateEntryName(name);
        if (!seen.insert(name).second) throw Error("duplicate entry name: " + name);
        items.push_back({file, name});
    };

    for (const auto& in : inputs) {
        if (!fs::exists(in)) throw Error("input not found: " + pathStr(in));
        if (fs::is_regular_file(in)) {
            add(in, in.filename().generic_string());
        } else if (fs::is_directory(in)) {
            fs::path abs = fs::absolute(in).lexically_normal();
            if (!abs.has_filename()) abs = abs.parent_path();
            const fs::path base = abs.filename();
            std::vector<fs::path> files;
            for (const auto& e : fs::recursive_directory_iterator(in))
                if (e.is_regular_file()) files.push_back(e.path());
            std::sort(files.begin(), files.end());
            for (const auto& f : files) add(f, (base / f.lexically_relative(in)).generic_string());
        } else {
            throw Error("unsupported input (not a regular file or folder): " + pathStr(in));
        }
    }
    return items;
}

// ---------- writing one entry ----------
void writeEntry(std::ostream& out, const FileItem& item, const Options& opt, std::uint64_t& done,
                std::uint64_t total, const ProgressFn& progress) {
    std::vector<std::uint8_t> buf(kChunk);
    auto report = [&](std::uint64_t n) {
        done += n;
        if (progress) progress(done, total);
    };

    // ---- pass 1: byte histogram + CRC ----
    Freqs freq{};
    Crc32 crc;
    std::uint64_t size = 0;
    {
        std::ifstream in(item.path, std::ios::binary);
        if (!in) throw Error("cannot open for reading: " + pathStr(item.path));
        for (;;) {
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            auto got = static_cast<std::size_t>(in.gcount());
            if (got == 0) break;
            for (std::size_t i = 0; i < got; ++i) ++freq[buf[i]];
            crc.update(buf.data(), got);
            size += got;
            report(got);
        }
        if (in.bad()) throw Error("read error: " + pathStr(item.path));
    }

    // ---- decide: Huffman or Stored? (exact sizes are known before writing) ----
    Lengths lengths = buildCodeLengths(freq);
    std::vector<std::uint8_t> table = serializeLengths(lengths);
    std::uint64_t payload = (encodedBits(freq, lengths) + 7) / 8;
    Mode mode = Mode::Stored;
    if (!opt.forceStore && size > 0 && maxCodeLength(lengths) <= kMaxCodeLength &&
        table.size() + payload < size)
        mode = Mode::Huffman;

    // ---- header ----
    if (item.name.size() > 0xFFFF) throw Error("file name too long: " + item.name);
    putLE(out, item.name.size(), 2);
    out.write(item.name.data(), static_cast<std::streamsize>(item.name.size()));
    putLE(out, static_cast<std::uint8_t>(mode), 1);
    putLE(out, size, 8);
    putLE(out, crc.value(), 4);
    putLE(out, mode == Mode::Huffman ? payload : size, 8);
    if (mode == Mode::Huffman) {
        out.write(reinterpret_cast<const char*>(table.data()), static_cast<std::streamsize>(table.size()));
        if (!out) throw Error("write failed (disk full?)");
    }

    // ---- pass 2: payload ----
    std::ifstream in(item.path, std::ios::binary);
    if (!in) throw Error("cannot open for reading: " + pathStr(item.path));
    std::uint64_t seen = 0;
    Codes codes{};
    if (mode == Mode::Huffman) codes = canonicalCodes(lengths);
    BitWriter bw(out);
    for (;;) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) break;
        if (mode == Mode::Huffman) {
            for (std::size_t i = 0; i < got; ++i) bw.write(codes[buf[i]], lengths[buf[i]]);
        } else {
            out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(got));
            if (!out) throw Error("write failed (disk full?)");
        }
        seen += got;
        report(got);
    }
    if (mode == Mode::Huffman) {
        bw.finish();
        if (bw.bytesWritten() != payload) throw Error("internal error: payload size mismatch");
    }
    if (seen != size) throw Error("file changed while being compressed: " + pathStr(item.path));
}

// ---------- reading ----------
class ArchiveReader {
public:
    explicit ArchiveReader(const fs::path& p) : in_(p, std::ios::binary) {
        if (!in_) throw Error("cannot open archive: " + pathStr(p));
        in_.seekg(0, std::ios::end);
        size_ = static_cast<std::uint64_t>(in_.tellg());
        in_.seekg(0);
        char magic[4] = {};
        in_.read(magic, 4);
        if (in_.gcount() != 4 || !std::equal(magic, magic + 4, kMagic))
            throw Error("not a HuffZip archive: " + pathStr(p));
        std::uint64_t version = getLE(in_, 1);
        if (version != kFormatVersion) throw Error("unsupported archive version " + std::to_string(version));
        count_ = static_cast<std::uint32_t>(getLE(in_, 4));
    }

    std::uint32_t count() const { return count_; }
    std::uint64_t size() const { return size_; }
    std::ifstream& stream() { return in_; }

    EntryInfo readEntry() {
        EntryInfo e;
        e.headerOffset = static_cast<std::uint64_t>(in_.tellg());
        auto nameLen = static_cast<std::size_t>(getLE(in_, 2));
        e.name.assign(nameLen, '\0');
        if (nameLen) in_.read(&e.name[0], static_cast<std::streamsize>(nameLen));
        if (!in_) throw Error("unexpected end of archive (truncated?)");
        validateEntryName(e.name);

        std::uint64_t m = getLE(in_, 1);
        if (m > 1) throw Error("unknown compression method in entry: " + e.name);
        e.mode = static_cast<Mode>(m);
        e.origSize = getLE(in_, 8);
        e.crc = static_cast<std::uint32_t>(getLE(in_, 4));
        e.packedSize = getLE(in_, 8);
        if (e.mode == Mode::Huffman) {
            e.lengths = deserializeLengths(in_);
            validateLengths(e.lengths);
        }
        e.dataOffset = static_cast<std::uint64_t>(in_.tellg());

        if (e.dataOffset > size_ || e.packedSize > size_ - e.dataOffset)
            throw Error("archive is truncated (entry '" + e.name + "' extends past end of file)");
        if (e.mode == Mode::Stored && e.packedSize != e.origSize)
            throw Error("corrupt archive: stored size mismatch in '" + e.name + "'");
        if (e.mode == Mode::Huffman && e.origSize / 8 > e.packedSize)  // >= 1 bit per symbol
            throw Error("corrupt archive: impossible size in '" + e.name + "'");
        return e;
    }

    void skip(const EntryInfo& e) {
        in_.clear();
        in_.seekg(static_cast<std::streamoff>(e.dataOffset + e.packedSize));
    }

private:
    std::ifstream in_;
    std::uint64_t size_ = 0;
    std::uint32_t count_ = 0;
};

// Decode one entry, verify its CRC, optionally write it to `out`.
void decodeEntry(std::ifstream& in, const EntryInfo& e, std::ostream* out, std::uint64_t& done,
                 std::uint64_t total, const ProgressFn& progress) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(e.dataOffset));
    Crc32 crc;
    std::vector<std::uint8_t> buf(1 << 16);
    std::uint64_t left = e.origSize;

    auto emit = [&](std::size_t n) {
        crc.update(buf.data(), n);
        if (out) {
            out->write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(n));
            if (!*out) throw Error("write failed (disk full?)");
        }
        done += n;
        if (progress) progress(done, total);
    };

    if (e.mode == Mode::Stored) {
        while (left) {
            auto want = static_cast<std::size_t>(std::min<std::uint64_t>(left, buf.size()));
            in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(want));
            if (static_cast<std::size_t>(in.gcount()) != want) throw Error("unexpected end of archive (truncated?)");
            emit(want);
            left -= want;
        }
    } else {
        Decoder dec(e.lengths);
        BitReader br(in, e.packedSize);
        while (left) {
            auto want = static_cast<std::size_t>(std::min<std::uint64_t>(left, buf.size()));
            for (std::size_t i = 0; i < want; ++i) buf[i] = dec.decode(br);
            emit(want);
            left -= want;
        }
    }
    if (crc.value() != e.crc) throw Error("CRC mismatch in '" + e.name + "' - the data is corrupt");
}

bool matchesFilter(const std::string& name, const std::vector<std::string>& filter) {
    if (filter.empty()) return true;
    for (const auto& f : filter)
        if (name == f || (name.size() > f.size() && name.compare(0, f.size(), f) == 0 && name[f.size()] == '/'))
            return true;
    return false;
}

std::string normalizeFilter(std::string f) {
    std::replace(f.begin(), f.end(), '\\', '/');
    while (!f.empty() && f.back() == '/') f.pop_back();
    return f;
}

// Shared by extract (write=true) and test (write=false).
Stats processArchive(const fs::path& archive, const fs::path& outDir,
                     const std::vector<std::string>& rawFilter, const Options& opt, bool write,
                     const ProgressFn& progress) {
    std::vector<std::string> filter;
    for (const auto& f : rawFilter) filter.push_back(normalizeFilter(f));

    std::vector<EntryInfo> all = listArchive(archive);
    std::vector<const EntryInfo*> selected;
    std::uint64_t total = 0;
    for (const auto& e : all)
        if (matchesFilter(e.name, filter)) {
            selected.push_back(&e);
            total += e.origSize;
        }
    for (const auto& f : filter) {
        bool hit = std::any_of(all.begin(), all.end(), [&](const EntryInfo& e) { return matchesFilter(e.name, {f}); });
        if (!hit) throw Error("not found in archive: " + f);
    }

    // Refuse up-front if anything would be overwritten, so we never leave half an extraction.
    if (write && !opt.overwrite)
        for (const auto* e : selected)
            if (fs::exists(outDir / fs::path(e->name)))
                throw Error("'" + (outDir / fs::path(e->name)).string() + "' already exists (use --force to overwrite)");

    ArchiveReader reader(archive);
    Stats st;
    std::uint64_t done = 0;
    for (const auto* e : selected) {
        if (write) {
            fs::path target = outDir / fs::path(e->name);
            if (target.has_parent_path()) fs::create_directories(target.parent_path());
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            if (!out) throw Error("cannot create file: " + target.string());
            try {
                decodeEntry(reader.stream(), *e, &out, done, total, progress);
                out.close();
                if (!out) throw Error("write failed: " + target.string());
            } catch (...) {
                out.close();
                std::error_code ec;
                fs::remove(target, ec);  // don't leave a corrupt file behind
                throw;
            }
        } else {
            decodeEntry(reader.stream(), *e, nullptr, done, total, progress);
        }
        ++st.files;
        st.originalBytes += e->origSize;
    }
    st.archiveBytes = reader.size();
    return st;
}

}  // namespace

// ============================ public API ============================

void validateEntryName(const std::string& name) {
    auto bad = [&](const char* why) { throw Error(std::string("unsafe entry name (") + why + "): " + name); };
    if (name.empty()) bad("empty");
    if (name.size() > 0xFFFF) bad("too long");
    if (name.find('\0') != std::string::npos) bad("NUL byte");
    if (name.find('\\') != std::string::npos) bad("backslash");
    if (name.find(':') != std::string::npos) bad("colon / drive letter");
    if (name.front() == '/') bad("absolute path");
    std::size_t start = 0;
    while (start <= name.size()) {
        std::size_t end = name.find('/', start);
        if (end == std::string::npos) end = name.size();
        std::string comp = name.substr(start, end - start);
        if (comp.empty()) bad("empty path component");
        if (comp == "." || comp == "..") bad("'.' or '..' component");
        start = end + 1;
    }
}

Stats createArchive(const fs::path& archive, const std::vector<fs::path>& inputs, const Options& opt,
                    const ProgressFn& progress) {
    std::error_code ec;
    if (fs::exists(archive, ec) && !opt.overwrite)
        throw Error("'" + archive.string() + "' already exists (use --force to overwrite)");

    std::vector<FileItem> items = collectInputs(inputs, archive);
    if (items.empty()) throw Error("nothing to add: no regular files found");

    std::uint64_t total = 0;
    for (const auto& it : items) total += fs::file_size(it.path);
    total *= 2;  // two passes over every file

    // Write to a temp file and rename at the end -> a crash never leaves a half-written archive.
    fs::path tmp = archive;
    tmp += ".tmp";
    Stats st;
    try {
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) throw Error("cannot create archive: " + archive.string());
            out.write(kMagic, 4);
            putLE(out, kFormatVersion, 1);
            putLE(out, items.size(), 4);
            std::uint64_t done = 0;
            for (const auto& it : items) {
                writeEntry(out, it, opt, done, total, progress);
                ++st.files;
            }
            out.flush();
            if (!out) throw Error("write failed (disk full?)");
        }
        if (fs::exists(archive, ec)) fs::remove(archive);
        fs::rename(tmp, archive);
    } catch (...) {
        fs::remove(tmp, ec);
        throw;
    }
    st.originalBytes = total / 2;
    st.archiveBytes = fs::file_size(archive);
    return st;
}

std::vector<EntryInfo> listArchive(const fs::path& archive) {
    ArchiveReader r(archive);
    std::vector<EntryInfo> entries;
    entries.reserve(r.count());
    for (std::uint32_t i = 0; i < r.count(); ++i) {
        entries.push_back(r.readEntry());
        r.skip(entries.back());
    }
    return entries;
}

Stats testArchive(const fs::path& archive, const ProgressFn& progress) {
    return processArchive(archive, {}, {}, Options{}, false, progress);
}

Stats extractArchive(const fs::path& archive, const fs::path& outDir,
                     const std::vector<std::string>& filter, const Options& opt, const ProgressFn& progress) {
    return processArchive(archive, outDir, filter, opt, true, progress);
}

Analysis analyzeFile(const fs::path& file, const ProgressFn& progress) {
    if (!fs::is_regular_file(file)) throw Error("not a regular file: " + file.string());
    std::ifstream in(file, std::ios::binary);
    if (!in) throw Error("cannot open: " + file.string());
    Analysis a;
    std::vector<std::uint8_t> buf(kChunk);
    const std::uint64_t total = fs::file_size(file);
    for (;;) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) break;
        for (std::size_t i = 0; i < got; ++i) ++a.freq[buf[i]];
        a.size += got;
        if (progress) progress(a.size, total);
    }
    a.lengths = buildCodeLengths(a.freq);
    for (auto f : a.freq) a.distinct += (f != 0);
    a.entropy = entropyBitsPerSymbol(a.freq);
    std::uint64_t bits = encodedBits(a.freq, a.lengths);
    a.avgCodeLength = a.size ? static_cast<double>(bits) / static_cast<double>(a.size) : 0.0;
    a.payloadBytes = (bits + 7) / 8;
    a.tableBytes = a.size ? serializeLengths(a.lengths).size() : 0;
    return a;
}

}  // namespace hz
