
#pragma once

#include <string_view>

#include <pl/Config.hpp>

namespace extra_attack_place {

struct ModConfig {
    int version = 1;

    bool enabled = true;

    int attackKey = 0;
    int placeKey = 0;
};

} // namespace extra_attack_place

template <>
struct pl::config::Schema<extra_attack_place::ModConfig> {
    static constexpr std::string_view title =
        "Extra Attack & Place";

    static constexpr std::string_view description =
        "Keyboard settings for Attack and Place actions.";

    static constexpr pl::config::FieldSchema field(
        std::string_view name
    ) {
        if (name == "version") {
            return {
                .title = "Config Version",
                .readOnly = true
            };
        }

        if (name == "enabled") {
            return {
                .title = "Enabled",
                .description = "Enable or disable the mod."
            };
        }

        if (name == "attackKey") {
            return {
                .title = "Attack Key",
                .description = "Keyboard key assigned to Attack."
            };
        }

        if (name == "placeKey") {
            return {
                .title = "Place Key",
                .description = "Keyboard key assigned to Place."
            };
        }

        return {};
    }
};
