#include "huffzip/crc32.hpp"

#include <array>

namespace hz {
namespace {

std::array<std::uint32_t, 256> makeTable() {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        t[i] = c;
    }
    return t;
}

}  // namespace

void Crc32::update(const void* data, std::size_t len) {
    static const std::array<std::uint32_t, 256> table = makeTable();
    const auto* p = static_cast<const unsigned char*>(data);
    std::uint32_t c = crc_;
    for (std::size_t i = 0; i < len; ++i) c = table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    crc_ = c;
}

}  // namespace hz
