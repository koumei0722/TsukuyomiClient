#include "game/AreaSelection.h"

#include <algorithm>
#include <array>
#include <limits>
#include "core/Json.h"

namespace tsukuyomi::selection {
bool Area::boundsOf(std::int32_t lo[3], std::int32_t hi[3]) const
{
    bool found = false;
    for (const auto& b : boxes) {
        if (!b.has1 || !b.has2) continue;
        for (int a = 0; a < 3; ++a) {
            const auto low = (std::min)(b.p1[a], b.p2[a]);
            const auto high = (std::max)(b.p1[a], b.p2[a]);
            lo[a] = found ? (std::min)(lo[a], low) : low;
            hi[a] = found ? (std::max)(hi[a], high) : high;
        }
        found = true;
    }
    return found;
}

bool Area::insideAnyBox(std::int32_t x, std::int32_t y, std::int32_t z) const
{
    const std::int32_t p[3]{x,y,z};
    for (const auto& b : boxes) {
        if (!b.has1 || !b.has2) continue;
        bool inside = true;
        for (int a = 0; a < 3; ++a)
            inside &= p[a] >= (std::min)(b.p1[a],b.p2[a]) && p[a] <= (std::max)(b.p1[a],b.p2[a]);
        if (inside) return true;
    }
    return false;
}

namespace {
using Bounds = std::array<std::int64_t, 6>;

void sortUnique(std::vector<std::int64_t>& cuts)
{
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
}

std::uint64_t unionVolume(const std::vector<Bounds>& boxes)
{
    std::vector<std::int64_t> xs, ys;
    std::vector<const Bounds*> active;
    std::vector<std::pair<std::int64_t,std::int64_t>> spans;
    for (const auto& box : boxes) {
        xs.push_back(box[0]);
        xs.push_back(box[3]);
    }
    sortUnique(xs);
    std::uint64_t total = 0;
    for (std::size_t x = 1; x < xs.size(); ++x) {
        active.clear();
        ys.clear();
        for (const auto& box : boxes) {
            if (xs[x-1] < box[0] || xs[x-1] >= box[3]) continue;
            active.push_back(&box);
            ys.push_back(box[1]);
            ys.push_back(box[4]);
        }
        sortUnique(ys);
        for (std::size_t y = 1; y < ys.size(); ++y) {
            spans.clear();
            for (const auto* box : active) {
                if (ys[y-1] >= (*box)[1] && ys[y-1] < (*box)[4])
                    spans.emplace_back((*box)[2], (*box)[5]);
            }
            std::sort(spans.begin(), spans.end());
            std::int64_t end = INT64_MIN;
            std::uint64_t depth = 0;
            for (const auto& [lo, hi] : spans) {
                if (hi <= end) continue;
                depth += hi - (std::max)(lo, end);
                end = hi;
            }
            if (!depth) continue;
            const auto width = static_cast<std::uint64_t>(xs[x] - xs[x-1]);
            const auto height = static_cast<std::uint64_t>(ys[y] - ys[y-1]);
            if (width > (UINT64_MAX - total) / height / depth) return UINT64_MAX;
            total += width * height * depth;
        }
    }
    return total;
}
}

std::uint64_t Area::blockCount() const
{
    thread_local std::vector<Bounds> previous, current;
    thread_local std::uint64_t volume = 0;
    current.clear();
    for (const auto& box : boxes) {
        if (!box.has1 || !box.has2) continue;
        Bounds bounds;
        for (int axis = 0; axis < 3; ++axis) {
            bounds[axis] = (std::min)(box.p1[axis],box.p2[axis]);
            bounds[axis+3] = static_cast<std::int64_t>((std::max)(box.p1[axis],box.p2[axis])) + 1;
        }
        current.push_back(bounds);
    }
    if (current != previous) {
        volume = unionVolume(current);
        previous.swap(current);
    }
    return volume;
}

std::string toJson(const Area& area)
{
    tsukuyomi::Json j{{"name",area.name},{"selected",area.selected},{"originSet",area.originSet},
        {"origin",area.origin},{"boxes",tsukuyomi::Json::array()}};
    for (const auto& b : area.boxes) j["boxes"].push_back({{"name",b.name},{"has1",b.has1},{"has2",b.has2},{"p1",b.p1},{"p2",b.p2}});
    return j.dump(2);
}

bool fromJson(std::string_view text, Area& area)
{
    try {
        const auto j=tsukuyomi::Json::parse(text,nullptr,false);
        if (!j.is_object() || !j.at("boxes").is_array()) return false;
        Area next;
        next.name=j.at("name").get<std::string>();
        const auto& picked=j.at("selected");
        if (!picked.is_number_integer() || (picked.is_number_unsigned() && picked.get<std::uint64_t>()>INT32_MAX)) return false;
        const auto selected=picked.get<std::int64_t>();
        if (selected < -1 || selected>INT32_MAX) return false;
        next.selected=static_cast<int>(selected);
        next.originSet=j.at("originSet").get<bool>();
        const auto pos=[](const auto& value,std::int32_t out[3]) {
            if (!value.is_array() || value.size()!=3) return false;
            for (int a=0;a<3;++a) {
                if (!value[a].is_number_integer()) return false;
                if (value[a].is_number_unsigned() && value[a].template get<std::uint64_t>()>INT32_MAX) return false;
                const auto n=value[a].template get<std::int64_t>();
                if (n<INT32_MIN || n>INT32_MAX) return false;
                out[a]=static_cast<std::int32_t>(n);
            }
            return true;
        };
        if (!pos(j.at("origin"),next.origin)) return false;
        for (const auto& item : j.at("boxes")) {
            Box b;
            b.name=item.at("name").get<std::string>(); b.has1=item.at("has1").get<bool>(); b.has2=item.at("has2").get<bool>();
            if (!pos(item.at("p1"),b.p1) || !pos(item.at("p2"),b.p2)) return false;
            next.boxes.push_back(std::move(b));
        }
        if (next.selected < -1 || (next.selected>=0 && static_cast<std::size_t>(next.selected)>=next.boxes.size())) return false;
        area=std::move(next);
        return true;
    } catch (const tsukuyomi::Json::exception&) { return false; }
}
}
