#include "config/WriteSwitches.h"
#include <format>
#include <atomic>
#include "core/Notice.h"
#include "modules/StreamerMode.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "bot/BotNet.h"
#include "core/Logger.h"
#include "game/OreUiScript.h"
#include "hooks/Detours.h"

namespace tsukuyomi {

namespace {

constexpr char kTrustMessageKey[] = "permissions.servertrust.message";

struct MsvcString {
    union {
        char buf[16];
        const char* ptr;
    };
    std::uint64_t size;
    std::uint64_t cap;
};
struct MsvcVector {
    const MsvcString* first;
    const MsvcString* last;
    const MsvcString* end;
};
static_assert(sizeof(MsvcString) == 32 && sizeof(MsvcVector) == 24);

constexpr char kMaskAddress[] = "XX.XXX.XXX.XXX";
constexpr char kMaskAddressPort[] = "XX.XXX.XXX.XXX:XXXXX";

MsvcString makeString(const char* text)
{
    MsvcString s{};
    const std::size_t len = std::strlen(text);
    if (len < 16) {
        std::memcpy(s.buf, text, len);
        s.cap = 15;
    } else {
        s.ptr = text;
        s.cap = len;
    }
    s.size = len;
    return s;
}

const MsvcString g_maskAddress = makeString(kMaskAddress);
const MsvcString g_maskAddressPort = makeString(kMaskAddressPort);
const MsvcVector g_paramsAddress{&g_maskAddress, &g_maskAddress + 1, &g_maskAddress + 1};
const MsvcVector g_paramsAddressPort{&g_maskAddressPort, &g_maskAddressPort + 1, &g_maskAddressPort + 1};

enum class TrustShape { NotTrust, AddressOnly, WithPort, Unexpected };

TrustShape readTrustShape(const void* key, const void* params, std::uint64_t* count) noexcept
{
    __try {
        const auto* k = static_cast<const MsvcString*>(key);
        if (k->size != sizeof(kTrustMessageKey) - 1) {
            return TrustShape::NotTrust;
        }
        const char* const text = k->cap >= 16 ? k->ptr : k->buf;
        if (std::memcmp(text, kTrustMessageKey, sizeof(kTrustMessageKey) - 1) != 0) {
            return TrustShape::NotTrust;
        }
        const auto* v = static_cast<const MsvcVector*>(params);
        *count = static_cast<std::uint64_t>(v->last - v->first);
        if (v->first == nullptr || *count != 1) {
            return TrustShape::Unexpected;
        }
        const MsvcString& p = v->first[0];
        const char* const value = p.cap >= 16 ? p.ptr : p.buf;
        for (std::uint64_t i = 0; i < p.size; ++i) {
            if (value[i] == ':') {
                return TrustShape::WithPort;
            }
        }
        return TrustShape::AddressOnly;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return TrustShape::Unexpected;
    }
}

constexpr char kScriptHead[] = R"JS((function(on){
var S=window.__tkSm;
if(!S){
S=window.__tkSm={on:false,known:[["",""],["",""]],list:[],inputs:[],obs:null,iraf:0,mode:""};
var MA="XX.XXX.XXX.XXX",MP="XXXXX";
S.mask=function(t){
if(typeof t!=="string"||t==="")return null;
var r=t;
for(var k=0;k<S.known.length;k++){
var a=S.known[k][0],p=S.known[k][1];
if(a.length>=3&&r.indexOf(a)>=0)r=r.split(a).join(MA);
if(p!==""){
if(r.replace(/^\s+|\s+$/g,"")===p)r=r.replace(p,MP);
else if(r.indexOf(MA+":"+p)>=0)r=r.split(MA+":"+p).join(MA+":"+MP);
}
}
return r===t?null:r;
};
S.fix=function(n){
var v=n.nodeValue,m=S.mask(v);
if(m===null)return;
S.list.push([n,v,m]);
n.nodeValue=m;
};
S.scan=function(root){
if(!root)return;
var st=[root];
while(st.length){
var n=st.pop();
if(n.nodeType===3){S.fix(n);continue;}
var c=n.childNodes;
if(c)for(var i=0;i<c.length;i++)st.push(c[i]);
}
};
S.drop=function(n,old){
for(var i=S.list.length-1;i>=0;i--){var e=S.list[i];if(e[0]===n&&e[2]===old)S.list.splice(i,1);}
};
S.forget=function(ms){
for(var i=0;i<ms.length;i++){var m=ms[i];if(m.type==="characterData")S.drop(m.target,m.oldValue);}
};
S.restore=function(){
if(S.mode==="mo")for(var i=S.list.length-1;i>=0;i--){var e=S.list[i];if(e[0].nodeValue===e[2])e[0].nodeValue=e[1];}
S.list=[];
};
S.fixInputs=function(){
var l=document.getElementsByTagName("input");
for(var i=0;i<l.length;i++){
var e=l[i];
if(e.type==="password"||S.mask(e.value)===null)continue;
S.inputs.push([e,e.type]);
e.type="password";
}
};
S.restoreInput=function(e){
try{if(e[0].type==="password")e[0].type=e[1]||"text";}catch(x){}
};
S.restoreInputs=function(){
S.inputs.forEach(S.restoreInput);
S.inputs=[];
};
S.onMut=function(ms){
S.forget(ms);
S.inputs=S.inputs.filter(function(e){
if(document.documentElement.contains(e[0]))return true;
S.restoreInput(e);
return false;
});
S.list=S.list.filter(function(e){
if(document.documentElement.contains(e[0]))return true;
if(e[0].nodeValue===e[2])e[0].nodeValue=e[1];
return false;
});
if(!S.on)return;
for(var i=0;i<ms.length;i++){
var m=ms[i];
if(m.type==="characterData")S.fix(m.target);
else{var a=m.addedNodes;if(a)for(var j=0;j<a.length;j++)S.scan(a[j]);}
}
};
S.itick=function(){
if(!S.on){S.iraf=0;return;}
try{S.fixInputs();}catch(e){}
S.iraf=requestAnimationFrame(S.itick);
};
S.set=function(v){
S.on=v;
try{
if(v){
if(typeof MutationObserver==="function"){
if(!S.obs)S.obs=new MutationObserver(S.onMut);
S.obs.observe(document.documentElement||document.body,{childList:true,subtree:true,characterData:true,characterDataOldValue:true});
S.mode="mo";
}else{
S.mode="unavailable";S.on=false;
try{engine.TriggerEvent("tk:sm:unavailable");}catch(e){}
return;
}
if(!S.iraf)S.iraf=requestAnimationFrame(S.itick);
if(document.body)S.scan(document.body);
S.fixInputs();
}else{
if(S.iraf&&typeof cancelAnimationFrame==="function")cancelAnimationFrame(S.iraf);
S.iraf=0;
if(S.obs){S.forget(S.obs.takeRecords());S.obs.disconnect();}
S.restore();
S.restoreInputs();
}
}catch(e){S.mode="error:"+e;}
};
S.setConn=function(a,p){
S.known[1]=[typeof a==="string"?a:"",p>0?String(p):""];
if(S.on&&document.body)S.scan(document.body);
};
try{engine.on("facet:updated:vanilla.networkWorldDetails",function(m){
try{
var d=m&&m.networkDetails;
if(!d)return;
var a=d.address,p=d.port;
S.known[0]=[typeof a==="string"?a:"",(typeof p==="number"&&p>0)?String(p):(typeof p==="string"?p:"")];
if(S.on&&document.body)S.scan(document.body);
}catch(e){}
});}catch(e){S.mode="error:"+e;}
}
S.set(on);
try{engine.TriggerEvent("tk:sm:"+(on?"on ":"off ")+(S.mode||"-"));}catch(e){}
})()JS";

