#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

#include <nlohmann/json.hpp>

#include <android/log.h>
#include <dlfcn.h>

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr const char* kModuleId = "Mouse Click Buttons";
constexpr const char* kLeftButtonId = "mouse_click.left.button";
constexpr const char* kRightButtonId = "mouse_click.right.button";
constexpr const char* kEngineName = "libminecraftpe.so";
constexpr const char* kLogTag = "MouseClickMod";

using NormalTickFn = void (*)(void*);
NormalTickFn g_tickOriginal = nullptr;

struct MenuSettings {
    bool enabled = true;
    bool showButton = true;
    int leftKeybind = 0;   // 0 = unassigned, 1..512 = assigned key code
    int rightKeybind = 0;  // 0 = unassigned, 1..512 = assigned key code
};

std::filesystem::path g_configPath;
std::mutex g_configMutex;
std::mutex g_menuMutex;

std::atomic<bool> g_enabled{true};
std::atomic<bool> g_showButton{true};
std::atomic<int> g_leftKeybind{0};
std::atomic<int> g_rightKeybind{0};
std::atomic<bool> g_ready{false};

std::atomic<bool> g_leftHeld{false};
std::atomic<bool> g_rightHeld{false};
std::atomic<bool> g_leftTapQueued{false};
std::atomic<bool> g_rightTapQueued{false};

std::string g_modId;
bool g_moduleRegistered = false;
bool g_buttonsRegistered = false;

void logMessage(int priority, const char* format, ...) {
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    __android_log_print(priority, kLogTag, "%s", message);
}

bool parseKeyCode(const std::string& text, int& outKey) {
    if (text.empty()) return false;
    int parsed = 0;
    const auto res = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (res.ec != std::errc() || res.ptr != text.data() + text.size() ||
        parsed < 0 || parsed > 512) {
        return false;
    }
    outKey = parsed;
    return true;
}

MenuSettings currentSettings() {
    return {
        g_enabled.load(std::memory_order_acquire),
        g_showButton.load(std::memory_order_acquire),
        g_leftKeybind.load(std::memory_order_acquire),
        g_rightKeybind.load(std::memory_order_acquire),
    };
}

void applySettings(const MenuSettings& s) {
    g_enabled.store(s.enabled, std::memory_order_release);
    g_showButton.store(s.showButton, std::memory_order_release);
    g_leftKeybind.store(s.leftKeybind, std::memory_order_release);
    g_rightKeybind.store(s.rightKeybind, std::memory_order_release);
    if (!s.enabled) {
        g_leftHeld.store(false, std::memory_order_release);
        g_rightHeld.store(false, std::memory_order_release);
    }
}

