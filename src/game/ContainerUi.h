#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tsukuyomi::containerui {

constexpr std::uint32_t buttonId(const char* name)
{
    std::uint32_t h = 0x811C9DC5u;
    for (; *name != 0; ++name) {
        h ^= static_cast<std::uint8_t>(*name);
        h *= 0x01000193u;
    }
    return h;
}

namespace button {
inline constexpr std::uint32_t kTakeAllPlaceAll = buttonId("button.container_take_all_place_all");
inline constexpr std::uint32_t kTakeHalfPlaceOne = buttonId("button.container_take_half_place_one");
inline constexpr std::uint32_t kAutoPlace = buttonId("button.container_auto_place");
inline constexpr std::uint32_t kDropOne = buttonId("button.drop_one");
inline constexpr std::uint32_t kDropAll = buttonId("button.drop_all");
inline constexpr std::uint32_t kCoalesce = buttonId("button.coalesce_stack");
inline constexpr std::uint32_t kHover = buttonId("button.shape_drawing");
inline constexpr std::uint32_t kCursorDropAll = buttonId("button.cursor_drop_all");
inline constexpr std::uint32_t kCursorDropOne = buttonId("button.cursor_drop_one");
inline constexpr std::uint32_t kOutputPrimary = buttonId("button.crafting_output_primary");
inline constexpr std::uint32_t kOutputSecondary = buttonId("button.crafting_output_secondary");
inline constexpr std::uint32_t kOutputTertiary = buttonId("button.crafting_output_tertiary");
}

inline constexpr int kStatePressed = 0;
inline constexpr int kStateHeld = 1;
inline constexpr int kStateReleased = 2;

enum class Click {
    Left,
    Right,
    Shift,
    DropOne,
    DropAll,
    Double,
};

class Listener {
public:
    virtual ~Listener() = default;

    virtual bool onSlotButton(std::uint32_t id, int state, const std::string& coll, int index) = 0;

    virtual void onScreenTick() = 0;

    virtual void onScreenLost() = 0;

    virtual void onScreenCreated(void* ctrl) { (void)ctrl; }
};

void setListener(Listener* listener);

using SlotInterceptor = bool (*)(std::uint32_t id, int state, const std::string& coll, int index);
void setSlotInterceptor(SlotInterceptor interceptor);

void setReadOnly(bool readOnly);

void addObserver(Listener* observer);
void removeObserver(Listener* observer);

void onScansReady();
bool available();

using SmHandleFn = int(__fastcall*)(void* sm, std::uint32_t id, int state, const void* coll,
                                    int index);
void setSmOriginal(SmHandleFn original);

bool onSmHandle(void* sm, std::uint32_t id, int state, const void* coll, int index, int& result);

using ScreenViewDispatchFn = std::uint64_t(__fastcall*)(void* view, void* events);
class ViewDispatchScope {
public:
    explicit ViewDispatchScope(void* view);
    ~ViewDispatchScope();
    ViewDispatchScope(const ViewDispatchScope&) = delete;
    ViewDispatchScope& operator=(const ViewDispatchScope&) = delete;
private:
    void* prev_;
};

std::uint32_t onScreenTickHook(void* ctrl);

void onScreenConstructed(void* ctrl);
void setCtorAddress(const void* ctor);

void setHudCtorAddress(const void* ctor);
using HudCreatedFn = void (*)(void* ctrl);
void onHudConstructed(void* ctrl);
void addHudObserver(HudCreatedFn fn);
bool hudBuiltInCurrentWorld();
void onHudResolving(void* ctrl);
void armHudCatchUp();
void setHudGetItemSite(const void* site, const void* getItem);
void* hudContainerManager(void* ctrl);

void onScreenDestroyed(void* ctrl);

bool hasScreen();
void* screenController();

class ForeignScreen {
public:
    explicit ForeignScreen(void* ctrl);
    ~ForeignScreen();
    ForeignScreen(const ForeignScreen&) = delete;
    ForeignScreen& operator=(const ForeignScreen&) = delete;
    bool ok() const { return ok_; }
private:
    bool active_ = false;
    bool ok_ = false;
};

int collectionSize(const std::string& coll);

const void* stackAt(const std::string& coll, int index);
const void* cursorStack();

