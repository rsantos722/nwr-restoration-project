#include "ai.hpp"

#include <cmath>

namespace nwr {

AiLine parse_ai(const Bytes& b) {
    require(!b.empty(), "ai: empty file");
    require(b.size() % kAiRecordSize == 0, "ai: size is not a multiple of 56 bytes");
    AiLine line;
    const std::size_t count = b.size() / kAiRecordSize;
    line.points.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        AiPoint p;
        for (int k = 0; k < 14; ++k) {
            p.f[k] = rd_f32(b, i * kAiRecordSize + 4 * k);
            require(std::isfinite(p.f[k]), "ai: non-finite record value");
        }
        line.points.push_back(p);
    }
    return line;
}

}  // namespace nwr
