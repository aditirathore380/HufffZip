// HuffZip command-line interface.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "huffzip/archive.hpp"
#include "huffzip/utils.hpp"

using namespace hz;

namespace {

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Args {
    std::string command;
    std::vector<std::string> positional;
    bool force = false, quiet = false, store = false, table = false;
    std::string output, dot;
};

void printUsage(std::FILE* f) {
    std::fprintf(f,
        "HuffZip %s - Huffman compression tool & archiver\n"
        "\n"
        "USAGE\n"
        "  huffzip compress   <file|folder> [-o out.hz]      quick compress -> <name>.hz\n"
        "  huffzip decompress <archive.hz>  [-o outdir]      quick extract\n"
        "  huffzip add        <archive.hz> <files|folders...> create an archive\n"
        "  huffzip extract    <archive.hz> [names...] [-o outdir]\n"
        "  huffzip list       <archive.hz>                   show contents + ratios\n"
        "  huffzip test       <archive.hz>                   verify CRC-32 of every file\n"
        "  huffzip analyze    <file> [--table] [--dot f.dot] entropy, code table, tree\n"
        "\n"
        "SHORT NAMES   c = compress, d = decompress, a = add, x = extract, l = list, t = test\n"
        "\n"
        "OPTIONS\n"
        "  -o, --output <path>   output archive (compress) or folder (extract)\n"
        "  -f, --force           overwrite existing files\n"
        "      --store           don't compress (store only)\n"
        "  -q, --quiet           no progress bar\n"
        "      --table           analyze: print the full code table\n"
        "      --dot <file>      analyze: write the Huffman tree as Graphviz DOT\n"
        "  -h, --help            this help      -v, --version\n"
        "\n"
        "EXAMPLES\n"
        "  huffzip c report.txt\n"
        "  huffzip a backup.hz photos docs\\notes.txt\n"
        "  huffzip x backup.hz photos -o restored\n",
        kVersionString);
}

Args parseArgs(int argc, char** argv) {
    Args a;
    if (argc < 2) throw UsageError("no command given");
    a.command = argv[1];
    for (int i = 2; i < argc; ++i) {
        std::string s = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) throw UsageError("option " + s + " needs a value");
            return argv[++i];
        };
        if (s == "-f" || s == "--force") a.force = true;
        else if (s == "-q" || s == "--quiet") a.quiet = true;
        else if (s == "--store") a.store = true;
        else if (s == "--table") a.table = true;
        else if (s == "-o" || s == "--output") a.output = value();
        else if (s == "--dot") a.dot = value();
        else if (s.size() > 1 && s[0] == '-') throw UsageError("unknown option: " + s);
        else a.positional.push_back(s);
    }
    return a;
}

class ProgressBar {
public:
    explicit ProgressBar(bool enabled) : enabled_(enabled) {}
    void operator()(std::uint64_t done, std::uint64_t total) {
        if (!enabled_ || total == 0) return;
        int pct = static_cast<int>(std::min<std::uint64_t>(100, done * 100 / total));
        if (pct == last_) return;
        last_ = pct;
        const int W = 30;
        int filled = pct * W / 100;
        std::string bar(static_cast<std::size_t>(filled), '#');
        bar.append(static_cast<std::size_t>(W - filled), '-');
        std::fprintf(stderr, "\r  [%s] %3d%%", bar.c_str(), pct);
        shown_ = true;
    }
    void finish() {
        if (shown_) std::fprintf(stderr, "\r%*s\r", 50, "");
        shown_ = false;
    }
private:
    bool enabled_, shown_ = false;
    int last_ = -1;
};

struct Timer {
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    double seconds() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
};

std::string pct(std::uint64_t part, std::uint64_t whole) {
    if (whole == 0) return "-";
    char b[16];
    std::snprintf(b, sizeof b, "%.1f%%", 100.0 * static_cast<double>(part) / static_cast<double>(whole));
    return b;
}

std::string defaultArchiveName(std::string in) {
    while (in.size() > 1 && (in.back() == '/' || in.back() == '\\')) in.pop_back();
    if (in == "." || in == "..") in = fs::absolute(in).lexically_normal().parent_path().filename().string();
    if (in.empty()) in = "archive";
    return in + ".hz";
}

