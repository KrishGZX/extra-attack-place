#include "mod/MyMod.h"

#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Signature.hpp>

#include <android/log.h>
#include <dlfcn.h>

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace clange_me {

namespace {

constexpr const char* kModuleId = "Mouse Click Buttons";
constexpr const char* kLeftButtonId = "mouse_click.left.button";
constexpr const char* kRightButtonId = "mouse_click.right.button";
constexpr const char* kEngineName = "libminecraftpe.so";
constexpr const char* kLogTag = "MouseClickMod";

using NormalTickFn = void (*)(void*);
NormalTickFn g_tickOriginal = nullptr;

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

std::atomic<bool> g_stopWorker{false};
std::thread g_worker;
pl::memory::HookHandle g_tickHook;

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

// Call this from your key-press / key-release hook when a key code arrives.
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
    logMessage(ANDROID_LOG_INFO, "Module toggled: %s -> %d", kModuleId, enabled ? 1 : 0);
}

void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
    if (moduleId != kModuleId) return;
    if (key == "showButton") {
        if (value != "true" && value != "false") return;
        g_showButton.store(value == "true", std::memory_order_release);
        syncButtonsVisibility();
    } else if (key == "leftKeybind") {
        int keyCode = 0;
        if (!parseKeyCode(std::string(value), keyCode)) return;
        g_leftKeybind.store(keyCode, std::memory_order_release);
        logMessage(ANDROID_LOG_INFO, "Left click keybind set to %d", keyCode);
    } else if (key == "rightKeybind") {
        int keyCode = 0;
        if (!parseKeyCode(std::string(value), keyCode)) return;
        g_rightKeybind.store(keyCode, std::memory_order_release);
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
    pl::modmenu::ButtonInfo info{};
    info.buttonId = buttonId ? buttonId : "";
    info.moduleId = kModuleId;
    info.displayName = label ? label : "";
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
    try {
        if (!show) {
            if (g_buttonsRegistered) {
                pl::modmenu::unregisterButton(kLeftButtonId);
                pl::modmenu::unregisterButton(kRightButtonId);
                g_buttonsRegistered = false;
            }
            return;
        }
        if (g_buttonsRegistered) return;

        logMessage(ANDROID_LOG_INFO, "Registering LMB/RMB buttons...");
        const bool leftOk = pl::modmenu::registerButton(makeClickButton(kLeftButtonId, "LMB", true));
        const bool rightOk = pl::modmenu::registerButton(makeClickButton(kRightButtonId, "RMB", false));
        g_buttonsRegistered = leftOk || rightOk;
        logMessage(ANDROID_LOG_INFO, "Buttons registered: left=%d right=%d", leftOk ? 1 : 0,
                   rightOk ? 1 : 0);
    } catch (const std::exception& e) {
        logMessage(ANDROID_LOG_ERROR, "syncButtonsVisibility exception: %s", e.what());
        g_buttonsRegistered = false;
    } catch (...) {
        logMessage(ANDROID_LOG_ERROR, "syncButtonsVisibility unknown exception");
        g_buttonsRegistered = false;
    }
}

void attachWorker() {
    logMessage(ANDROID_LOG_INFO, "attachWorker started");
    bool mapped = false;
    for (int waited = 0; waited < 60000 && !g_stopWorker.load(std::memory_order_acquire);
         waited += 100) {
        void* engine = dlopen(kEngineName, RTLD_NOW | RTLD_NOLOAD);
        if (engine) {
            mapped = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!mapped || g_stopWorker.load(std::memory_order_acquire)) {
        logMessage(ANDROID_LOG_WARN, "attachWorker exited before engine map or stop requested");
        return;
    }

    constexpr const char* kTickSig =
            "? ? ? FC ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 ? ? ? D1 54 D0 3B D5 F3 03 00 AA ? ? ? F9 ? ? ? F8 ? ? ? 39";
    const std::vector<std::string> sigs{kTickSig};
    const auto resolved = pl::memory::resolveSignatures(sigs, kEngineName);
    const auto it = resolved.find(kTickSig);
    if (it == resolved.end() || it->second == 0) {
        logMessage(ANDROID_LOG_ERROR, "NormalTick signature not found");
        return;
    }

    g_tickHook = pl::memory::HookHandle(reinterpret_cast<void*>(it->second),
                                        reinterpret_cast<void*>(tickDetour),
                                        reinterpret_cast<void**>(&g_tickOriginal));
    if (g_tickHook.installed() && g_tickOriginal) {
        g_ready.store(true, std::memory_order_release);
        logMessage(ANDROID_LOG_INFO, "ClangeMeMod attached");
    } else {
        logMessage(ANDROID_LOG_ERROR, "Failed to install tick hook");
    }
}

void stopAll() {
    g_enabled.store(false, std::memory_order_release);
    g_ready.store(false, std::memory_order_release);
    g_leftHeld.store(false, std::memory_order_release);
    g_rightHeld.store(false, std::memory_order_release);
    g_stopWorker.store(true, std::memory_order_release);
    if (g_worker.joinable()) {
        if (g_worker.get_id() == std::this_thread::get_id()) {
            g_worker.detach();
        } else {
            g_worker.join();
        }
    }
    g_tickHook.reset();
    g_tickOriginal = nullptr;
    try {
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
    } catch (...) {
        logMessage(ANDROID_LOG_ERROR, "Exception during stopAll cleanup");
    }
}

} // namespace

ClangeMeMod& ClangeMeMod::instance() {
    static ClangeMeMod mod;
    return mod;
}

ClangeMeMod::ClangeMeMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool ClangeMeMod::load() {
    logMessage(ANDROID_LOG_INFO, "ClangeMeMod::load");
    if (mConfigFile.has_value()) {
        (void)mConfigFile->load();
    }
    g_enabled.store(mConfig.enabled, std::memory_order_release);
    g_showButton.store(mConfig.showButton, std::memory_order_release);
    if (mConfig.leftKeybind >= 0 && mConfig.leftKeybind <= 512) {
        g_leftKeybind.store(mConfig.leftKeybind, std::memory_order_release);
    }
    if (mConfig.rightKeybind >= 0 && mConfig.rightKeybind <= 512) {
        g_rightKeybind.store(mConfig.rightKeybind, std::memory_order_release);
    }
    return true;
}

bool ClangeMeMod::enable() {
    logMessage(ANDROID_LOG_INFO, "ClangeMeMod::enable");
    g_enabled.store(true, std::memory_order_release);
    g_ready.store(false, std::memory_order_release);
    g_stopWorker.store(false, std::memory_order_release);

    try {
        pl::modmenu::ModuleInfo modInfo{};
        modInfo.moduleId = kModuleId;
        modInfo.displayName = kModuleId;
        modInfo.onToggle = onModuleToggle;
        modInfo.onConfigChanged = onConfigChanged;
        logMessage(ANDROID_LOG_INFO, "Calling registerModule...");
        g_moduleRegistered = pl::modmenu::registerModule(modInfo);
        logMessage(ANDROID_LOG_INFO, "registerModule result: %d", g_moduleRegistered ? 1 : 0);
    } catch (const std::exception& e) {
        logMessage(ANDROID_LOG_ERROR, "registerModule exception: %s", e.what());
        g_moduleRegistered = false;
    } catch (...) {
        logMessage(ANDROID_LOG_ERROR, "registerModule unknown exception");
        g_moduleRegistered = false;
    }

    syncButtonsVisibility();

    if (!g_worker.joinable()) {
        g_worker = std::thread(attachWorker);
    }
    return true;
}

bool ClangeMeMod::disable() {
    logMessage(ANDROID_LOG_INFO, "ClangeMeMod::disable");
    stopAll();
    return true;
}

bool ClangeMeMod::unload() {
    logMessage(ANDROID_LOG_INFO, "ClangeMeMod::unload");
    stopAll();
    return true;
}

} // namespace clange_me
