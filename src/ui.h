// Minimal REFramework menu using REFramework's exported cimgui (ig* functions), no ImGui dependency.
#pragma once

namespace ui {
struct Ig {
    bool (*CollapsingHeader)(const char*, int);
    bool (*Checkbox)(const char*, bool*);
    bool (*Combo)(const char*, int*, const char* const*, int, int);
    void (*TextDisabled)(const char*, ...);
    void (*SetNextItemWidth)(float);
};

Ig g_ig{};
bool g_tried = false, g_ready = false;

template <class F>
bool Get(HMODULE m, F& fn, const char* name) {
    fn = reinterpret_cast<F>(GetProcAddress(m, name));
    if (!fn) Log("UI: missing %s", name);
    return fn != nullptr;
}

bool Load(void* refwModule) {
    if (g_tried) return g_ready;
    g_tried = true;
    auto m = static_cast<HMODULE>(refwModule);
    if (!m) m = GetModuleHandleW(L"dinput8.dll");
    if (!m) { Log("UI: REFramework module not found"); return false; }
    bool ok = true;
    ok &= Get(m, g_ig.CollapsingHeader, "igCollapsingHeader_TreeNodeFlags");
    ok &= Get(m, g_ig.Checkbox, "igCheckbox");
    ok &= Get(m, g_ig.Combo, "igCombo_Str_arr");
    ok &= Get(m, g_ig.TextDisabled, "igTextDisabled");
    ok &= Get(m, g_ig.SetNextItemWidth, "igSetNextItemWidth");
    g_ready = ok;
    if (ok) Log("UI: REFramework menu ready");
    return ok;
}

void Draw(void* refwModule, void (*saveFn)()) {
    if (!Load(refwModule)) return;
    if (!g_ig.CollapsingHeader("RE4Nv", 0)) return;

    bool dlssOn = dlss::enabled.load();
    if (g_ig.Checkbox("DLSS Upscaling (F9)", &dlssOn)) {
        if (dlssOn) dlss::forceReset = true;
        dlss::enabled = dlssOn;
        Log("Menu: DLSS %s", dlssOn ? "on" : "off");
        if (saveFn) saveFn();
    }

    int resIdx = res::wanted.load() + 1;  // 0=Game setting (-1), 1=Native (0), ... 5=Ultra Performance (4)
    if (resIdx < 0 || resIdx > 5) resIdx = 0;
    static const char* const kResModes[] = {"Game setting", "Native (DLAA)", "Quality", "Balanced", "Performance", "Ultra Performance"};
    g_ig.SetNextItemWidth(160.0f);
    if (g_ig.Combo("Resolution Scale", &resIdx, kResModes, 6, -1)) {
        res::wanted = resIdx - 1;
        Log("Menu: Resolution Scale -> %s", res::Name(resIdx - 1));
        if (saveFn) saveFn();
    }

    int reflexMode = reflex::mode.load();
    static const char* const kReflexModes[] = {"Off", "On", "On + Boost"};
    g_ig.SetNextItemWidth(160.0f);
    if (g_ig.Combo("Reflex", &reflexMode, kReflexModes, 3, -1)) {
        reflex::mode = reflexMode;
        Log("Menu: Reflex %s", reflex::ModeName(reflexMode));
        if (saveFn) saveFn();
    }

    const UINT rw = dlss::lastRw.load(), rh = dlss::lastRh.load(), ow = dlss::lastOw.load(), oh = dlss::lastOh.load();
    if (rw && ow) g_ig.TextDisabled("Upscale: %ux%u -> %ux%u", rw, rh, ow, oh);
    g_ig.TextDisabled("Reflex: %s (sleeps: %llu)", reflex::Status().c_str(),
                      static_cast<unsigned long long>(reflex::sleepCalls.load()));
}
}  // namespace ui