void summary(const char* verb, const Stats& st, double secs, bool showRatio) {
    std::printf("%s %llu file(s): %s", verb, static_cast<unsigned long long>(st.files),
                formatBytes(st.originalBytes).c_str());
    if (showRatio) {
        std::printf(" -> %s  (ratio %s, saved %s)", formatBytes(st.archiveBytes).c_str(),
                    pct(st.archiveBytes, st.originalBytes).c_str(),
                    st.originalBytes ? pct(st.originalBytes - std::min(st.originalBytes, st.archiveBytes), st.originalBytes).c_str() : "-");
    }
    std::printf("  [%.2fs]\n", secs);
}

int doCreate(const std::string& archive, const std::vector<std::string>& inputs, const Args& a) {
    ProgressBar bar(!a.quiet && stderrIsTerminal());
    Options opt;
    opt.overwrite = a.force;
    opt.forceStore = a.store;
    std::vector<fs::path> paths(inputs.begin(), inputs.end());
    Timer t;
    Stats st;
    try {
        st = createArchive(archive, paths, opt, [&](std::uint64_t d, std::uint64_t n) { bar(d, n); });
    } catch (...) { bar.finish(); throw; }
    bar.finish();
    summary("Added", st, t.seconds(), true);
    std::printf("Archive: %s\n", archive.c_str());
    return 0;
}

int doExtract(const std::string& archive, const std::vector<std::string>& names, const Args& a) {
    ProgressBar bar(!a.quiet && stderrIsTerminal());
    Options opt;
    opt.overwrite = a.force;
    fs::path out = a.output.empty() ? fs::path(".") : fs::path(a.output);
    Timer t;
    Stats st;
    try {
        st = extractArchive(archive, out, names, opt, [&](std::uint64_t d, std::uint64_t n) { bar(d, n); });
    } catch (...) { bar.finish(); throw; }
    bar.finish();
    summary("Extracted", st, t.seconds(), false);
    std::printf("All CRC-32 checks passed. Output folder: %s\n", out.string().c_str());
    return 0;
}

int doList(const std::string& archive) {
    auto entries = listArchive(archive);
    std::size_t w = 4;
    for (const auto& e : entries) w = std::max(w, std::min<std::size_t>(e.name.size(), 56));
    std::printf("Archive: %s\n\n", archive.c_str());
    std::printf("%-*s  %-7s %10s %10s %7s  %s\n", static_cast<int>(w), "Name", "Method", "Original", "Packed", "Ratio", "CRC-32");
    std::printf("%s\n", std::string(w + 52, '-').c_str());
    std::uint64_t o = 0, p = 0;
    for (const auto& e : entries) {
        std::printf("%-*s  %-7s %10s %10s %7s  %08X\n", static_cast<int>(w), e.name.c_str(),
                    e.mode == Mode::Huffman ? "huffman" : "stored", formatBytes(e.origSize).c_str(),
                    formatBytes(e.totalBytes()).c_str(), pct(e.totalBytes(), e.origSize).c_str(), e.crc);
        o += e.origSize;
        p += e.totalBytes();
    }
    std::printf("%s\n", std::string(w + 52, '-').c_str());
    std::printf("%-*s  %-7s %10s %10s %7s\n", static_cast<int>(w),
                (std::to_string(entries.size()) + " file(s)").c_str(), "", formatBytes(o).c_str(),
                formatBytes(p).c_str(), pct(p, o).c_str());
    return 0;
}

int doTest(const std::string& archive, const Args& a) {
    ProgressBar bar(!a.quiet && stderrIsTerminal());
    Timer t;
    Stats st;
    try {
        st = testArchive(archive, [&](std::uint64_t d, std::uint64_t n) { bar(d, n); });
    } catch (...) { bar.finish(); throw; }
    bar.finish();
    std::printf("OK: %llu file(s), %s verified, no errors  [%.2fs]\n",
                static_cast<unsigned long long>(st.files), formatBytes(st.originalBytes).c_str(), t.seconds());
    return 0;
}

