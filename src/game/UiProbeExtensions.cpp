#include "game/UiProbeInternal.h"

namespace tsukuyomi::uiprobe {

namespace {

struct ArenaSize {
    std::size_t nodes = 0;
    std::size_t words = 0;
    std::size_t records = 0;
    std::size_t text = 0;
};

constexpr ArenaSize kFirstArenaSize{65536, 262144, 65536, 262144};

constexpr std::size_t kKeptBuilds = 4;

constexpr int kRunawayBuilds = 16;

constexpr std::uint64_t kRunawayWindowMs = 60'000;

struct BuildMemory {
    void* block = nullptr;
    std::optional<uitree::Arena> arena;
    BuildMemory() = default;
    BuildMemory(const BuildMemory&) = delete;
    BuildMemory& operator=(const BuildMemory&) = delete;
    ~BuildMemory()
    {
        if (block != nullptr) {
            VirtualFree(block, 0, MEM_RELEASE);
        }
    }
};

std::unique_ptr<BuildMemory> allocateBuildMemory(const ArenaSize& size)
{
    const std::size_t nodeBytes = size.nodes * sizeof(uitree::TreeNode);
    const std::size_t wordBytes = size.words * sizeof(std::uintptr_t);
    const std::size_t recordBytes = size.records * uitree::kRecordBytes;
    auto memory = std::make_unique<BuildMemory>();
    memory->block = VirtualAlloc(nullptr, nodeBytes + wordBytes + recordBytes + size.text,
                                 MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (memory->block == nullptr) {
        return nullptr;
    }
    auto* const base = static_cast<unsigned char*>(memory->block);
    memory->arena.emplace(reinterpret_cast<uitree::TreeNode*>(base), size.nodes,
                          reinterpret_cast<std::uintptr_t*>(base + nodeBytes), size.words,
                          base + nodeBytes + wordBytes, size.records,
                          reinterpret_cast<char*>(base + nodeBytes + wordBytes + recordBytes), size.text);
    return memory;
}

struct ExtBuild {
    const void* vanilla = nullptr;
    std::uintptr_t vanillaHead = 0;
    std::uint64_t revision = 0;
    void* built = nullptr;
    std::unique_ptr<BuildMemory> memory;
};

struct DefExtension {
    std::string space;
    std::string name;
    tsukuyomi::Json front;
    tsukuyomi::Json back;
    std::vector<std::pair<std::string, tsukuyomi::Json>> appends;
    std::vector<std::string> replaceKeys;
    bool replaceControls = false;
    std::vector<std::pair<std::string, tsukuyomi::Json>> props;
    std::vector<ExtBuild> history;
    std::uint64_t revision = 0;
    ArenaSize need;
    std::uint64_t windowStartMs = 0;
    int windowBuilds = 0;
    bool stopped = false;
    int failureLogs = 0;
};

std::mutex g_extMutex;

std::vector<DefExtension>& g_extensions = *new std::vector<DefExtension>();

std::atomic<bool> g_extAny{false};

uitree::Arena* g_extArena = nullptr;

PageDonors g_extDonors;

Entry g_extTrue;

Entry g_extFalse;

bool g_extBools = false;

const char* internExtKey(const std::string& key)
{
    static std::set<std::string> keys;
    return keys.insert(key).first->c_str();
}

std::string pxText(const tsukuyomi::Json& v)
{
    if (v.is_string()) {
        return v.get<std::string>();
    }
    if (v.is_number_integer()) {
        return std::to_string(v.get<long long>()) + "px";
    }
    if (v.is_number_float()) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%gpx", v.get<double>());
        return buf;
    }
    return {};
}

bool jsonToOver(const char* key, const tsukuyomi::Json& v, Over& out, std::string& err);

bool jsonToOvers(const tsukuyomi::Json& obj, std::vector<Over>& out, std::string& err)
{
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        Over one;
        if (!jsonToOver(internExtKey(it.key()), it.value(), one, err)) {
            return false;
        }
        out.push_back(std::move(one));
    }
    return true;
}

bool jsonToOver(const char* key, const tsukuyomi::Json& v, Over& out, std::string& err)
{
    if (v.is_string()) {
        out = overText(key, v.get<std::string>());
        return true;
    }
    if (v.is_boolean()) {
        if (!g_extBools) {
            err = std::string("no donor for a boolean: ") + key;
            return false;
        }
        out = overRaw(key, v.get<bool>() ? g_extTrue : g_extFalse);
        return true;
    }
    if (v.is_number_integer()) {
        out = overInt(key, v.get<long long>());
        return true;
    }
    if (v.is_number_float()) {
        const double d = v.get<double>();
        if (d == std::floor(d)) {
            out = overInt(key, static_cast<long long>(d));
            return true;
        }
        err = std::string("fractions are not supported: ") + key;
        return false;
    }
    if (v.is_array()) {
        const bool objects = !v.empty() && std::all_of(v.begin(), v.end(), [](const tsukuyomi::Json& e) {
            return e.is_object();
        });
        if (objects) {
            Over o;
            o.key = key;
            o.kind = Over::Kind::Objects;
            for (const tsukuyomi::Json& e : v) {
                std::vector<Over> row;
                if (!jsonToOvers(e, row, err)) {
                    return false;
                }
                o.rows.push_back(std::move(row));
            }
            out = std::move(o);
            return true;
        }
        if (v.size() == 2 && !v[0].is_object() && !v[1].is_object() && !v[0].is_array()
            && !v[1].is_array()) {
            out = overPair(key, pxText(v[0]), pxText(v[1]));
            return true;
        }
        err = std::string("unsupported array: ") + key;
        return false;
    }
    if (v.is_object()) {
        std::vector<Over> items;
        if (!jsonToOvers(v, items, err)) {
            return false;
        }
        out = overBag(key, std::move(items));
        return true;
    }
    err = std::string("unsupported value: ") + key;
    return false;
}

bool jsonToPart(const tsukuyomi::Json& elem, Part& out, std::string& err)
{
    if (!elem.is_object() || elem.size() != 1) {
        err = "a control must be {\"name@def\": {...}}";
        return false;
    }
    const auto it = elem.begin();
    const std::string& head = it.key();
    const auto at = head.find('@');
    out.name = head.substr(0, at);
    out.def = (at == std::string::npos) ? std::string() : head.substr(at + 1);
    const tsukuyomi::Json& props = it.value();
    if (!props.is_object()) {
        err = "the properties must be an object: " + head;
        return false;
    }
    for (auto p = props.begin(); p != props.end(); ++p) {
        if (p.key() == "controls") {
            if (!p.value().is_array()) {
                err = "controls must be an array: " + head;
                return false;
            }
            for (const tsukuyomi::Json& kid : p.value()) {
                Part k;
                if (!jsonToPart(kid, k, err)) {
                    return false;
                }
                out.kids.push_back(std::move(k));
            }
            continue;
        }
        Over one;
        if (!jsonToOver(internExtKey(p.key()), p.value(), one, err)) {
            return false;
        }
        out.overs.push_back(std::move(one));
    }
    return true;
}

void collectExtBools(void* self)
{
    static const std::string kSpace = "common";
    static const std::string kName = "toggle";
    g_extBools = false;
    void* tg = nullptr;
    std::vector<Entry> entries;
    std::uintptr_t count = 0;
    if (!lookupGuarded(self, &kSpace, &kName, tg) || tg == nullptr
        || !collectEntries(tg, entries, count)) {
        return;
    }
    const Entry* t = nullptr;
    const Entry* f = nullptr;
    for (const Entry& one : entries) {
        if (one.keyText == toUtf16(kTgTrueKey)) {
            t = &one;
        } else if (one.keyText == toUtf16(kTgFalseKey)) {
            f = &one;
        }
    }
    if (t != nullptr && f != nullptr) {
        g_extTrue = *t;
        g_extFalse = *f;
        g_extBools = true;
    }
}

bool readVanillaVector(const Entry& entry, std::uintptr_t (&vecDonor)[uitree::kVectorWords],
                       std::vector<const std::uintptr_t*>& out, std::string& err)
{
    if (!memory::isReadable(reinterpret_cast<const void*>(entry.value), sizeof(vecDonor))) {
        err = "the vanilla array could not be read";
        return false;
    }
    std::memcpy(vecDonor, reinterpret_cast<const void*>(entry.value), sizeof(vecDonor));
    const auto* const first = reinterpret_cast<const std::uintptr_t*>(vecDonor[0]);
    const auto* const last = reinterpret_cast<const std::uintptr_t*>(vecDonor[1]);
    const std::ptrdiff_t n = last - first;
    if (n < 0 || n > 4096 || (n > 0 && !memory::isReadable(first, static_cast<size_t>(n) * 8))) {
        err = "the vanilla array looks wrong";
        return false;
    }
    for (std::ptrdiff_t i = 0; i < n; ++i) {
        out.push_back(reinterpret_cast<const std::uintptr_t*>(first[i]));
    }
    return true;
}

const std::uintptr_t* buildObjectElement(const tsukuyomi::Json& obj, std::string& err)
{
    std::vector<Over> row;
    if (!obj.is_object()) {
        err = "an appended element must be an object";
        return nullptr;
    }
    if (!jsonToOvers(obj, row, err)) {
        return nullptr;
    }
    std::vector<uitree::KeyValue> inner;
    inner.reserve(row.size());
    for (const Over& one : row) {
        uitree::KeyValue kv{};
        if (!fillOverride(*g_extArena, g_extDonors, one, kv)) {
            err = "the arena ran out (appended element)";
            return nullptr;
        }
        inner.push_back(kv);
    }
    const std::uintptr_t* const node =
        g_extArena->makeMap(inner.empty() ? nullptr : inner.data(), inner.size());
    if (node == nullptr) {
        err = "the arena ran out (appended element)";
        return nullptr;
    }
    return g_extArena->makeValue(g_extDonors.elemVal, node);
}

bool collectExtDonors(void* self)
{
    struct Cache {
        void* self = nullptr;
        PageDonors donors;
        DonorSources sources;
        bool bools = false;
        Entry trueEntry, falseEntry;
    };
    static Cache cache;
    auto same = [](const void* at, const void* copy, std::size_t size) {
        unsigned char now[64]{};
        return at != nullptr && size <= sizeof(now) && memory::isReadable(at, size) && memory::copyGuarded(at, now, size)
               && std::memcmp(now, copy, size) == 0;
    };
    if (cache.self == self && cache.donors.ok && same(cache.sources.vec, cache.donors.vecSrc, sizeof(cache.donors.vecSrc))
        && same(cache.sources.elem, cache.donors.elemVal, sizeof(cache.donors.elemVal))
        && same(cache.sources.str, cache.donors.strRec, sizeof(cache.donors.strRec))) {
        g_extDonors = cache.donors;
        g_extBools = cache.bools;
        if (cache.bools) { g_extTrue = cache.trueEntry; g_extFalse = cache.falseEntry; }
        return true;
    }
    cache = Cache{};
    DonorSources sources;
    if (!collectPageDonors(self, g_extDonors, &sources)) return false;
    collectExtBools(self);
    cache.self = self; cache.donors = g_extDonors; cache.sources = sources;
    cache.bools = g_extBools;
    if (g_extBools) { cache.trueEntry = g_extTrue; cache.falseEntry = g_extFalse; }
    return true;
}

void* buildExtension(void* self, const DefExtension& ext, void* vanilla, std::string& err)
{
    if (!collectExtDonors(self)) {
        err = "the templates could not be collected";
        return nullptr;
    }
    std::vector<Entry> entries;
    std::uintptr_t count = 0;
    if (!collectEntries(vanilla, entries, count) || entries.empty()) {
        err = "the vanilla definition could not be walked";
        return nullptr;
    }
    std::uintptr_t vanillaWords[uitree::kValueWords]{};
    if (!memory::isReadable(vanilla, sizeof(vanillaWords))) {
        err = "the vanilla value could not be read";
        return nullptr;
    }
    std::memcpy(vanillaWords, vanilla, sizeof(vanillaWords));

    std::vector<Part> front;
    std::vector<Part> back;
    for (const tsukuyomi::Json& c : ext.front) {
        Part part;
        if (!jsonToPart(c, part, err)) {
            return nullptr;
        }
        front.push_back(std::move(part));
    }
    for (const tsukuyomi::Json& c : ext.back) {
        Part part;
        if (!jsonToPart(c, part, err)) {
            return nullptr;
        }
        back.push_back(std::move(part));
    }

    const Entry* controls = nullptr;
    for (const Entry& one : entries) {
        if (one.keyText == L"controls") {
            controls = &one;
            break;
        }
    }
    const bool touchControls = !front.empty() || !back.empty();
    const std::uintptr_t* vec = nullptr;
    if (touchControls) {
        std::vector<const std::uintptr_t*> elements;
        for (const Part& part : front) {
            const std::uintptr_t* const e = buildPartElement(*g_extArena, g_extDonors, part);
            if (e == nullptr) {
                err = "the arena ran out (front)";
                return nullptr;
            }
            elements.push_back(e);
        }
        std::uintptr_t vecDonor[uitree::kVectorWords]{};
        if (controls != nullptr) {
            std::vector<const std::uintptr_t*> dropped;
            if (!readVanillaVector(*controls, vecDonor, ext.replaceControls ? dropped : elements, err)) {
                return nullptr;
            }
        } else {
            std::memcpy(vecDonor, g_extDonors.vecSrc, sizeof(vecDonor));
        }
        for (const Part& part : back) {
            const std::uintptr_t* const e = buildPartElement(*g_extArena, g_extDonors, part);
            if (e == nullptr) {
                err = "the arena ran out (back)";
                return nullptr;
            }
            elements.push_back(e);
        }
        vec = g_extArena->makeVector(vecDonor, elements.empty() ? nullptr : elements.data(),
                                    elements.size());
        if (vec == nullptr) {
            err = "the arena ran out (controls)";
            return nullptr;
        }
    }
    struct Appended {
        const Entry* entry = nullptr;
        const char* key = nullptr;
        const std::uintptr_t* vec = nullptr;
    };
    std::vector<Appended> appended;
    for (const auto& [key, list] : ext.appends) {
        Appended one;
        for (const Entry& e : entries) {
            if (e.keyText == toUtf16(key)) {
                one.entry = &e;
                break;
            }
        }
        std::vector<const std::uintptr_t*> elements;
        std::uintptr_t vecDonor[uitree::kVectorWords]{};
        if (one.entry != nullptr) {
            if (!readVanillaVector(*one.entry, vecDonor, elements, err)) {
                return nullptr;
            }
            if (std::find(ext.replaceKeys.begin(), ext.replaceKeys.end(), key) != ext.replaceKeys.end()) {
                elements.clear();
            }
        } else {
            std::memcpy(vecDonor, g_extDonors.vecSrc, sizeof(vecDonor));
        }
        for (const tsukuyomi::Json& obj : list) {
            const std::uintptr_t* const e = buildObjectElement(obj, err);
            if (e == nullptr) {
                return nullptr;
            }
            elements.push_back(e);
        }
        one.key = internExtKey(key);
        one.vec = g_extArena->makeVector(vecDonor, elements.empty() ? nullptr : elements.data(),
                                        elements.size());
        if (one.vec == nullptr) {
            err = "the arena ran out (appended array)";
            return nullptr;
        }
        appended.push_back(one);
    }
    std::vector<uitree::KeyValue> props;
    for (const auto& [key, value] : ext.props) {
        Over over;
        if (!jsonToOver(internExtKey(key), value, over, err)) {
            return nullptr;
        }
        uitree::KeyValue kv{};
        if (!fillOverride(*g_extArena, g_extDonors, over, kv)) {
            err = "the arena ran out (property)";
            return nullptr;
        }
        props.push_back(kv);
    }
    std::vector<uitree::KeyValue> items;
    items.reserve(entries.size() + 1 + appended.size() + props.size());
    for (const Entry& one : entries) {
        uitree::KeyValue kv{};
        kv.key = reinterpret_cast<const char*>(one.key);
        kv.value = (touchControls && &one == controls) ? reinterpret_cast<std::uintptr_t>(vec) : one.value;
        for (const Appended& a : appended) {
            if (a.entry == &one) {
                kv.value = reinterpret_cast<std::uintptr_t>(a.vec);
            }
        }
        kv.tag = one.tag;
        kv.seq = one.seq;
        for (uitree::KeyValue& prop : props) {
            if (prop.key != nullptr && one.keyText == toUtf16(prop.key)) {
                kv.value = prop.value;
                kv.tag = prop.tag;
                kv.seq = prop.seq;
                prop.key = nullptr;
            }
        }
        items.push_back(kv);
    }
    for (const uitree::KeyValue& prop : props) {
        if (prop.key != nullptr) {
            items.push_back(prop);
        }
    }
    if (touchControls && controls == nullptr) {
        uitree::KeyValue kv{};
        kv.key = "controls";
        kv.value = reinterpret_cast<std::uintptr_t>(vec);
        kv.tag = g_extDonors.arrTag;
        kv.seq = g_extDonors.arrSeq;
        items.push_back(kv);
    }
    for (const Appended& a : appended) {
        if (a.entry == nullptr) {
            uitree::KeyValue kv{};
            kv.key = a.key;
            kv.value = reinterpret_cast<std::uintptr_t>(a.vec);
            kv.tag = g_extDonors.arrTag;
            kv.seq = g_extDonors.arrSeq;
            items.push_back(kv);
        }
    }
    const std::uintptr_t* const node = g_extArena->makeMap(items.data(), items.size());
    if (node == nullptr) {
        err = "the arena ran out (definition)";
        return nullptr;
    }
    std::uintptr_t* const value = g_extArena->makeValue(vanillaWords, node);
    if (value == nullptr) {
        err = "the arena ran out (value)";
        return nullptr;
    }
    return value;
}

ArenaSize withMargin(const ArenaSize& n)
{
    return {n.nodes + n.nodes / 4 + 256, n.words + n.words / 4 + 1024, n.records + n.records / 4 + 256,
            n.text + n.text / 4 + 4096};
}

ExtBuild buildWithOwnArena(void* self, const DefExtension& ext, void* vanilla, std::string& err)
{
    ExtBuild out;
    ArenaSize size = ext.need.nodes != 0 ? withMargin(ext.need) : kFirstArenaSize;
    for (int attempt = 0; attempt < 6; ++attempt) {
        std::unique_ptr<BuildMemory> memory = allocateBuildMemory(size);
        if (memory == nullptr) {
            err = std::format("could not allocate the arena for {} nodes (error {})", size.nodes, GetLastError());
            return out;
        }
        g_extArena = &*memory->arena;
        void* const built = buildExtension(self, ext, vanilla, err);
        g_extArena = nullptr;
        if (built != nullptr) {
            out.built = built;
            out.memory = std::move(memory);
            return out;
        }
        if (!memory->arena->overflowed()) {
            return out;
        }
        size = {size.nodes * 2, size.words * 2, size.records * 2, size.text * 2};
    }
    return out;
}

}

