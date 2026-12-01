#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "render/ShapeGeometry.h"

namespace tsukuyomi::schematic {
struct RenderSnapshot;
}

namespace tsukuyomi::blockshape {

enum class Source : int { BlockHighlight = 0, LiquidView = 1, Count };

struct Cell {
    std::int32_t x = 0, y = 0, z = 0;
    const void* block = nullptr;
    std::uint8_t exposed = 0;
    std::uint32_t tag = 0;
    std::uint8_t hidden = 0;
    bool schematic = false;
};

struct Section {
    std::int32_t cx = 0, cy = 0, cz = 0;
    std::uint64_t signature = 0;
    std::vector<Cell> cells;
};

struct Request {
    std::uint64_t version = 0;
    std::uint64_t generation = 0;
    std::vector<Section> sections;
};

struct Result {
    std::uint64_t version = 0;
    std::vector<shapegeom::Quad> quads;
    std::vector<shapegeom::Edge> lines;
    std::size_t cells = 0;
    std::size_t substituted = 0;
};

bool available();
void submit(Source source, Request request);
bool take(Source source, Result& out);
void clear(Source source);
void process(void* lrp, void* ctx);

enum class ShapeStatus { Done, Busy, Failed };
ShapeStatus shapeCells(void* lrp, void* ctx, const std::int32_t origin[3], const std::vector<Cell>& cells,
                       const schematic::RenderSnapshot* window, std::vector<shapegeom::Quad>& quads,
                       std::vector<shapegeom::Edge>& lines);

class RequestBuilder {
public:
    void reset(std::int32_t x0, std::int32_t y0, std::int32_t z0, std::int32_t sx, std::int32_t sy, std::int32_t sz);
    void setBlock(std::int32_t x, std::int32_t y, std::int32_t z, const void* block, const void* extra);
    void addCell(std::int32_t x, std::int32_t y, std::int32_t z, const void* block, std::uint32_t tag);
    void setCubes(bool on, const void* standIn)
    {
        m_cubes = on;
        m_standIn = standIn;
    }
    std::size_t cellCount() const { return m_cells.size(); }
    Request build(std::uint64_t version, std::uint64_t generation, const std::function<bool(const void*)>& solid) const;

private:
    struct Slot {
        const void* block = nullptr;
        const void* extra = nullptr;
        bool cell = false;
    };
    const Slot* at(std::int32_t x, std::int32_t y, std::int32_t z) const;

    std::int32_t m_x0 = 0, m_y0 = 0, m_z0 = 0, m_sx = 0, m_sy = 0, m_sz = 0;
    std::vector<Slot> m_grid;
    std::vector<Cell> m_cells;
    bool m_cubes = false;
    const void* m_standIn = nullptr;
};

bool sameSections(const Request& a, const Request& b);

}
