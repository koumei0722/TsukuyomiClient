#include "GameKey.h"
#include "Base64.h"
#include "Crypto.h"
#include "GameString.h"
#include "core/Logger.h"
#include "memory/Memory.h"
#include <Windows.h>
#include <algorithm>
#include <format>
#include <mutex>

namespace tsukuyomi::bot::gamekey {
namespace {
using SignFn = void*(__fastcall*)(void* self, void* out, const void* key, const std::string* content, int hash, int encoding);

constexpr std::ptrdiff_t kPublicKeyOffset = 0x08;
constexpr std::size_t kStringSize = 0x20;

std::mutex g_mutex;
void* g_held = nullptr;
const void* g_heldVtable = nullptr;
std::string g_heldKey;
int g_logged = 0;

int callException(unsigned code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR || code == 0xE06D7363u
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
std::wstring shortHash(const std::string& text)
{
    if (text.empty()) return L"(empty)";
    const auto digest = crypto::sha256({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    std::wstring hex;
    for (std::size_t i = 0; i < 6 && i < digest.size(); ++i) hex += std::format(L"{:02x}", digest[i]);
    return hex;
}
const void* readVtable(const void* object)
{
    const void* table = nullptr;
    if (!memory::plausiblePointer(object) || !memory::copyGuarded(object, &table, sizeof table) || !memory::inGameModule(table)) return nullptr;
    return table;
}
std::optional<std::string> publicKeyOf(const void* manager)
{
    return gamestring::read(static_cast<const std::uint8_t*>(manager) + kPublicKeyOffset);
}
bool sameKey(const std::string& managerKey, const std::string& x5u)
{
    if (managerKey == x5u) return true;
    const auto der = base64::decode(x5u);
    if (!der || der->empty()) return false;
    if (managerKey.size() == der->size() && std::equal(der->begin(), der->end(), reinterpret_cast<const std::uint8_t*>(managerKey.data()))) return true;
    for (const auto& decoded : {base64::decode(managerKey), base64::decodeUrl(managerKey)})
        if (decoded && *decoded == *der) return true;
    return false;
}
std::wstring describeKey(const std::string& key)
{
    const bool text = std::all_of(key.begin(), key.end(), [](char c) { return c >= 0x20 && c < 0x7f; });
    return std::format(L"{} bytes, {}{}", key.size(), text ? L"text" : L"binary", base64::decode(key) ? L", base64" : L"");
}
}

void noteClientData(const void* loginInfo)
{
    void* manager = nullptr;
    if (!memory::isReadable(loginInfo, sizeof(manager)) || !memory::copyGuarded(loginInfo, &manager, sizeof(manager))
        || !memory::isReadable(manager, 0x50)) return;
    const auto* table = readVtable(manager);
    const auto key = table ? publicKeyOf(manager) : std::nullopt;
    if (!key || key->empty()) return;
    std::string canonical;
    if (key->front() == '\x30') canonical = base64::encode({reinterpret_cast<const std::uint8_t*>(key->data()), key->size()});
    else if (const auto der = base64::decode(*key)) canonical = base64::encode(*der);
    else if (const auto urlDer = base64::decodeUrl(*key)) canonical = base64::encode(*urlDer);
    if (canonical.empty()) return;
    std::lock_guard lock(g_mutex);
    if ((g_held != manager || g_heldKey != canonical) && g_logged < 16) {
        ++g_logged;
        log().info(L"Bot: holding the game's login key manager from the clientData (key {} [{}])", shortHash(canonical), describeKey(*key));
    }
    g_held = manager; g_heldVtable = table; g_heldKey = std::move(canonical);
}

bool signGuarded(void* manager, void* out, const std::string* content)
{
    __try {
        const auto* bytes = static_cast<const std::byte*>(manager);
        if (!memory::isReadable(bytes + 0x28, 0x28)) return false;
        void* const signer = *reinterpret_cast<void* const*>(bytes + 0x28);
        if (!memory::isReadable(signer, sizeof(void*))) return false;
        const auto* table = *reinterpret_cast<void* const* const*>(signer);
        if (!memory::inGameModule(table) || !memory::isReadable(table, 0x48)) return false;
        const auto fn = reinterpret_cast<SignFn>(table[8]);
        if (!memory::inGameModule(reinterpret_cast<const void*>(fn)) || !memory::isExecutable(reinterpret_cast<const void*>(fn), 1)) return false;
        fn(signer, out, bytes + 0x30, content, 3, 0);
        return true;
    } __except (callException(GetExceptionCode())) { return false; }
}

std::optional<std::vector<std::uint8_t>> sign(const std::string& x5u, const std::string& content)
{
    std::lock_guard lock(g_mutex);
    static int failLogged = 0;
    const auto fail = [&](const std::wstring& why) -> std::optional<std::vector<std::uint8_t>> {
        if (failLogged < 8) {
            ++failLogged;
            log().warn(L"Bot: the game's login key could not sign ({}; login key {}, held {})", why, shortHash(x5u), shortHash(g_heldKey));
        }
        return std::nullopt;
    };
    if (!g_held) return fail(L"no key manager held");
    if (x5u.empty() || !sameKey(g_heldKey, x5u)) return fail(L"the held key is another key");
    if (!memory::isReadable(g_held, 0x50) || readVtable(g_held) != g_heldVtable) return fail(L"the key manager is gone");
    const auto key = publicKeyOf(g_held);
    if (!key || !sameKey(*key, x5u)) return fail(L"the key manager now holds another key");
    alignas(16) std::uint8_t out[kStringSize]{};
    if (!signGuarded(g_held, out, &content)) return fail(L"the signing call failed");
    const auto signature = gamestring::read(out);
    gamestring::destroy(out);
    if (!signature) return fail(L"the signature is unreadable");
    const auto raw = crypto::ecdsaDerToRaw({reinterpret_cast<const std::uint8_t*>(signature->data()), signature->size()}, 48);
    if (!raw) return fail(std::format(L"the signature is not a P-384 DER signature ({} bytes)", signature->size()));
    return raw;
}

void release()
{
    std::lock_guard lock(g_mutex);
    g_held = nullptr; g_heldVtable = nullptr; g_heldKey.clear();
}

}