void registerDefExtension(const char* space, const char* name, const std::string& frontJson,
                          const std::string& backJson)
{
    DefExtension ext;
    ext.space = space;
    ext.name = name;
    try {
        ext.front = frontJson.empty() ? tsukuyomi::Json::array() : tsukuyomi::Json::parse(frontJson);
        ext.back = backJson.empty() ? tsukuyomi::Json::array() : tsukuyomi::Json::parse(backJson);
    } catch (const std::exception& e) {
        log().error(L"UiProbe: the extension of {}.{} is not valid JSON ({})", toUtf16(space),
                    toUtf16(name), toUtf16(e.what()));
        return;
    }
    if (!ext.front.is_array() || !ext.back.is_array()) {
        log().error(L"UiProbe: the extension of {}.{} must be arrays of controls", toUtf16(space),
                    toUtf16(name));
        return;
    }
    std::lock_guard<std::mutex> guard(g_extMutex);
    for (DefExtension& one : g_extensions) {
        if (one.space == ext.space && one.name == ext.name) {
            for (auto& part : ext.front) {
                one.front.push_back(std::move(part));
            }
            for (auto& part : ext.back) {
                one.back.push_back(std::move(part));
            }
            ++one.revision;
            return;
        }
    }
    g_extensions.push_back(std::move(ext));
    g_extAny.store(true, std::memory_order_release);
}

