#pragma once
#include "game/MiniMapSaved.h"
#include "modules/Module.h"
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace tsukuyomi {
class TerrainCache final : public Module {
public:
    static TerrainCache& instance();
    ~TerrainCache() override;
    const wchar_t* name() const override { return L"TerrainCache"; }
    void onPlayerViewUpdate();
    void onScansReady() override;
    struct MapColumn { std::uint64_t world = 0; int dimension = 0, x = 0, z = 0, maxY = 0; minimap::SavedColumnCells cells; };
    bool mapReadable(int dimension) const;
    void requestMapColumn(int dimension, int x, int z, int maxY, std::shared_ptr<const std::vector<std::uint32_t>> skip);
    std::vector<MapColumn> takeMapColumns();
    std::size_t mapPending() const;
    enum class MapListStatus { Pending, Ready, Failed };
    bool requestMapList(int dimension);
    MapListStatus takeMapList(int dimension, std::vector<std::pair<int, int>>& out);
    void shutdown() override;
protected:
    void onEnabledChanged(bool enabled) override;
private:
    TerrainCache();
    struct State;
    std::unique_ptr<State> state_;
    static void tap(std::uint16_t id, const std::uint8_t* body, std::size_t size);
};
}