std::string jsString(const std::string& text)
{
    std::string out = "\"";
    for (const unsigned char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20 || c == 0x7f) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

const std::string& script(bool on)
{
    static const std::string onText = std::string(kScriptHead) + "true);";
    static const std::string offText = std::string(kScriptHead) + "false);";
    return on ? onText : offText;
}

}

StreamerMode& StreamerMode::instance()
{
    static StreamerMode module;
    return module;
}

bool StreamerMode::available() const
{
    return !m_failed.load() && hooks::streamerModeAvailable();
}

void StreamerMode::onEnabledChanged(bool enabled)
{
    log().info(L"StreamerMode: {}", enabled ? L"on" : L"off");
}

void StreamerMode::shutdown()
{
    m_normalUpdates.close();
    m_restoreViews.store(true);
    const auto deadline = GetTickCount64() + 500;
    while (m_maskedViews.load() && GetTickCount64() < deadline) Sleep(10);
    if (m_maskedViews.load()) notice::failOnce("StreamerMode.unload", L"StreamerMode: some views did not acknowledge restoration.", "StreamerMode: some views could not confirm restoration.");
}

void StreamerMode::onViewAdvance(void* view)
{
    void* const context = oreuiscript::context(view);
    if (context == nullptr) {
        return;
    }
    const ShutdownGate::Guard update(m_normalUpdates);
    if (!update && (!m_restoreViews.load() || !m_views.contains(view))) return;
    const int want = update && enabled() && available() ? 1 : 0;
    ViewState* slot = &m_views[view];
    if (slot->context != context) {
        if (slot->needsRestore) --m_maskedViews;
        *slot = {};
        slot->view = view;
        slot->context = context;
    }
    if (!update && !slot->needsRestore) return;
    if (want && !slot->needsRestore) {
        slot->needsRestore = true;
        ++m_maskedViews;
    }
    if (slot->state == want && (want || !slot->needsRestore)) {
        if (update) pushConnection(view, *slot);
        return;
    }
    constexpr int kMaxTries = 600;
    m_acked.store(false);
    oreuiscript::execute(view, script(want != 0).c_str());
    const bool canAnswer = *oreuiscript::dispatchOriginal() != nullptr;
    if (!canAnswer && want == 0) { slot->state = 0; return; }
    if (!canAnswer && want != 0) {
        if (!writes::blocked("StreamerMode")) {
            m_failed.store(true);
            do {
                static std::atomic_bool nbFixedTold{false};
                if (!nbFixedTold.exchange(true)) {
                    notice::failOnce("StreamerMode.dispatch", L"StreamerMode: masking stopped because the script event dispatch hook is unavailable.", "StreamerMode: masking stopped because the script event dispatch hook is unavailable.");
                }
            } while (false);
        }
        return;
    }
    if (m_acked.load()) {
        static int toldRetry = 0;
        if (slot->tries > 0 && toldRetry++ < 8) {
            log().info(L"StreamerMode: the Ore UI view answered after {} retr{}", slot->tries,
                       slot->tries == 1 ? L"y" : L"ies");
        }
        if (!want && slot->needsRestore) {
            slot->needsRestore = false;
            --m_maskedViews;
        }
        slot->state = want;
        slot->tries = 0;
        slot->login = ~std::uint64_t{0};
        if (update) pushConnection(view, *slot);
        return;
    }
    if (slot->tries < kMaxTries && ++slot->tries == kMaxTries) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("StreamerMode.failure326", std::format(L"StreamerMode: an Ore UI view did not answer {} times; the server list may not be masked", kMaxTries), "StreamerMode: an Ore UI view did not answer; the server list may not be masked");
            }
        } while (false);
    }
}