void registerDefReplaceControls(const char* space, const char* name, const std::string& controlsJson)
{
    registerDefExtension(space, name, "", controlsJson);
    std::lock_guard<std::mutex> guard(g_extMutex);
    for (DefExtension& one : g_extensions) {
        if (one.space == space && one.name == name) {
            one.replaceControls = true;
            ++one.revision;
            return;
        }
    }
}

namespace {

void registerDefArray(const char* space, const char* name, const char* key, const std::string& elementsJson,
                      bool replace)
{
    tsukuyomi::Json list;
    try {
        list = tsukuyomi::Json::parse(elementsJson);
    } catch (const std::exception& e) {
        log().error(L"UiProbe: the {} appended to {}.{} is not valid JSON ({})", toUtf16(key),
                    toUtf16(space), toUtf16(name), toUtf16(e.what()));
        return;
    }
    if (!list.is_array()) {
        log().error(L"UiProbe: the {} appended to {}.{} must be an array", toUtf16(key),
                    toUtf16(space), toUtf16(name));
        return;
    }
    std::lock_guard<std::mutex> guard(g_extMutex);
    DefExtension* target = nullptr;
    for (DefExtension& one : g_extensions) {
        if (one.space == space && one.name == name) {
            target = &one;
            break;
        }
    }
    if (target == nullptr) {
        DefExtension ext;
        ext.space = space;
        ext.name = name;
        ext.front = tsukuyomi::Json::array();
        ext.back = tsukuyomi::Json::array();
        g_extensions.push_back(std::move(ext));
        target = &g_extensions.back();
    }
    bool replaced = false;
    for (auto& [k, v] : target->appends) {
        if (k == key) {
            v = std::move(list);
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        target->appends.emplace_back(key, std::move(list));
    }
    const auto marked = std::find(target->replaceKeys.begin(), target->replaceKeys.end(), key);
    if (replace && marked == target->replaceKeys.end()) {
        target->replaceKeys.emplace_back(key);
    } else if (!replace && marked != target->replaceKeys.end()) {
        target->replaceKeys.erase(marked);
    }
    ++target->revision;
    g_extAny.store(true, std::memory_order_release);
}

}

void registerDefAppend(const char* space, const char* name, const char* key, const std::string& elementsJson)
{
    registerDefArray(space, name, key, elementsJson, false);
}

void registerDefReplaceArray(const char* space, const char* name, const char* key, const std::string& elementsJson)
{
    registerDefArray(space, name, key, elementsJson, true);
}

void registerDefProperty(const char* space, const char* name, const char* key, const std::string& valueJson)
{
    tsukuyomi::Json value;
    try {
        value = tsukuyomi::Json::parse(valueJson);
    } catch (const std::exception& e) {
        log().error(L"UiProbe: the {} set on {}.{} is not valid JSON ({})", toUtf16(key), toUtf16(space),
                    toUtf16(name), toUtf16(e.what()));
        return;
    }
    std::lock_guard<std::mutex> guard(g_extMutex);
    DefExtension* target = nullptr;
    for (DefExtension& one : g_extensions) {
        if (one.space == space && one.name == name) {
            target = &one;
            break;
        }
    }
    if (target == nullptr) {
        DefExtension ext;
        ext.space = space;
        ext.name = name;
        ext.front = tsukuyomi::Json::array();
        ext.back = tsukuyomi::Json::array();
        g_extensions.push_back(std::move(ext));
        target = &g_extensions.back();
    }
    bool replaced = false;
    for (auto& [k, v] : target->props) {
        if (k == key) {
            v = value;
            replaced = true;
        }
    }
    if (!replaced) {
        target->props.emplace_back(key, std::move(value));
    }
    ++target->revision;
    g_extAny.store(true, std::memory_order_release);
}

void* extendDefinition(void* self, const void* space, const void* name, void* vanilla)
{
    if (!g_extAny.load(std::memory_order_acquire) || vanilla == nullptr || self == nullptr) {
        return nullptr;
    }
    char sp[96]{};
    char nm[128]{};
    if (!copyStdStringFast(space, sp, sizeof(sp)) || !copyStdStringFast(name, nm, sizeof(nm))) {
        return nullptr;
    }
    std::lock_guard<std::mutex> guard(g_extMutex);
    for (DefExtension& ext : g_extensions) {
        if (ext.name != nm || ext.space != sp) {
            continue;
        }
        std::uintptr_t head = 0;
        memory::copyGuarded(vanilla, &head, sizeof(head));
        for (const ExtBuild& one : ext.history) {
            if (one.vanilla == vanilla && one.vanillaHead == head && one.revision == ext.revision) {
                return one.built;
            }
        }
        const std::uint64_t now = GetTickCount64();
        if (ext.windowStartMs == 0 || now - ext.windowStartMs > kRunawayWindowMs) {
            ext.windowStartMs = now;
            ext.windowBuilds = 0;
            ext.stopped = false;
        }
        if (ext.stopped) {
            return nullptr;
        }
        if (ext.windowBuilds >= kRunawayBuilds) {
            ext.stopped = true;
            const std::string key = "UiProbe.extensionRunaway." + ext.space + "." + ext.name;
            notice::failOnce(key, std::format(L"UiProbe: {}.{} rebuilt too often; extension stopped", toUtf16(ext.space), toUtf16(ext.name)),
                             modtext::Text{"tsukuyomi.notice.hudDefinitionRunaway", "A HUD definition stopped rebuilding: %s", {ext.space + "." + ext.name}});
            return nullptr;
        }
        std::string err;
        ExtBuild build = buildWithOwnArena(self, ext, vanilla, err);
        if (build.built == nullptr) {
            if (ext.failureLogs == 0) {
                ++ext.failureLogs;
                const std::string key = "UiProbe.extension." + ext.space + "." + ext.name;
                notice::failOnce(key, std::format(L"UiProbe: could not extend {}.{} ({}); added HUD parts omitted", toUtf16(ext.space), toUtf16(ext.name), toUtf16(err)),
                                 modtext::Text{"tsukuyomi.notice.hudPartsFailed", "HUD parts could not be built: %s", {ext.space + "." + ext.name}});
            }
            return nullptr;
        }
        ++ext.windowBuilds;
        build.vanilla = vanilla;
        build.vanillaHead = head;
        build.revision = ext.revision;
        const uitree::Arena& used = *build.memory->arena;
        ext.need = {used.usedNodes(), used.usedWords(), used.usedRecords(), used.usedText()};
        void* const built = build.built;
        ext.history.push_back(std::move(build));
        while (ext.history.size() > kKeptBuilds) {
            ext.history.erase(ext.history.begin());
        }
        return built;
    }
    return nullptr;
}

}