int doAnalyze(const std::string& file, const Args& a) {
    ProgressBar bar(!a.quiet && stderrIsTerminal());
    Analysis an;
    try {
        an = analyzeFile(file, [&](std::uint64_t d, std::uint64_t n) { bar(d, n); });
    } catch (...) { bar.finish(); throw; }
    bar.finish();
    if (an.size == 0) { std::printf("File is empty - nothing to analyze.\n"); return 0; }

    std::uint64_t est = an.tableBytes + an.payloadBytes;
    double lower = an.entropy * static_cast<double>(an.size) / 8.0;
    std::printf("File:                %s\n", file.c_str());
    std::printf("Size:                %s (%llu bytes)\n", formatBytes(an.size).c_str(), static_cast<unsigned long long>(an.size));
    std::printf("Distinct byte values: %u / 256\n", an.distinct);
    std::printf("Shannon entropy:     %.3f bits/byte  (theoretical minimum ~ %s)\n", an.entropy, formatBytes(static_cast<std::uint64_t>(lower)).c_str());
    std::printf("Huffman avg length:  %.3f bits/byte  (always within 1 bit of entropy)\n", an.avgCodeLength);
    std::printf("Longest code:        %u bits\n", maxCodeLength(an.lengths));
    std::printf("Estimated output:    %s  (table %llu B + data %s)  ratio %s\n", formatBytes(est).c_str(),
                static_cast<unsigned long long>(an.tableBytes), formatBytes(an.payloadBytes).c_str(), pct(est, an.size).c_str());
    std::printf("Verdict:             %s\n", est < an.size ? "compressible - Huffman mode will be used"
                                                           : "not compressible - HuffZip will store it as-is");

    Codes codes = canonicalCodes(an.lengths);
    std::vector<int> syms;
    for (int s = 0; s < 256; ++s) if (an.freq[static_cast<std::size_t>(s)]) syms.push_back(s);
    std::sort(syms.begin(), syms.end(), [&](int x, int y) {
        auto fx = an.freq[static_cast<std::size_t>(x)], fy = an.freq[static_cast<std::size_t>(y)];
        return fx != fy ? fx > fy : x < y;
    });
    std::size_t shown = a.table ? syms.size() : std::min<std::size_t>(syms.size(), 10);
    std::printf("\n%s code table (%zu of %zu symbols):\n", a.table ? "Full" : "Top", shown, syms.size());
    std::printf("  %-8s %12s %8s %5s  %s\n", "Byte", "Count", "Share", "Bits", "Code");
    for (std::size_t i = 0; i < shown; ++i) {
        auto s = static_cast<std::size_t>(syms[i]);
        std::printf("  %-8s %12llu %8s %5u  %s\n", symbolName(syms[i]).c_str(), static_cast<unsigned long long>(an.freq[s]),
                    pct(an.freq[s], an.size).c_str(), static_cast<unsigned>(an.lengths[s]),
                    codeToString(codes[s], an.lengths[s]).c_str());
    }
    if (!a.dot.empty()) {
        std::FILE* f = std::fopen(a.dot.c_str(), "wb");
        if (!f) throw Error("cannot write " + a.dot);
        std::string dot = toDot(an.lengths, an.freq);
        std::fwrite(dot.data(), 1, dot.size(), f);
        std::fclose(f);
        std::printf("\nTree written to %s  (render: dot -Tpng %s -o tree.png)\n", a.dot.c_str(), a.dot.c_str());
    }
    return 0;
}

int run(int argc, char** argv) {
    std::string first = argc > 1 ? argv[1] : "";
    if (first == "-h" || first == "--help" || first == "help") { printUsage(stdout); return 0; }
    if (first == "-v" || first == "--version" || first == "version") { std::printf("HuffZip %s\n", kVersionString); return 0; }

    Args a = parseArgs(argc, argv);
    const std::string& c = a.command;
    auto& p = a.positional;
    auto need = [&](std::size_t n, const char* what) {
        if (p.size() < n) throw UsageError(std::string("missing argument: ") + what);
    };

    if (c == "compress" || c == "c") {
        need(1, "<file|folder>");
        if (p.size() > 1) throw UsageError("'compress' takes one input; use 'add' to pack several");
        return doCreate(a.output.empty() ? defaultArchiveName(p[0]) : a.output, p, a);
    }
    if (c == "add" || c == "a") {
        need(2, "<archive.hz> <files...>");
        return doCreate(p[0], std::vector<std::string>(p.begin() + 1, p.end()), a);
    }
    if (c == "decompress" || c == "d") {
        need(1, "<archive.hz>");
        return doExtract(p[0], {}, a);
    }
    if (c == "extract" || c == "x") {
        need(1, "<archive.hz>");
        return doExtract(p[0], std::vector<std::string>(p.begin() + 1, p.end()), a);
    }
    if (c == "list" || c == "l") { need(1, "<archive.hz>"); return doList(p[0]); }
    if (c == "test" || c == "t") { need(1, "<archive.hz>"); return doTest(p[0], a); }
    if (c == "analyze") { need(1, "<file>"); return doAnalyze(p[0], a); }
    throw UsageError("unknown command: " + c);
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const UsageError& e) {
        std::fprintf(stderr, "usage error: %s\n\n", e.what());
        printUsage(stderr);
        return 2;
    } catch (const Error& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
