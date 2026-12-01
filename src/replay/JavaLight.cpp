#include "replay/JavaLight.h"
#include "replay/JeTables.h"
#include <algorithm>

namespace tsukuyomi::replay {
void computeLight(Column& column, const std::function<const Column*(int, int)>& neighbor)
{
    constexpr int width = 48, plane = width * width;
    const int height = static_cast<int>(column.sections.size()) * 16;
    if (!height) return;
    const int size = plane * height;
    const bool overworld = column.dim == Dimension::Overworld;
    Bytes damp(size), emission(size), down(size), sky(overworld ? size : 0), block(size);
    std::array<std::uint8_t, 65536> cachedDamp;
    cachedDamp.fill(255);
    std::array<std::uint8_t, 65536> cachedEmit{}, cachedDown{};
    for (int cz = 0; cz < 3; ++cz)
        for (int cx = 0; cx < 3; ++cx) {
            const auto* c = (cx == 1 && cz == 1) ? &column : neighbor(column.cx + cx - 1, column.cz + cz - 1);
            for (int s = 0; s < height / 16; ++s)
                for (int y = 0; y < 16; ++y)
                    for (int z = 0; z < 16; ++z)
                        for (int x = 0; x < 16; ++x) {
                            const auto* section = c && c->dim == column.dim && s < static_cast<int>(c->sections.size()) ? &c->sections[s] : nullptr;
                            const auto state = section && section->blocks.size() == 4096 ? section->blocks[(y << 8) | (z << 4) | x] : std::uint16_t{0};
                            if (cachedDamp[state] == 255) {
                                cachedDamp[state] = static_cast<std::uint8_t>(std::max(1, jetables::lightDampening(state)));
                                cachedEmit[state] = static_cast<std::uint8_t>(jetables::lightEmission(state));
                                cachedDown[state] = jetables::skylightPassesDown(state);
                            }
                            const int at = (s * 16 + y) * plane + (cz * 16 + z) * width + cx * 16 + x;
                            damp[at] = cachedDamp[state];
                            emission[at] = cachedEmit[state];
                            down[at] = cachedDown[state];
                        }
        }
    if (overworld)
        for (int z = 0; z < width; ++z)
            for (int x = 0; x < width; ++x) {
                int value = 15;
                for (int y = height - 1; y >= 0; --y) {
                    const int at = y * plane + z * width + x;
                    if (!(value == 15 && down[at])) value = std::max(0, value - damp[at]);
                    sky[at] = static_cast<std::uint8_t>(value);
                }
            }
    auto flood = [&](Bytes& light, bool skyLight) {
        std::vector<int> queue;
        for (int y = 0; y < height; ++y)
            for (int z = 0; z < width; ++z)
                for (int x = 0; x < width; ++x) {
                    const int at = y * plane + z * width + x, value = light[at];
                    if (value <= 1) continue;
                    const auto improves = [&](int n) { return value > light[n] + damp[n]; };
                    if (!skyLight || (x > 0 && improves(at - 1)) || (x + 1 < width && improves(at + 1)) || (z > 0 && improves(at - width)) ||
                        (z + 1 < width && improves(at + width)) || (y > 0 && improves(at - plane)) || (y + 1 < height && improves(at + plane)))
                        queue.push_back(at);
                }
        for (std::size_t head = 0; head < queue.size(); ++head) {
            const int at = queue[head], value = light[at], x = at % width, z = (at / width) % width, y = at / plane;
            auto visit = [&](int n) {
                const int next = value - damp[n];
                if (next > light[n]) {
                    light[n] = static_cast<std::uint8_t>(next);
                    queue.push_back(n);
                }
            };
            if (x > 0) visit(at - 1);
            if (x + 1 < width) visit(at + 1);
            if (z > 0) visit(at - width);
            if (z + 1 < width) visit(at + width);
            if (y > 0) visit(at - plane);
            if (y + 1 < height) visit(at + plane);
        }
    };
    if (overworld) flood(sky, true);
    block = std::move(emission);
    flood(block, false);
    for (int s = 0; s < height / 16; ++s) {
        auto& section = column.sections[s];
        section.block.assign(2048, 0);
        if (overworld)
            section.sky.assign(2048, 0);
        else
            section.sky.clear();
        for (int y = 0; y < 16; ++y)
            for (int z = 0; z < 16; ++z)
                for (int x = 0; x < 16; ++x) {
                    const int je = (y << 8) | (z << 4) | x, at = (s * 16 + y) * plane + (z + 16) * width + x + 16, shift = (je & 1) * 4;
                    section.block[je / 2] |= block[at] << shift;
                    if (overworld) section.sky[je / 2] |= sky[at] << shift;
                }
    }
}
}
