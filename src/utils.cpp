#include "huffzip/utils.hpp"

#include <cstdio>

#ifdef _WIN32
#include <io.h>
#define HZ_ISATTY _isatty
#define HZ_FILENO _fileno
#else
#include <unistd.h>
#define HZ_ISATTY isatty
#define HZ_FILENO fileno
#endif

namespace hz {

std::string formatBytes(std::uint64_t n) {
    if (n < 1024) return std::to_string(n) + " B";
    static const char* units[] = {"KB", "MB", "GB", "TB", "PB"};
    double v = static_cast<double>(n);
    int u = -1;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f %s", v, units[u]);
    return buf;
}

std::string symbolName(int s) {
    switch (s) {
        case 0: return "NUL";
        case 9: return "TAB";
        case 10: return "LF";
        case 13: return "CR";
        case 32: return "SPACE";
        case 34: return "DQUOTE";
        case 92: return "BSLASH";
    }
    if (s > 32 && s < 127) return std::string("'") + static_cast<char>(s) + "'";
    char buf[8];
    std::snprintf(buf, sizeof buf, "0x%02X", s);
    return buf;
}

std::string codeToString(std::uint64_t code, unsigned n) {
    std::string s;
    for (unsigned i = n; i-- > 0;) s.push_back(((code >> i) & 1u) ? '1' : '0');
    return s;
}

bool stderrIsTerminal() { return HZ_ISATTY(HZ_FILENO(stderr)) != 0; }

}  // namespace hz