void StreamerMode::pushConnection(void* view, ViewState& slot)
{
    const std::uint64_t login = bot::net::loginCount();
    if (slot.login == login) {
        return;
    }
    slot.login = login;
    const auto address = bot::net::serverAddress();
    if (!address || address->host.empty()) {
        return;
    }
    const std::string text =
        "window.__tkSm&&__tkSm.setConn(" + jsString(address->host) + "," + std::to_string(address->port) + ");";
    oreuiscript::execute(view, text.c_str());
    static int told = 0;
    if (told++ < 8) {
        log().info(L"StreamerMode: passed the current server (login {}) to an Ore UI view", login);
    }
}

void StreamerMode::onScriptEvent(const char* text)
{
    if (text && std::strcmp(text, "unavailable") == 0) {
        m_failed.store(true);
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("StreamerMode.mutationObserver", L"StreamerMode: masking stopped because MutationObserver is unavailable.", "StreamerMode: masking stopped because MutationObserver is unavailable.");
            }
        } while (false);
        return;
    }
    if (text != nullptr && std::strstr(text, "error:") != nullptr) {
        m_failed.store(true);
        {
            static std::atomic_bool told{false};
            if (!told.exchange(true)) {
                notice::failOnce("StreamerMode.script", L"StreamerMode: masking stopped because the Ore UI masking script reported an error.", "StreamerMode: masking stopped because the Ore UI masking script reported an error.");
            }
        }
        return;
    }
    m_acked.store(true);
    static std::atomic<int> told{0};
    if (text != nullptr && told.fetch_add(1) < 16) {
        log().info(L"StreamerMode: Ore UI view reported '{}'", std::wstring(text, text + std::strlen(text)));
    }
}

const void* StreamerMode::trustMessageParams(const void* key, const void* params) noexcept
{
    if (key == nullptr || params == nullptr || (!instance().enabled() || !instance().available())) {
        return params;
    }
    std::uint64_t count = 0;
    const TrustShape shape = readTrustShape(key, params, &count);
    static std::atomic<int> told{0};
    switch (shape) {
    case TrustShape::NotTrust:
        return params;
    case TrustShape::AddressOnly:
    case TrustShape::WithPort:
        if (told.fetch_add(1) < 4) {
            log().info(L"StreamerMode: masked the server trust message ({})",
                       shape == TrustShape::WithPort ? L"address and port" : L"address");
        }
        return shape == TrustShape::WithPort ? static_cast<const void*>(&g_paramsAddressPort)
                                             : static_cast<const void*>(&g_paramsAddress);
    case TrustShape::Unexpected:
    default:
        if (told.fetch_add(1) < 4) {
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("StreamerMode.failure384", std::format(L"StreamerMode: the server trust message had {} parameter(s), expected 1; not masked", count), "StreamerMode: the server trust message had an unexpected number of parameters; not masked");
                }
            } while (false);
        }
        return params;
    }
}

}
