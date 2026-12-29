// Internal resolution scale via REFramework's native SDK (via.render.UpscalingInterface).
// No Lua script needed: held on BeginRendering each frame, matching RE4DLSS.lua.
#pragma once

namespace res {
// -1 = game's own setting, 0 = Native/DLAA, 1 = Quality, 2 = Balanced, 3 = Performance, 4 = Ultra Performance
std::atomic<int> wanted{-1};
std::atomic<int> current{-1};
std::atomic<bool> ready{false};

struct SdkFunctions {
    void* (*get_tdb)();
    void* (*get_resource_manager)();
    void* (*get_vm_context)();
    void* (*typeof_)(const char*);
    void* (*get_managed_singleton)(const char*);
    void* (*get_native_singleton)(const char*);
};
struct Tdb {
    void* _unused[8];
    void* (*get_type)(void*, unsigned int);
    void* (*find_type)(void*, const char*);
    void* (*find_type_by_fqn)(void*, unsigned int);
    void* (*get_method)(void*, unsigned int);
    void* (*find_method)(void*, const char*, const char*);
};
struct Method {
    int (*invoke)(void*, void*, void**, unsigned int, void*, unsigned int);
};
struct SdkData {
    const SdkFunctions* functions;
    const Tdb* tdb;
    const void* type_definition;
    const Method* method;
};

const SdkData* g_sdk = nullptr;
void* g_get = nullptr;
void* g_set = nullptr;
bool g_initTried = false;
bool g_hasOriginal = false;
uint32_t g_original = 1;

const char* Name(int q) {
    switch (q) {
        case 0: return "Native (DLAA)";
        case 1: return "Quality";
        case 2: return "Balanced";
        case 3: return "Performance";
        case 4: return "Ultra Performance";
        default: return "Game setting";
    }
}

void Init(const void* sdkPtr) {
    g_sdk = static_cast<const SdkData*>(sdkPtr);
}

bool EnsureMethods() {
    if (g_get && g_set) return true;
    if (!g_sdk || !g_sdk->functions || !g_sdk->tdb || !g_sdk->method) return false;
    if (g_initTried) return false;
    g_initTried = true;
    void* tdb = g_sdk->functions->get_tdb ? g_sdk->functions->get_tdb() : nullptr;
    if (!tdb) { Log("Res: TDB unavailable"); return false; }
    g_get = g_sdk->tdb->find_method(tdb, "via.render.UpscalingInterface", "get_UpscalingQuality");
    g_set = g_sdk->tdb->find_method(tdb, "via.render.UpscalingInterface", "set_UpscalingQuality");
    const bool ok = g_get && g_set;
    ready = ok;
    Log("Res: via.render.UpscalingInterface methods %s", ok ? "found" : "missing");
    return ok;
}

bool GetQuality(void* ui, uint32_t& outVal) {
    uint8_t out[256]{};  // InvokeRet is 129 bytes (128 + bool exception_thrown)
    const int r = g_sdk->method->invoke(g_get, ui, nullptr, 0, out, sizeof(out));
    if (r != 0) {
        static bool logged = false;
        if (!logged) { logged = true; Log("Res: get_UpscalingQuality failed (%d)", r); }
        return false;
    }
    memcpy(&outVal, out, sizeof(outVal));
    return true;
}

bool SetQuality(void* ui, uint32_t val) {
    void* args[1] = { reinterpret_cast<void*>(static_cast<uintptr_t>(val)) };
    uint8_t out[256]{};
    const int r = g_sdk->method->invoke(g_set, ui, args, sizeof(args), out, sizeof(out));
    if (r != 0) {
        static bool logged = false;
        if (!logged) { logged = true; Log("Res: set_UpscalingQuality(%u) failed (%d)", val, r); }
        return false;
    }
    return true;
}

// Pre-BeginRendering callback (game thread).
void Hold() {
    if (!EnsureMethods()) return;
    void* ui = g_sdk->functions->get_native_singleton("via.render.UpscalingInterface");
    if (!ui) {
        static bool logged = false;
        if (!logged) { logged = true; Log("Res: UpscalingInterface singleton is null"); }
        return;
    }
    uint32_t cur = 0;
    if (!GetQuality(ui, cur)) return;
    static bool loggedFirst = false;
    if (!loggedFirst) { loggedFirst = true; Log("Res: current game UpscalingQuality = %u", cur); }
    const int want = wanted.load();
    if (want >= 0 && want <= 4) {
        if (!g_hasOriginal) {
            g_original = cur;
            g_hasOriginal = true;
        }
        if (cur != static_cast<uint32_t>(want)) {
            if (cur != g_original) g_original = cur;  // user changed game options; remember it
            if (SetQuality(ui, static_cast<uint32_t>(want))) {
                Log("Res: set UpscalingQuality %u -> %d", cur, want);
                cur = static_cast<uint32_t>(want);
            }
        }
    } else if (g_hasOriginal) {
        if (SetQuality(ui, g_original)) {
            Log("Res: restored UpscalingQuality %u -> %u", cur, g_original);
            cur = g_original;
        }
        g_hasOriginal = false;
    }
    current = static_cast<int>(cur);
}
}  // namespace res
