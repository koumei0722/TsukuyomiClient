#include "render/ShapeGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <unordered_map>
#include <unordered_set>

namespace tsukuyomi::shapegeom {

namespace {

constexpr double kGrid = 4096.0;

using Point = std::array<std::int64_t, 3>;

Point keyOf(const double v[3])
{
    return {std::llround(v[0] * kGrid), std::llround(v[1] * kGrid), std::llround(v[2] * kGrid)};
}

struct PointHash {
    std::size_t operator()(const Point& p) const
    {
        std::uint64_t h = 1469598103934665603ULL;
        for (const std::int64_t v : p) h = (h ^ static_cast<std::uint64_t>(v)) * 1099511628211ULL;
        return static_cast<std::size_t>(h);
    }
};

struct Segment {
    Point a, b;
    bool operator==(const Segment&) const = default;
};
Segment segmentOf(const Point& a, const Point& b)
{
    return a < b ? Segment{a, b} : Segment{b, a};
}

struct Plane {
    std::int64_t n[3]{};
    std::int64_t d = 0;
    bool operator==(const Plane&) const = default;
};

bool planeOf(const Quad& q, Plane& out)
{
    const double e1[3] = {q.p[1][0] - q.p[0][0], q.p[1][1] - q.p[0][1], q.p[1][2] - q.p[0][2]};
    const double e2[3] = {q.p[2][0] - q.p[0][0], q.p[2][1] - q.p[0][1], q.p[2][2] - q.p[0][2]};
    double n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(length > 1e-9)) {
        const double e3[3] = {q.p[3][0] - q.p[0][0], q.p[3][1] - q.p[0][1], q.p[3][2] - q.p[0][2]};
        n[0] = e2[1] * e3[2] - e2[2] * e3[1];
        n[1] = e2[2] * e3[0] - e2[0] * e3[2];
        n[2] = e2[0] * e3[1] - e2[1] * e3[0];
        length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!(length > 1e-9)) return false;
    }
    for (double& v : n) v /= length;
    for (const double v : n) {
        if (std::fabs(v) > 1e-6) {
            if (v < 0) {
                for (double& w : n) w = -w;
            }
            break;
        }
    }
    for (int i = 0; i < 3; ++i) out.n[i] = std::llround(n[i] * 1024.0);
    out.d = std::llround((n[0] * q.p[0][0] + n[1] * q.p[0][1] + n[2] * q.p[0][2]) * kGrid);
    return true;
}

double area(const Quad& q)
{
    const auto tri = [&q](int a, int b, int c) {
        const double e1[3] = {q.p[b][0] - q.p[a][0], q.p[b][1] - q.p[a][1], q.p[b][2] - q.p[a][2]};
        const double e2[3] = {q.p[c][0] - q.p[a][0], q.p[c][1] - q.p[a][1], q.p[c][2] - q.p[a][2]};
        const double n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
        return std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) * 0.5;
    };
    return tri(0, 1, 2) + tri(0, 2, 3);
}

}

void cubeFaces(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t mask, std::uint32_t cell, std::uint32_t tag,
               std::vector<Quad>& out)
{
    const double x0 = x, y0 = y, z0 = z, x1 = x + 1.0, y1 = y + 1.0, z1 = z + 1.0;
    const double faces[6][4][3] = {
        {{x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}},
        {{x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}},
        {{x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {x1, y0, z0}},
        {{x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}},
        {{x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}},
        {{x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}},
    };
    for (int d = 0; d < 6; ++d) {
        if ((mask & (1u << d)) == 0) continue;
        Quad q;
        for (int i = 0; i < 4; ++i) {
            for (int k = 0; k < 3; ++k) q.p[i][k] = faces[d][i][k];
        }
        q.cell = cell;
        q.tag = tag;
        out.push_back(q);
    }
}

int cubeFaceOf(const Quad& quad, std::int32_t x, std::int32_t y, std::int32_t z)
{
    constexpr double kEps = 1e-4;
    const double planes[6] = {static_cast<double>(y), y + 1.0, static_cast<double>(z), z + 1.0, static_cast<double>(x), x + 1.0};
    static constexpr int kAxis[6] = {1, 1, 2, 2, 0, 0};
    for (int d = 0; d < 6; ++d) {
        bool on = true;
        for (int i = 0; i < 4 && on; ++i) on = std::fabs(quad.p[i][kAxis[d]] - planes[d]) < kEps;
        if (on) return d;
    }
    return -1;
}

void dropDuplicates(std::vector<Quad>& quads)
{
    struct Key {
        std::uint32_t cell;
        std::array<Point, 4> corners;
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& k) const
        {
            std::size_t h = k.cell;
            for (const Point& p : k.corners) h = h * 1315423911u ^ PointHash{}(p);
            return h;
        }
    };
    std::unordered_set<Key, KeyHash> seen;
    seen.reserve(quads.size());
    std::size_t kept = 0;
    for (std::size_t i = 0; i < quads.size(); ++i) {
        const Quad& q = quads[i];
        if (!(area(q) > 1e-7)) continue;
        Key key{q.cell, {keyOf(q.p[0]), keyOf(q.p[1]), keyOf(q.p[2]), keyOf(q.p[3])}};
        std::sort(key.corners.begin(), key.corners.end());
        if (!seen.insert(key).second) continue;
        quads[kept++] = q;
    }
    quads.resize(kept);
}

std::vector<Edge> outline(const std::vector<Quad>& quads)
{
    struct Owner {
        std::uint32_t cell;
        Plane plane;
        bool operator==(const Owner&) const = default;
    };
    struct SegmentHash {
        std::size_t operator()(const Segment& s) const { return PointHash{}(s.a) * 31u ^ PointHash{}(s.b); }
    };
    struct Use {
        std::vector<std::pair<Owner, int>> owners;
        std::size_t first = 0;
        int corner = 0;
    };
    std::unordered_map<Segment, Use, SegmentHash> uses;
    std::vector<Segment> order;
    uses.reserve(quads.size() * 4);
    for (std::size_t i = 0; i < quads.size(); ++i) {
        const Quad& q = quads[i];
        Plane plane;
        if (!planeOf(q, plane)) continue;
        const Point corners[4] = {keyOf(q.p[0]), keyOf(q.p[1]), keyOf(q.p[2]), keyOf(q.p[3])};
        for (int c = 0; c < 4; ++c) {
            const Point& a = corners[c];
            const Point& b = corners[(c + 1) % 4];
            if (a == b) continue;
            const Segment s = segmentOf(a, b);
            auto [it, inserted] = uses.try_emplace(s);
            if (inserted) {
                it->second.first = i;
                it->second.corner = c;
                order.push_back(s);
            }
            const Owner owner{q.cell, plane};
            auto found = std::find_if(it->second.owners.begin(), it->second.owners.end(),
                                      [&owner](const auto& entry) { return entry.first == owner; });
            if (found == it->second.owners.end()) it->second.owners.emplace_back(owner, 1);
            else ++found->second;
        }
    }
    std::vector<Edge> out;
    out.reserve(order.size());
    for (const Segment& s : order) {
        const Use& use = uses.at(s);
        const bool boundary = std::any_of(use.owners.begin(), use.owners.end(), [](const auto& e) { return e.second == 1; });
        if (!boundary) continue;
        const Quad& q = quads[use.first];
        Edge edge;
        for (int k = 0; k < 3; ++k) {
            edge.a[k] = q.p[use.corner][k];
            edge.b[k] = q.p[(use.corner + 1) % 4][k];
        }
        edge.tag = q.tag;
        out.push_back(edge);
    }
    return out;
}

}