bool isEmpty(const void* stack);
int countOf(const void* stack);
int maxStackOf(const void* stack);
bool sameItem(const void* a, const void* b);
std::string itemName(const void* stack);
int auxOf(const void* stack);
int netTagOf(const void* stack);
std::uintptr_t itemKey(const void* stack);

bool click(const std::string& coll, int index, Click kind);
bool dropCursor(bool all);

int creativeCategoryOf(const void* stack);

bool storageFill(const void* stack, int& current, int& capacity);
int isStorageItem(const void* stack);
bool nbtContents(const void* stack, int& usedSlots, int& totalItems, bool* absent = nullptr);
struct NbtItem {
    int slot = -1;
    std::string name;
    int count = 0;
    int aux = 0;
    bool enchanted = false;
    const void* elem = nullptr;
};
bool nbtItemsOfTag(const void* root, std::vector<NbtItem>& out);
const void* userDataOf(const void* stack);
bool tagHashOf(const void* stack, std::uint64_t& out);
std::string enchantKey(const void* stack);
bool enchantLevel(const void* stack, int id, int& level);
int nbtTagCount(const void* stack);
bool nbtInt(const void* stack, std::string_view key, std::int32_t& out);
bool beehiveContents(const void* stack, int& honey, int& bees);
bool itemsListBounds(const void* root, const void*& first, const void*& last);

inline constexpr int kGlintBit = 0x8000;

int maxStackOfItem(const void* item);

bool hovered(std::string& coll, int& index);

using BoolGetter = bool (*)(std::uintptr_t arg);
using IntGetter = int (*)(std::uintptr_t arg);
using TextGetter = void (*)(std::uintptr_t arg, char* out, std::size_t cap);
using ButtonHandler = void (*)(std::uintptr_t arg);

bool hoveredButton(ButtonHandler& fn, std::uintptr_t& arg);
using ProbeHandler = void (*)(std::uintptr_t arg, const void* bag);
bool onButtonProbed(void* ctrl, const char* buttonName, ProbeHandler fn, std::uintptr_t arg);

bool bindingsAvailable();
bool bindBool(void* ctrl, const char* name, BoolGetter fn, std::uintptr_t arg);
bool bindInt(void* ctrl, const char* name, IntGetter fn, std::uintptr_t arg);
bool bindText(void* ctrl, const char* name, TextGetter fn, std::uintptr_t arg);
using LongTextGetter = void (*)(std::uintptr_t arg, std::string& out);
bool bindLongText(void* ctrl, const char* name, LongTextGetter fn, std::uintptr_t arg);
using FloatGetter = float (*)(std::uintptr_t arg);
bool bindFloat(void* ctrl, const char* name, FloatGetter fn, std::uintptr_t arg);
inline constexpr int kPersistentSlots = 736;
bool floatBindingsAvailable();
volatile std::uint8_t* persistentBool(int slot);
volatile float* persistentFloat(int slot);
bool bindPersistentBool(void* ctrl, const char* name, int slot);
bool bindPersistentFloat(void* ctrl, const char* name, int slot);

inline constexpr int kPersistentTextSlots = 458;
inline constexpr int kPersistentTextBytes = 1024;
inline constexpr int kPersistentTextMax = kPersistentTextBytes - 17;
bool writePersistentText(int slot, const char* text, std::size_t length);
bool bindPersistentText(void* ctrl, const char* name, int slot);
void detachPersistentText();
bool onButtonPressed(void* ctrl, const char* buttonName, ButtonHandler fn, std::uintptr_t arg);
bool onButtonReleased(void* ctrl, const char* buttonName, ButtonHandler fn, std::uintptr_t arg);
void requestRefresh();

using CollIntGetter = int (*)(void* ctrl, const std::string& coll, int index, std::uintptr_t arg);
bool collectionBindingsAvailable();
bool bindCollectionInt(void* ctrl, const char* name, CollIntGetter fn, std::uintptr_t arg);
const void* screenStackOf(void* ctrl, const std::string& coll, int index);

inline constexpr int kPersistentCollSlots = 4;
bool bindPersistentCollectionInt(void* ctrl, const char* name, int slot, CollIntGetter fn, std::uintptr_t arg);
void detachPersistentCollectionInt();
bool locateHudCollectionResolver(const void* site, void*& resolver, void*& base);
bool hudForwardsToBase(std::uint32_t nameHash);
const void* hudStackOf(void* ctrl, const std::string& coll, int index);

int idAuxOfItem(const void* item, int aux);

}
