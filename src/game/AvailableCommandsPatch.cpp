#include "game/AvailableCommandsPatch.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "bot/BotHooks.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Strings.h"
#include "game/BlockRegistry.h"
#include "modules/WorldEdit.h"
#include "game/ChatCommand.h"
#include "game/ChatCommandComplete.h"
#include "game/SettingsCommand.h"
#include "hooks/Detours.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "modules/DebugScreen.h"

namespace tsukuyomi::availablecommands {
namespace {

constexpr std::size_t kPacketSize = 0xf0;
constexpr std::size_t kValues = 0x30;
constexpr std::size_t kEnums = 0x60;
constexpr std::size_t kCommands = 0xa8;
constexpr std::size_t kSoftEnums = 0xc0;
constexpr std::size_t kStringSize = 0x20;
constexpr std::size_t kEnumSize = 0x38;
constexpr std::size_t kSoftEnumSize = 0x38;
constexpr std::size_t kCommandSize = 0x80;
constexpr std::size_t kOverloadSize = 0x20;
constexpr std::size_t kParamSize = 0x28;
constexpr std::uint32_t kEnumType = 0x300000;
constexpr std::uint32_t kSoftEnumType = 0x4100000;
constexpr std::uint16_t kNotCheatFlag = 0x80;
constexpr std::uint8_t kParamAutocompleteExpansion = 0x1;
static_assert(sizeof(std::string) == kStringSize);

struct RawVector { const std::byte* begin; const std::byte* end; const std::byte* capacity; };
static_assert(sizeof(RawVector) == 0x18);
std::atomic_bool g_missingLogged{false};
std::atomic_bool g_disablePatch{false};
std::atomic_bool g_flagsLogged{false};
std::atomic_bool g_registrySourceLogged{false};
std::atomic_bool g_packetSourceLogged{false};
std::atomic_bool g_lateLogged{false};
std::atomic_bool g_serverTkLogged{false};
std::atomic_bool g_remoteLogged{false};
void* g_remoteRegistry = nullptr;
std::uint64_t g_remoteWorld = 0;
std::array<std::atomic_bool, 10> g_typeMissingLogged{};
std::array<std::atomic_bool, 10> g_typeFoundLogged{};
std::array<std::atomic_bool, 2> g_booleanLogged{};
struct ClientRegistry {
    std::uint64_t world = 0;
    void* patched = nullptr;
    void* tried = nullptr;
    bool serverTk = false;
};
std::mutex g_clientMutex;
ClientRegistry g_client;
thread_local bool t_sawServerTk = false;

template<class T> T readAt(const std::byte* base, std::size_t offset)
{
    T result;
    std::memcpy(&result, base + offset, sizeof(result));
    return result;
}

template<class T> void writeAt(std::byte* base, std::size_t offset, const T& value)
{
    std::memcpy(base + offset, &value, sizeof(value));
}

bool getVector(const std::byte* base, std::size_t offset, std::size_t stride,
               RawVector& out, std::size_t& count)
{
    out = readAt<RawVector>(base, offset);
    const auto begin = reinterpret_cast<std::uintptr_t>(out.begin);
    const auto end = reinterpret_cast<std::uintptr_t>(out.end);
    const auto capacity = reinterpret_cast<std::uintptr_t>(out.capacity);
    if (begin == 0 && end == 0 && capacity == 0) { count = 0; return true; }
    if (begin == 0 || end < begin || capacity < end || (end - begin) % stride != 0) return false;
    count = (end - begin) / stride;
    return count <= (std::numeric_limits<std::size_t>::max)() / stride
        && (count == 0 || memory::isReadable(out.begin, count * stride));
}

bool getString(const std::byte* data, std::string& out)
{
    if (!memory::isReadable(data, kStringSize)) return false;
    const auto length = readAt<std::size_t>(data, 0x10);
    const auto capacity = readAt<std::size_t>(data, 0x18);
    if (length > capacity || length == (std::numeric_limits<std::size_t>::max)()) return false;
    const char* chars = capacity >= 16 ? readAt<const char*>(data, 0) : reinterpret_cast<const char*>(data);
    if (!memory::isReadable(chars, length + 1)) return false;
    out.assign(chars, length);
    return true;
}

struct OwnedBytes {
    std::vector<std::unique_ptr<std::byte[]>> blocks;
    std::byte* make(std::size_t size)
    {
        auto block = std::make_unique<std::byte[]>(size == 0 ? 1 : size);
        auto* result = block.get();
        std::memset(result, 0, size);
        blocks.push_back(std::move(block));
        return result;
    }
};

void putString(OwnedBytes& owned, std::byte* at, const std::string& value)
{
    const std::size_t length = value.size();
    const std::size_t capacity = length < 16 ? 15 : length;
    if (length < 16) std::memcpy(at, value.c_str(), length + 1);
    else {
        auto* chars = owned.make(length + 1);
        std::memcpy(chars, value.c_str(), length + 1);
        writeAt(at, 0, chars);
    }
    writeAt(at, 0x10, length);
    writeAt(at, 0x18, capacity);
}

void putVector(std::byte* at, const std::byte* begin, std::size_t size)
{
    const RawVector vec{begin, begin == nullptr ? nullptr : begin + size,
                        begin == nullptr ? nullptr : begin + size};
    std::memcpy(at, &vec, sizeof(vec));
}

std::byte* appendVector(OwnedBytes& owned, std::byte* packet, std::size_t offset,
                        const RawVector& source, std::size_t count, std::size_t added,
                        std::size_t stride)
{
    if (added > ((std::numeric_limits<std::size_t>::max)() / stride) - count)
        throw std::bad_alloc();
    const std::size_t size = (count + added) * stride;
    auto* result = owned.make(size);
    if (count != 0) std::memcpy(result, source.begin, count * stride);
    putVector(packet + offset, result, size);
    return result + count * stride;
}

bool itemNames(const RawVector& values, std::size_t valueCount,
               const std::byte* enumData, std::vector<std::string>& out)
{
    RawVector refs{};
    std::size_t count = 0;
    if (!getVector(enumData, 0x20, sizeof(std::uint32_t), refs, count)) return false;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto index = readAt<std::uint32_t>(refs.begin, i * sizeof(std::uint32_t));
        if (index >= valueCount) return false;
        std::string name;
        if (!getString(values.begin + index * kStringSize, name)) return false;
        out.push_back(std::move(name));
    }
    return true;
}

bool registeredParamType(Target target, std::uint32_t& type)
{
    const auto* site = Scanner::instance().address(target);
    if (site == nullptr || !memory::isReadable(site, 25)) return false;
    const auto* parser = memory::ripTarget(site, 3);
    const auto* registration = static_cast<const std::byte*>(memory::ripTarget(site + 7, 3));
    std::int32_t typeDisp = 0;
    if (!memory::copyGuarded(site + 16, &typeDisp, sizeof(typeDisp))) return false;
    const auto* typeField = site + 24 + typeDisp;
    const void* registeredParser = nullptr;
    std::uint32_t initializedType = 0;
    if (registration == nullptr || typeField != registration + 8 || !memory::inGameModule(parser)
        || !memory::copyGuarded(registration, &registeredParser, sizeof(registeredParser)) || registeredParser != parser
        || !memory::copyGuarded(site + 20, &initializedType, sizeof(initializedType))
        || !memory::copyGuarded(typeField, &type, sizeof(type)) || type != initializedType) return false;
    return (type & 0xfff00000u) == 0x100000u && (type & 0xfffffu) != 0;
}

bool makePacket(const void* source, OwnedBytes& owned, std::byte* packet, bool remote = false)
{
    if (source == nullptr || !memory::isReadable(source, kPacketSize)) return false;
    std::memcpy(packet, source, kPacketSize);
    RawVector values{}, enums{}, commands{}, softEnums{};
    std::size_t valueCount = 0, enumCount = 0, commandCount = 0, softEnumCount = 0;
    if (!getVector(packet, kValues, kStringSize, values, valueCount)
        || !getVector(packet, kEnums, kEnumSize, enums, enumCount)
        || !getVector(packet, kCommands, kCommandSize, commands, commandCount)
        || !getVector(packet, kSoftEnums, kSoftEnumSize, softEnums, softEnumCount)
        || enumCount > UINT32_MAX - 5 || softEnumCount > 0xfffff) return false;

    std::optional<std::uint32_t> itemIndex, booleanIndex, blockIndex;
    for (std::size_t i = 0; i < enumCount && !remote && !(itemIndex && booleanIndex && blockIndex); ++i) {
        std::string name;
        if (!getString(enums.begin + i * kEnumSize, name)) return false;
        if (name == "Item") { itemIndex = static_cast<std::uint32_t>(i); continue; }
        if (name == "Block") { blockIndex = static_cast<std::uint32_t>(i); continue; }
        if (name == "Boolean") { booleanIndex = static_cast<std::uint32_t>(i); continue; }
    }

    std::vector<std::string> foundItems;
    std::vector<std::string> itemValues;
    if (remote) {
    } else if (itemIndex) {
        std::vector<std::string> packetItems;
        if (itemNames(values, valueCount, enums.begin + *itemIndex * kEnumSize, packetItems))
            foundItems = chatcommand::normalizeItemCandidates(packetItems);
        if (!g_packetSourceLogged.exchange(true))
            log().info(L"ChatCommand: item completion uses the Item enum of the packet ({} names)", foundItems.size());
    } else {
        foundItems = chatcommand::normalizeItemCandidates(blocks::registeredItemNames());
        if (foundItems.size() >= 100) {
            if (!g_registrySourceLogged.exchange(true))
                log().info(L"ChatCommand: item completion from ItemRegistry ({} names)", foundItems.size());
        } else {
            if (!g_missingLogged.exchange(true)) {
                log().error(L"ChatCommand: the item registry gave {} names, so item suggestions are off",
                            foundItems.size());
                chatcommand::postNotice(modtext::Text{"tsukuyomi.chat.availableCommands.itemSuggestionsForTkOff",
                    "Item suggestions for /tk are off: the item registry could not be read (see Tsukuyomi.log)"});
            }
            foundItems.clear();
        }
        itemValues = chatcommand::itemEnumValues(foundItems);
    }
    if (!remote && !g_booleanLogged[booleanIndex ? 0 : 1].exchange(true))
        log().info(L"ChatCommand: toggles use {} Boolean enum", booleanIndex ? L"the packet's" : L"an added");
    chatcommand::TkCommandSpec spec;
    if (remote) {
        spec = chatcommand::buildRemoteTkCommandSpec(static_cast<std::uint32_t>(enumCount));
        auto* newSoftEnums = appendVector(owned, packet, kSoftEnums, softEnums, softEnumCount, spec.enums.size(), kSoftEnumSize);
        for (std::size_t i = 0; i < spec.enums.size(); ++i) {
            const auto& definition = spec.enums[i];
            auto* entry = newSoftEnums + i * kSoftEnumSize;
            putString(owned, entry, definition.name);
            auto* strings = owned.make(definition.values.size() * kStringSize);
            for (std::size_t j = 0; j < definition.values.size(); ++j) putString(owned, strings + j * kStringSize, definition.values[j]);
            putVector(entry + 0x20, strings, definition.values.size() * kStringSize);
        }
        return true;
    } else {
        spec = chatcommand::buildTkCommandSpec(static_cast<std::uint32_t>(enumCount), itemIndex,
                                               itemValues, settingscommand::completion(), booleanIndex);
        bot::addTkCompletion(spec, static_cast<std::uint32_t>(enumCount));
        worldedit::addTkCompletion(spec, static_cast<std::uint32_t>(enumCount), blockIndex);
    }
    using chatcommand::ParamType;
    std::array<std::uint32_t, 10> paramTypes{};
    static_assert(std::tuple_size_v<decltype(paramTypes)> == std::tuple_size_v<decltype(g_typeFoundLogged)>);
    struct TypeSite { ParamType type; Target target; const char* label; };
    const TypeSite sites[] = {
        {ParamType::Json, Target::JsonCommandParamSite, "json"},
        {ParamType::Int, Target::IntCommandParamSite, "int"},
        {ParamType::Float, Target::FloatCommandParamSite, "float"},
        {ParamType::Player, Target::PlayerCommandParamSite, "player"},
        {ParamType::Position, Target::PositionCommandParamSite, "position"},
        {ParamType::BlockPosition, Target::BlockPositionCommandParamSite, "block position"},
        {ParamType::BlockStates, Target::BlockStatesCommandParamSite, "block states"},
        {ParamType::String, Target::StringCommandParamSite, "string"}
    };
    for (const auto& site : sites) {
        const auto at = static_cast<std::size_t>(site.type);
        if (registeredParamType(site.target, paramTypes[at])) {
            if (!g_typeFoundLogged[at].exchange(true))
                log().info(L"ChatCommand: the {} parameter type is {:#x} (from the game's type registration)",
                           toUtf16(site.label), paramTypes[at]);
        } else {
            std::erase_if(spec.overloads, [&](const auto& overload) {
                return std::any_of(overload.begin(), overload.end(), [&](const auto& param) { return param.type == site.type; });
            });
            if (!g_typeMissingLogged[at].exchange(true)) {
                log().error(L"ChatCommand: the {} parameter type could not be read; its /tk forms are not registered", toUtf16(site.label));
                chatcommand::postNotice(modtext::Text{"tsukuyomi.chat.availableCommands.formsTkUnavailableParameterType",
                    "The %s forms of /tk are unavailable: the parameter type could not be read (see Tsukuyomi.log)", {std::string(site.label)}});
            }
        }
    }
    std::size_t addedValues = 0;
    for (const auto& one : spec.enums) {
        if (one.values.size() > UINT32_MAX - addedValues) return false;
        addedValues += one.values.size();
    }
    if (valueCount > UINT32_MAX - addedValues) return false;
    auto* newValues = appendVector(owned, packet, kValues, values, valueCount, addedValues, kStringSize);
    auto* newEnums = appendVector(owned, packet, kEnums, enums, enumCount, spec.enums.size(), kEnumSize);
    std::uint32_t nextValue = static_cast<std::uint32_t>(valueCount);
    for (std::size_t i = 0; i < spec.enums.size(); ++i) {
        const auto& definition = spec.enums[i];
        auto* entry = newEnums + i * kEnumSize;
        putString(owned, entry, definition.name);
        auto* indices = owned.make(definition.values.size() * sizeof(std::uint32_t));
        for (std::size_t j = 0; j < definition.values.size(); ++j) {
            writeAt(indices, j * sizeof(std::uint32_t), nextValue++);
            putString(owned, newValues, definition.values[j]);
            newValues += kStringSize;
        }
        putVector(entry + 0x20, indices, definition.values.size() * sizeof(std::uint32_t));
    }

    if (!spec.softEnums.empty()) {
        auto* newSoftEnums = appendVector(owned, packet, kSoftEnums, softEnums, softEnumCount, spec.softEnums.size(), kSoftEnumSize);
        for (std::size_t i = 0; i < spec.softEnums.size(); ++i) {
            const auto& definition = spec.softEnums[i];
            auto* entry = newSoftEnums + i * kSoftEnumSize;
            putString(owned, entry, definition.name);
            auto* strings = owned.make(definition.values.size() * kStringSize);
            for (std::size_t j = 0; j < definition.values.size(); ++j) putString(owned, strings + j * kStringSize, definition.values[j]);
            putVector(entry + 0x20, strings, definition.values.size() * kStringSize);
        }
    }

    if (!g_flagsLogged.exchange(true))
        log().info(L"ChatCommand: tk is added as a non-cheat command (flags {:#x})", kNotCheatFlag);

    std::size_t kept = 0;
    std::vector<bool> keep(commandCount, true);
    for (std::size_t i = 0; i < commandCount; ++i) {
        std::string name;
        if (!getString(commands.begin + i * kCommandSize, name)) return false;
        if (name == "tk") {
            keep[i] = false;
            t_sawServerTk = true;
            if (!g_serverTkLogged.exchange(true))
                log().info(L"ChatCommand: the command list already had the world's tk for other players; using the local tk instead");
        } else {
            ++kept;
        }
    }
    auto* commandBlock = owned.make((kept + 1) * kCommandSize);
    std::size_t at = 0;
    for (std::size_t i = 0; i < commandCount; ++i) {
        if (!keep[i]) continue;
        std::memcpy(commandBlock + at * kCommandSize, commands.begin + i * kCommandSize, kCommandSize);
        ++at;
    }
    putVector(packet + kCommands, commandBlock, (kept + 1) * kCommandSize);
    auto* command = commandBlock + kept * kCommandSize;
    putString(owned, command, "tk");
    putString(owned, command + 0x20, "Tsukuyomi");
    writeAt<std::uint16_t>(command, 0x40, kNotCheatFlag);
    writeAt<std::uint8_t>(command, 0x42, 0);
    writeAt<std::int32_t>(command, 0x78, -1);
    auto* overloads = owned.make(spec.overloads.size() * kOverloadSize);
    putVector(command + 0x48, overloads, spec.overloads.size() * kOverloadSize);
    for (std::size_t i = 0; i < spec.overloads.size(); ++i) {
        const auto& definition = spec.overloads[i];
        auto* params = owned.make(definition.size() * kParamSize);
        putVector(overloads + i * kOverloadSize, params, definition.size() * kParamSize);
        for (std::size_t j = 0; j < definition.size(); ++j) {
            auto* param = params + j * kParamSize;
            putString(owned, param, definition[j].name);
            const bool isEnum = definition[j].type == ParamType::Enum;
            const bool isSoft = definition[j].type == ParamType::SoftEnum;
            writeAt<std::uint32_t>(param, 0x20, isEnum ? kEnumType | definition[j].enumIndex
                                              : isSoft ? kSoftEnumType | static_cast<std::uint32_t>(softEnumCount + definition[j].enumIndex)
                                                       : paramTypes[static_cast<std::size_t>(definition[j].type)]);
            writeAt<std::uint8_t>(param, 0x24, definition[j].optional ? 1 : 0);
            writeAt<std::uint8_t>(param, 0x25, isEnum || isSoft ? kParamAutocompleteExpansion : 0);
        }
    }
    return true;
}

int faultFilter(unsigned long code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

bool callOriginal(LoadPacketFn original, void* registry, const void* packet)
{
    __try { original(registry, packet); return true; }
    __except (faultFilter(GetExceptionCode())) { return false; }
}

}

void loadWithTk(LoadPacketFn original, void* registry, const void* packet)
{
    if (original == nullptr) return;
    const auto world = DebugScreen::worldEntry();
    {
        const std::lock_guard lock(g_clientMutex);
        g_client = {world};
    }
    if (g_disablePatch.load()) { callOriginal(original, registry, packet); return; }
    alignas(16) std::array<std::byte, 0x100> copy{};
    OwnedBytes owned;
    bool ready = false;
    t_sawServerTk = false;
    try { ready = makePacket(packet, owned, copy.data()); }
    catch (const std::exception&) { ready = false; }
    if (!ready) {
        notice::failOnce("ChatCommand.completionCopy", L"ChatCommand: completion packet could not be copied; /tk is not added to the command list",
                         "/tk completion is unavailable");
        callOriginal(original, registry, packet);
        return;
    }
    if (!callOriginal(original, registry, copy.data())) {
        g_disablePatch.store(true);
        notice::failOnce("ChatCommand.completionFault", L"ChatCommand: augmented command packet faulted; /tk completion is turned off",
                         "/tk completion is unavailable");
        callOriginal(original, registry, packet);
        return;
    }
    const std::lock_guard lock(g_clientMutex);
    if (world == DebugScreen::worldEntry())
        g_client = {world, registry, nullptr, t_sawServerTk};
}

namespace {
using ParamBuildFn = void(__fastcall*)(void* context, const void* begin, const void* end, bool optional);
using RegisterCommandFn = void(__fastcall*)(void* registry, const std::string* name, const char* description,
                                            std::uint8_t permission, std::uint16_t flags, std::uint16_t flags2);
using RegisterOverloadFn = void(__fastcall*)(void* registry, const char* name, std::uint64_t version, const void* factory,
                                             void* params);
constexpr std::size_t kParamDefSize = 0x50;
constexpr std::size_t kLambdaSize = 0xa0;
constexpr std::size_t kLambdaDefinition = 0x18;
constexpr std::size_t kFunctionSize = 0x40;
constexpr std::size_t kFunctionImpl = 0x38;
constexpr std::size_t kSsoCapacity = 15;
constexpr std::uint64_t kAnyVersion = 0x7fffffff00000001ull;
constexpr std::uint8_t kRemotePermission = 0;
constexpr std::int32_t kScriptFloat = 2;
constexpr std::int32_t kScriptPlayer = 5;
constexpr std::int32_t kScriptEnum = 10;

struct RemoteParts {
    ParamBuildFn build = nullptr;
    RegisterCommandFn registerCommand = nullptr;
    RegisterOverloadFn registerOverload = nullptr;
    const void* lambdaVtable = nullptr;
};

void* g_enumNames[3] = {};

bool resolveRemoteParts(RemoteParts& out)
{
    auto& scanner = Scanner::instance();
    void* const build = scanner.address(Target::ScriptParamBuild);
    void* const registerCommand = scanner.address(Target::RegistryRegisterCommand);
    void* const registerOverload = scanner.address(Target::RegistryRegisterOverload);
    const auto* const site = scanner.address(Target::ScriptCommandFactorySite);
    if (!memory::inGameModule(build) || !memory::inGameModule(registerCommand) || !memory::inGameModule(registerOverload)
        || site == nullptr) {
        return false;
    }
    const void* const vtable = memory::ripTarget(site, 3);
    const void* slots[5]{};
    if (!memory::copyGuarded(vtable, slots, sizeof(slots)) || !memory::inGameModule(slots[0])
        || !memory::inGameModule(slots[2]) || !memory::inGameModule(slots[3]) || !memory::inGameModule(slots[4])) {
        return false;
    }
    out = {reinterpret_cast<ParamBuildFn>(build), reinterpret_cast<RegisterCommandFn>(registerCommand),
           reinterpret_cast<RegisterOverloadFn>(registerOverload), vtable};
    return true;
}

bool putShortString(std::byte* at, std::string_view text)
{
    if (text.size() > kSsoCapacity) return false;
    std::memcpy(at, text.data(), text.size());
    at[text.size()] = std::byte{0};
    const std::size_t size = text.size();
    std::memcpy(at + 0x10, &size, sizeof(size));
    std::memcpy(at + 0x18, &kSsoCapacity, sizeof(kSsoCapacity));
    return true;
}

bool callRegisterCommand(RegisterCommandFn fn, void* registry, const std::string* name, const char* description)
{
    __try { fn(registry, name, description, kRemotePermission, kNotCheatFlag, 0); return true; }
    __except (faultFilter(GetExceptionCode())) { return false; }
}

bool callBuildAndRegister(const RemoteParts& parts, void* registry, const std::byte* mandatory, std::size_t mandatoryCount,
                          const std::byte* optional, std::size_t optionalCount)
{
    std::byte* lambda = nullptr;
    std::byte* mandatoryCopy = nullptr;
    std::byte* optionalCopy = nullptr;
    bool transferred = false;
    __try {
        void* params[3] = {};
        std::int16_t index = 0;
        void* context[3] = {params, &index, g_enumNames};
        if (!mandatoryCount) return false;
        lambda = static_cast<std::byte*>(hooks::callGameAllocate(kLambdaSize));
        mandatoryCopy = static_cast<std::byte*>(hooks::callGameAllocate(mandatoryCount * kParamDefSize));
        optionalCopy = optionalCount == 0 ? nullptr
            : static_cast<std::byte*>(hooks::callGameAllocate(optionalCount * kParamDefSize));
        if (!lambda || !mandatoryCopy || (optionalCount && !optionalCopy)) __leave;
        std::memset(lambda, 0, kLambdaSize);
        std::memcpy(mandatoryCopy, mandatory, mandatoryCount * kParamDefSize);
        if (optionalCopy != nullptr) std::memcpy(optionalCopy, optional, optionalCount * kParamDefSize);
        std::memcpy(lambda, &parts.lambdaVtable, sizeof(parts.lambdaVtable));
        std::byte* const definition = lambda + kLambdaDefinition;
        std::memcpy(definition + 0x18, &kSsoCapacity, sizeof(kSsoCapacity));
        std::memcpy(definition + 0x20 + 0x18, &kSsoCapacity, sizeof(kSsoCapacity));
        const std::byte* const mandatoryRange[3] = {mandatoryCopy, mandatoryCopy + mandatoryCount * kParamDefSize,
                                                    mandatoryCopy + mandatoryCount * kParamDefSize};
        std::memcpy(definition + 0x48, mandatoryRange, sizeof(mandatoryRange));
        definition[0x60] = std::byte{1};
        if (optionalCopy != nullptr) {
            const std::byte* const optionalRange[3] = {optionalCopy, optionalCopy + optionalCount * kParamDefSize,
                                                       optionalCopy + optionalCount * kParamDefSize};
            std::memcpy(definition + 0x68, optionalRange, sizeof(optionalRange));
            definition[0x80] = std::byte{1};
        }
        alignas(16) std::byte function[kFunctionSize] = {};
        void* const impl = lambda;
        std::memcpy(function + kFunctionImpl, &impl, sizeof(impl));
        parts.build(context, mandatory, mandatory + mandatoryCount * kParamDefSize, false);
        parts.build(context, optional, optional + optionalCount * kParamDefSize, true);
        transferred = true;
        parts.registerOverload(registry, "tk", kAnyVersion, function, params);
        return true;
    } __except (faultFilter(GetExceptionCode())) {}
    if (!transferred) {
        if (optionalCopy) hooks::callGameFree(optionalCopy);
        if (mandatoryCopy) hooks::callGameFree(mandatoryCopy);
        if (lambda) hooks::callGameFree(lambda);
    }
    return false;
}

bool registerRemoteOverload(const RemoteParts& parts, void* registry, const chatcommand::TkCommandSpec& spec,
                            const std::vector<chatcommand::CompletionParam>& overload)
{
    std::vector<std::byte> mandatory;
    std::vector<std::byte> optional;
    for (const auto& param : overload) {
        std::array<std::byte, kParamDefSize> definition{};
        std::int32_t type = 0;
        switch (param.type) {
        case chatcommand::ParamType::Enum:
            if (param.enumIndex >= spec.enums.size() || !putShortString(definition.data() + 0x28, spec.enums[param.enumIndex].name))
                return false;
            definition[0x48] = std::byte{1};
            type = kScriptEnum;
            break;
        case chatcommand::ParamType::Player: type = kScriptPlayer; break;
        case chatcommand::ParamType::Float: type = kScriptFloat; break;
        default: return false;
        }
        if (!putShortString(definition.data(), param.name)) return false;
        std::memcpy(definition.data() + 0x20, &type, sizeof(type));
        auto& list = param.optional ? optional : mandatory;
        list.insert(list.end(), definition.begin(), definition.end());
    }
    return callBuildAndRegister(parts, registry, mandatory.data(), mandatory.size() / kParamDefSize,
                                optional.data(), optional.size() / kParamDefSize);
}
}

void addRemoteTk(LoadPacketFn original, void* registry, std::uint64_t world)
{
    if (original == nullptr || registry == nullptr || g_disablePatch.load() || registry == clientRegistry()) return;
    if (g_remoteRegistry == registry && g_remoteWorld == world) return;
    g_remoteRegistry = registry;
    g_remoteWorld = world;
    RemoteParts parts;
    if (!resolveRemoteParts(parts)) {
        if (!g_remoteLogged.exchange(true))
            log().warn(L"ChatCommand: the script custom command functions were not found; /tk is not suggested to other players");
        return;
    }
    alignas(16) std::array<std::byte, 0x100> empty{};
    alignas(16) std::array<std::byte, 0x100> copy{};
    OwnedBytes owned;
    bool ready = false;
    try { ready = makePacket(empty.data(), owned, copy.data(), true); }
    catch (const std::exception&) { ready = false; }
    if (!ready) {
        notice::failOnce("ChatCommand.remoteBuild", L"ChatCommand: the tk for other players could not be built", "/tk for other players is unavailable");
        return;
    }
    if (!callOriginal(original, registry, copy.data())) {
        g_disablePatch.store(true);
        notice::failOnce("ChatCommand.remoteFault", L"ChatCommand: adding tk for other players faulted; tk is off until the next injection", "/tk for other players is unavailable");
        return;
    }
    const std::string name = "tk";
    if (!callRegisterCommand(parts.registerCommand, registry, &name, "Tsukuyomi")) {
        notice::failOnce("ChatCommand.remoteRegister", L"ChatCommand: registering tk for other players faulted", "/tk for other players is unavailable");
        return;
    }
    const auto spec = chatcommand::buildRemoteTkCommandSpec(0);
    int registered = 0;
    for (const auto& overload : spec.overloads) {
        if (registerRemoteOverload(parts, registry, spec, overload)) ++registered;
    }
    if (registered != static_cast<int>(spec.overloads.size())) {
        notice::failOnce("ChatCommand.remoteForms", std::format(L"ChatCommand: registered {} of {} forms of tk for other players", registered, spec.overloads.size()),
                         "Some /tk forms for other players are unavailable");
    } else if (!g_remoteLogged.exchange(true)) {
        log().info(L"ChatCommand: added /tk noclip and /tk flyspeed to the world's command list like a script custom command "
                   L"({} forms; operators see them)", registered);
    }
}

void* clientRegistry()
{
    const std::lock_guard lock(g_clientMutex);
    return !g_disablePatch.load() && g_client.world == DebugScreen::worldEntry() ? g_client.patched : nullptr;
}

bool serverOffersTk()
{
    const std::lock_guard lock(g_clientMutex);
    return !g_disablePatch.load() && g_client.patched != nullptr && g_client.serverTk
        && g_client.world == DebugScreen::worldEntry();
}

void ensureTk(LoadPacketFn original, void* registry)
{
    if (original == nullptr || registry == nullptr || g_disablePatch.load()) return;
    const auto world = DebugScreen::worldEntry();
    {
        const std::lock_guard lock(g_clientMutex);
        if (g_client.world != world) g_client = {world};
        if (g_client.patched == registry || g_client.tried == registry) return;
        g_client.tried = registry;
    }
    alignas(16) std::array<std::byte, 0x100> empty{};
    alignas(16) std::array<std::byte, 0x100> copy{};
    OwnedBytes owned;
    bool ready = false;
    try { ready = makePacket(empty.data(), owned, copy.data()); }
    catch (const std::exception&) { ready = false; }
    if (!ready) {
        notice::failOnce("ChatCommand.lateBuild", L"ChatCommand: the late tk packet could not be built", "/tk completion is unavailable");
        return;
    }
    if (!callOriginal(original, registry, copy.data())) {
        g_disablePatch.store(true);
        notice::failOnce("ChatCommand.lateFault", L"ChatCommand: the late tk packet faulted; tk is off until the next injection", "/tk completion is unavailable");
        return;
    }
    {
        const std::lock_guard lock(g_clientMutex);
        if (world == DebugScreen::worldEntry()) g_client = {world, registry, registry, false};
    }
    if (!g_lateLogged.exchange(true))
        log().info(L"ChatCommand: the command list had been read before the hook was ready; added tk to it now");
}

}
