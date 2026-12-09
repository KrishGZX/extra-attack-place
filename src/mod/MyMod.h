#pragma once

#include <atomic>
#include <optional>
#include <string_view>

#include <pl/Mod.hpp>
#include <pl/Input.hpp>
#include <pl/Config.hpp>

#include "mod/Config.h"

namespace extra_attack_place {

class ExtraAttackPlaceMod {
public:
    static ExtraAttackPlaceMod& instance();

    ExtraAttackPlaceMod() = default;

    bool load();
    bool enable();
    bool disable();
    bool unload();

private:
    ModConfig mConfig{};

    std::optional<pl::config::ConfigFile<ModConfig>> mConfigFile;

    std::atomic<bool> mEnabled{false};
    std::atomic<int> mAttackKey{152};
    std::atomic<int> mPlaceKey{153};

    bool registerMenu();
    void saveConfig();

    bool handleKeyInput(const pl::input::KeyEvent& event);

    void performPlace();

    static bool onInput(const pl::input::KeyEvent& event);

    static void onMenuToggle(
        std::string_view moduleId,
        bool enabled
    );

    static void onMenuConfigChanged(
        std::string_view moduleId,
        std::string_view key,
        std::string_view value
    );
};

}
