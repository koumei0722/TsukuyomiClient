#pragma once

#include <cstdint>
#include <vector>

namespace tsukuyomi::shapegeom {

struct Quad {
    double p[4][3]{};
    std::uint32_t cell = 0;
    std::uint32_t tag = 0;
};

struct Edge {
    double a[3]{};
    double b[3]{};
    std::uint32_t tag = 0;
};

void cubeFaces(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t mask, std::uint32_t cell, std::uint32_t tag,
               std::vector<Quad>& out);

int cubeFaceOf(const Quad& quad, std::int32_t x, std::int32_t y, std::int32_t z);

void dropDuplicates(std::vector<Quad>& quads);

std::vector<Edge> outline(const std::vector<Quad>& quads);

}
