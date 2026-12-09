
#include "mod/MyMod.h"

#include <pl/ModMenu.hpp>
#include <pl/Input.hpp>

#include <android/log.h>

#include <cstdlib>
#include <string>

namespace extra_attack_place {

namespace {

constexpr const char* TAG = "ExtraAttackPlace";

constexpr const char* MODULE_ID = "extra_attack_place.main";

constexpr int NUMPAD_8 = 152;
constexpr int NUMPAD_9 = 153;

void logInfo(const char* message) {
    __android_log_print(ANDROID_LOG_INFO, TAG, "%s", message);
}

}

// --------------------------------------------------
// Singleton
// --------------------------------------------------

ExtraAttackPlaceMod& ExtraAttackPlaceMod::instance() {
    static ExtraAttackPlaceMod mod;
    return mod;
}

// --------------------------------------------------
// Constructor
// --------------------------------------------------

ExtraAttackPlaceMod::ExtraAttackPlaceMod()
    : mSelf(*ll::mod::NativeMod::current()) {

    mAttackKey.store(NUMPAD_8);
    mPlaceKey.store(NUMPAD_9);
}

// --------------------------------------------------
// Load
// --------------------------------------------------

bool ExtraAttackPlaceMod::load() {
    logInfo("Extra Attack & Place loading");

    registerMenu();

    pl::input::registerKeyCallback(
        &ExtraAttackPlaceMod::onInput
    );

    return true;
}

// --------------------------------------------------
// Enable
// --------------------------------------------------

bool ExtraAttackPlaceMod::enable() {
    mEnabled.store(true);

    pl::modmenu::setModuleEnabled(
        MODULE_ID,
        true
    );

    logInfo("Mod enabled");

    return true;
}

// --------------------------------------------------
// Disable
// --------------------------------------------------

bool ExtraAttackPlaceMod::disable() {
    mEnabled.store(false);

    pl::modmenu::setModuleEnabled(
        MODULE_ID,
        false
    );

    logInfo("Mod disabled");

    return true;
}

// --------------------------------------------------
// Unload
// --------------------------------------------------

bool ExtraAttackPlaceMod::unload() {
    mEnabled.store(false);

    pl::modmenu::unregisterModule(MODULE_ID);

    logInfo("Mod unloaded");

    return true;
}

// --------------------------------------------------
// Mod Menu
// --------------------------------------------------

bool ExtraAttackPlaceMod::registerMenu() {

    pl::modmenu::ModuleBuilder builder(
        MODULE_ID,
        "Extra Attack & Place"
    );

    builder
        .description("Keyboard keybind settings")
        .modId("extra_attack_place")
        .defaultEnabled(true)

        .config(
            "attackKey",
            "Attack Key",
            pl::modmenu::ConfigType::Keybind,
            std::to_string(NUMPAD_8)
        )

        .config(
            "placeKey",
            "Place / Use Key",
            pl::modmenu::ConfigType::Keybind,
            std::to_string(NUMPAD_9)
        )

        .onToggle(onMenuToggle)
        .onConfigChanged(onMenuConfigChanged)
        .onKeybind(
            [](std::string_view moduleId,
               std::string_view key,
               bool isDown) {

                if (moduleId != MODULE_ID || !isDown)
                    return;

                if (key == "placeKey") {
                    ExtraAttackPlaceMod::instance()
                        .performPlace();
                }

                // Attack execution intentionally omitted.
            }
        );

    return builder.registerModule();
}

// --------------------------------------------------
// Keyboard Input
// --------------------------------------------------

bool ExtraAttackPlaceMod::onInput(
    const pl::input::KeyEvent& event
) {
    return ExtraAttackPlaceMod::instance()
        .handleKeyInput(event);
}

bool ExtraAttackPlaceMod::handleKeyInput(
    const pl::input::KeyEvent& event
) {
    if (!mEnabled.load() || !event.isKeyDown)
        return false;

    if (event.keyCode == mPlaceKey.load()) {
        performPlace();
        return true;
    }

    // Numpad 8 is reserved for Attack.
    // Attack execution intentionally omitted.

    return false;
}

// --------------------------------------------------
// Place / Use
// --------------------------------------------------

void ExtraAttackPlaceMod::performPlace() {
    if (!mEnabled.load())
        return;

    logInfo("Place key pressed");
}

// --------------------------------------------------
// Config
// --------------------------------------------------

void ExtraAttackPlaceMod::saveConfig() {
    // Config persistence will be connected separately.
}

void ExtraAttackPlaceMod::onMenuToggle(
    std::string_view moduleId,
    bool enabled
) {
    if (moduleId != MODULE_ID)
        return;

    if (enabled)
        ExtraAttackPlaceMod::instance().enable();
    else
        ExtraAttackPlaceMod::instance().disable();
}

void ExtraAttackPlaceMod::onMenuConfigChanged(
    std::string_view moduleId,
    std::string_view key,
    std::string_view value
) {
    if (moduleId != MODULE_ID)
        return;

    try {
        const int keyCode = std::stoi(std::string(value));

        auto& mod = ExtraAttackPlaceMod::instance();

        if (key == "attackKey") {
            mod.mAttackKey.store(keyCode);
        }
        else if (key == "placeKey") {
            mod.mPlaceKey.store(keyCode);
        }

        mod.saveConfig();
    }
    catch (...) {
        logInfo("Invalid keybind value");
    }
}

}
