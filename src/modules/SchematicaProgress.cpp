#include "modules/Schematica.h"
#include "game/ModTextDisplay.h"

#include "core/Logger.h"
#include "game/ContainerUi.h"
#include "game/SchematicProgressLayout.h"
#include "game/SchematicWorld.h"
#include "game/UiProbe.h"

#include <algorithm>
#include <cmath>

namespace tsukuyomi {
namespace {
namespace cui = containerui;
namespace sp = schemprogress;

void writeBool(int slot, bool value)
{
    if (volatile std::uint8_t* const p = cui::persistentBool(slot)) *p = value ? 1 : 0;
}

void writeFloat(int slot, float value)
{
    if (volatile float* const p = cui::persistentFloat(slot)) *p = value;
}

void writeText(int slot, std::string& last, const std::string& text)
{
    if (text == last) return;
    if (cui::writePersistentText(slot, text.data(), text.size())) last = text;
}
}

void Schematica::prepareProgressHud()
{
    if (!cui::bindingsAvailable() || !cui::floatBindingsAvailable() || cui::persistentBool(sp::kLayerBoolSlot) == nullptr
        || cui::persistentFloat(sp::kLayerRatioSlot) == nullptr) {
        log().warn(L"Schematica: progress bars unavailable (HUD bindings not found)");
        return;
    }
    hideProgressHud();
    uiprobe::registerDefExtension("hud", "hud_content", "", sp::layoutJson());
    cui::addHudObserver(&Schematica::onProgressHudCreated);
    m_progressHudReady.store(true);
}

void Schematica::onProgressHudCreated(void* ctrl)
{
    int ok = 0;
    ok += cui::bindPersistentBool(ctrl, sp::kBindShown, sp::kShownBoolSlot) ? 1 : 0;
    ok += cui::bindPersistentBool(ctrl, sp::kBindLayerShown, sp::kLayerBoolSlot) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, sp::kBindTotalRatio, sp::kTotalRatioSlot) ? 1 : 0;
    ok += cui::bindPersistentFloat(ctrl, sp::kBindLayerRatio, sp::kLayerRatioSlot) ? 1 : 0;
    ok += cui::bindPersistentText(ctrl, sp::kBindTotalText, sp::kTotalTextSlot) ? 1 : 0;
    ok += cui::bindPersistentText(ctrl, sp::kBindLayerText, sp::kLayerTextSlot) ? 1 : 0;
    if (ok != 6) {
        static bool told = false;
        if (!told) { told = true; log().warn(L"Schematica: only {} of 6 progress bar HUD bindings were registered", ok); }
    }
}

void Schematica::hideProgressHud()
{
    writeBool(sp::kShownBoolSlot, false);
    writeBool(sp::kLayerBoolSlot, false);
}

void Schematica::updateProgressHud()
{
    if (!m_progressHudReady.load()) return;
    const auto progress = schematicworld::progress();
    const bool shown = enabled() && m_progressBars.load() && m_inWorld.load() && progress.active && progress.sections != 0;
    if (!shown) { hideProgressHud(); return; }
    const bool counting = progress.surveyed < progress.sections;
    writeText(sp::kTotalTextSlot, m_progressTotalText, sp::totalTitle(progress.placed, progress.total, counting, &modtext::display));
    const float totalClip = sp::clipOf(progress.placed, progress.total);
    if (totalClip != m_progressTotalClip) { writeFloat(sp::kTotalRatioSlot, totalClip); m_progressTotalClip = totalClip; }

    bool on = false;
    int axis = 1, offsetLo = 0, offsetHi = 0, worldLo = 0, worldHi = 0;
    layerRangeOffsets(on, axis, offsetLo, offsetHi);
    bool worldOn = false;
    int worldAxis = 1;
    layerRange(worldOn, worldAxis, worldLo, worldHi);
    const bool sameLayer = progress.layerOn == on && progress.axis == axis && progress.lo == worldLo && progress.hi == worldHi;
    if (on) {
        const std::uint64_t placed = sameLayer ? progress.layerPlaced : 0, total = sameLayer ? progress.layerTotal : 0;
        writeText(sp::kLayerTextSlot, m_progressLayerText,
                  sp::layerTitle(layerMode(), axis, offsetLo, offsetHi, worldLo, worldHi, placed, total, counting || !sameLayer, &modtext::display));
        const float layerClip = sp::clipOf(placed, total);
        if (layerClip != m_progressLayerClip) { writeFloat(sp::kLayerRatioSlot, layerClip); m_progressLayerClip = layerClip; }
    }
    writeBool(sp::kLayerBoolSlot, on);
    writeBool(sp::kShownBoolSlot, true);
}

}