bool saveConfigToDisk() {
    std::lock_guard lock(g_configMutex);
    if (g_configPath.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(g_configPath.parent_path(), ec);
    if (ec) return false;

    const auto tmp = g_configPath.parent_path() / "config.json.tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        const auto s = currentSettings();
        const nlohmann::json j = {
            {"enabled", s.enabled},
            {"showButton", s.showButton},
            {"leftKeybind", s.leftKeybind},
            {"rightKeybind", s.rightKeybind},
        };
        out << j.dump(2) << '\n';
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, g_configPath, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

void loadConfigFromDisk() {
    MenuSettings s;
    std::error_code ec;
    const bool existed = !g_configPath.empty() && std::filesystem::exists(g_configPath, ec);
    if (existed) {
        try {
            std::ifstream in(g_configPath);
            if (!in) throw std::runtime_error("cannot open config.json");
            const auto j = nlohmann::json::parse(in, nullptr, true, true);
            if (j.contains("enabled")) s.enabled = j.at("enabled").get<bool>();
            if (j.contains("showButton")) s.showButton = j.at("showButton").get<bool>();
            if (j.contains("leftKeybind")) {
                const int k = j.at("leftKeybind").get<int>();
                if (k >= 0 && k <= 512) s.leftKeybind = k;
            }
            if (j.contains("rightKeybind")) {
                const int k = j.at("rightKeybind").get<int>();
                if (k >= 0 && k <= 512) s.rightKeybind = k;
            }
        } catch (const std::exception& ex) {
            logMessage(ANDROID_LOG_WARN, "Config reset due to invalid json: %s", ex.what());
        }
    }
    applySettings(s);
    if (!g_configPath.empty() && !existed) saveConfigToDisk();
}

// Call this helper from your key-press / key-release hook when a key code arrives.
void onAssignedKeyInput(int keyCode, bool isDown) {
    if (keyCode <= 0 || !g_enabled.load(std::memory_order_acquire)) return;

    const int leftKey = g_leftKeybind.load(std::memory_order_acquire);
    const int rightKey = g_rightKeybind.load(std::memory_order_acquire);

    if (leftKey > 0 && keyCode == leftKey) {
        if (isDown) {
            g_leftHeld.store(true, std::memory_order_release);
            g_leftTapQueued.store(true, std::memory_order_release);
        } else {
            g_leftHeld.store(false, std::memory_order_release);
        }
    }
    if (rightKey > 0 && keyCode == rightKey) {
        if (isDown) {
            g_rightHeld.store(true, std::memory_order_release);
            g_rightTapQueued.store(true, std::memory_order_release);
        } else {
            g_rightHeld.store(false, std::memory_order_release);
        }
    }
}

void syncButtonsVisibility();

void onModuleToggle(std::string_view moduleId, bool enabled) {
    if (moduleId != kModuleId) return;
    g_enabled.store(enabled, std::memory_order_release);
    if (!enabled) {
        g_leftHeld.store(false, std::memory_order_release);
        g_rightHeld.store(false, std::memory_order_release);
    }
    saveConfigToDisk();
}

void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
    if (moduleId != kModuleId) return;
    if (key == "showButton") {
        if (value != "true" && value != "false") return;
        g_showButton.store(value == "true", std::memory_order_release);
        saveConfigToDisk();
        syncButtonsVisibility();
    } else if (key == "leftKeybind") {
        int keyCode = 0;
        if (!parseKeyCode(std::string(value), keyCode)) return;
        g_leftKeybind.store(keyCode, std::memory_order_release);
        saveConfigToDisk();
        logMessage(ANDROID_LOG_INFO, "Left click keybind set to %d", keyCode);
    } else if (key == "rightKeybind") {
        int keyCode = 0;
        if (!parseKeyCode(std::string(value), keyCode)) return;
        g_rightKeybind.store(keyCode, std::memory_order_release);
        saveConfigToDisk();
        logMessage(ANDROID_LOG_INFO, "Right click keybind set to %d", keyCode);
    }
}

// TODO: Replace with real libminecraftpe.so attack / use-item calls for your target version.
void performLeftClickAction(void* /*player*/, bool /*held*/) {}
void performRightClickAction(void* /*player*/, bool /*held*/) {}

void processClickActions(void* player) {
    if (!player || !g_enabled.load(std::memory_order_acquire)) return;

    const bool leftTap = g_leftTapQueued.exchange(false, std::memory_order_acq_rel);
    const bool rightTap = g_rightTapQueued.exchange(false, std::memory_order_acq_rel);
    const bool leftHeld = g_leftHeld.load(std::memory_order_acquire);
    const bool rightHeld = g_rightHeld.load(std::memory_order_acquire);

    if (leftTap || leftHeld) performLeftClickAction(player, leftHeld);
    if (rightTap || rightHeld) performRightClickAction(player, rightHeld);
}

void tickDetour(void* player) {
    if (g_tickOriginal) g_tickOriginal(player);
    if (g_ready.load(std::memory_order_acquire) &&
        g_enabled.load(std::memory_order_acquire)) {
        processClickActions(player);
    }
}

pl::modmenu::ButtonInfo makeClickButton(const char* buttonId, const char* label, bool isLeft) {
    pl::modmenu::ButtonInfo info;
    info.buttonId = buttonId;
    info.moduleId = kModuleId;
    info.displayName = label;
    info.modId = g_modId;
    info.behavior = pl::modmenu::ButtonBehavior::Hold;
    info.defaultVisible = g_showButton.load(std::memory_order_acquire);
    info.normalBgColor = 1;
    info.activeBgColor = 1;
    info.borderColor = 1;
    info.widthScale = 1.0f;
    info.heightScale = 1.0f;
    info.hideLabelWhenIconPresent = false;
    info.onEvent = [isLeft](std::string_view, pl::modmenu::ButtonEvent event, float) {
        if (!g_enabled.load(std::memory_order_acquire)) return;
        if (event == pl::modmenu::ButtonEvent::Down) {
            if (isLeft) {
                g_leftHeld.store(true, std::memory_order_release);
                g_leftTapQueued.store(true, std::memory_order_release);
            } else {
                g_rightHeld.store(true, std::memory_order_release);
                g_rightTapQueued.store(true, std::memory_order_release);
            }
        } else if (event == pl::modmenu::ButtonEvent::Click) {
            if (isLeft) g_leftTapQueued.store(true, std::memory_order_release);
            else g_rightTapQueued.store(true, std::memory_order_release);
        } else {
            if (isLeft) g_leftHeld.store(false, std::memory_order_release);
            else g_rightHeld.store(false, std::memory_order_release);
        }
    };
    return info;
}

void syncButtonsVisibility() {
    std::lock_guard lock(g_menuMutex);
    const bool show = g_showButton.load(std::memory_order_acquire);
    if (!show) {
        if (g_buttonsRegistered) {
            pl::modmenu::unregisterButton(kLeftButtonId);
            pl::modmenu::unregisterButton(kRightButtonId);
            g_buttonsRegistered = false;
        }
        return;
    }
    if (g_buttonsRegistered) return;
    const bool leftOk = pl::modmenu::registerButton(makeClickButton(kLeftButtonId, "LMB", true));
    const bool rightOk = pl::modmenu::registerButton(makeClickButton(kRightButtonId, "RMB", false));
    g_buttonsRegistered = leftOk || rightOk;
}

class MouseClickMod {
public:
    static MouseClickMod& instance() {
        static MouseClickMod mod;
        return mod;
    }

    bool load(pl::mod::ModContext& ctx) {
        g_modId = std::string(ctx.getModId());
        g_configPath = std::filesystem::path("/sdcard/Android/data") /
                       "com.mojang.minecraftpe" / "files" / "games" / "com.mojang" /
                       "levilamina" / g_modId / "config.json";
        loadConfigFromDisk();
        g_ready.store(false, std::memory_order_release);
        m_stop.store(false, std::memory_order_release);

        pl::modmenu::ModuleInfo modInfo;
        modInfo.moduleId = kModuleId;
        modInfo.displayName = kModuleId;
        modInfo.modId = g_modId;
        modInfo.onToggle = onModuleToggle;
        modInfo.onConfigChanged = onConfigChanged;
        g_moduleRegistered = pl::modmenu::registerModule(modInfo);
        syncButtonsVisibility();

        m_worker = std::thread(&MouseClickMod::attachWorker, this);
        return true;
    }

    bool disable(pl::mod::ModContext&) {
        shutdown();
        return true;
    }

    bool unload(pl::mod::ModContext&) {
        shutdown();
        return true;
    }

private:
    void attachWorker() {
        bool mapped = false;
        for (int waited = 0; waited < 60000 && !m_stop.load(std::memory_order_acquire);
             waited += 100) {
            void* engine = dlopen(kEngineName, RTLD_NOW | RTLD_NOLOAD);
            if (engine) {
                dlclose(engine);
                mapped = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!mapped || m_stop.load(std::memory_order_acquire)) return;

        constexpr const char* kTickSig =
                "? ? ? FC ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 ? ? ? D1 54 D0 3B D5 F3 03 00 AA ? ? ? F9 ? ? ? F8 ? ? ? 39";
        const std::vector<std::string> sigs{kTickSig};
        const auto resolved = pl::memory::resolveSignatures(sigs, kEngineName);
        const auto it = resolved.find(kTickSig);
        if (it == resolved.end() || it->second == 0) {
            logMessage(ANDROID_LOG_ERROR, "NormalTick signature not found");
            return;
        }

        m_tickHook = pl::memory::HookHandle(reinterpret_cast<void*>(it->second),
                                            reinterpret_cast<void*>(tickDetour),
                                            reinterpret_cast<void**>(&g_tickOriginal));
        if (m_tickHook.installed() && g_tickOriginal) {
            g_ready.store(true, std::memory_order_release);
            logMessage(ANDROID_LOG_INFO, "MouseClickMod attached");
        }
    }

    void shutdown() {
        g_enabled.store(false, std::memory_order_release);
        g_ready.store(false, std::memory_order_release);
        g_leftHeld.store(false, std::memory_order_release);
        g_rightHeld.store(false, std::memory_order_release);
        m_stop.store(true, std::memory_order_release);
        if (m_worker.joinable()) m_worker.join();
        m_tickHook.reset();
        g_tickOriginal = nullptr;
        {
            std::lock_guard lock(g_menuMutex);
            if (g_buttonsRegistered) {
                pl::modmenu::unregisterButton(kLeftButtonId);
                pl::modmenu::unregisterButton(kRightButtonId);
                g_buttonsRegistered = false;
            }
        }
        if (g_moduleRegistered) {
            pl::modmenu::unregisterModule(kModuleId);
            g_moduleRegistered = false;
        }
    }

    std::atomic<bool> m_stop{false};
    std::thread m_worker;
    pl::memory::HookHandle m_tickHook;
};

} // namespace

PL_REGISTER_MOD(MouseClickMod, MouseClickMod::instance())
