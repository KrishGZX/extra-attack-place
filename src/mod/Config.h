#pragma once

#include <string>
#include <string_view>

#include <pl/Config.hpp>

namespace clange_me {

struct ModConfig {
    int version = 1;
    bool enabled = true;
    bool showButton = true;
    int leftKeybind = 0;   // 0 = unassigned, 1..512 = key code
    int rightKeybind = 0;  // 0 = unassigned, 1..512 = key code
    std::string message = "Hello from clange_me";
};

nlohmann::json makeDefaultConfigJson();
nlohmann::json makeConfigSchemaJson();

} // namespace clange_me

template <> struct pl::config::Schema<clange_me::ModConfig> {
    static constexpr std::string_view title = "Clange Me Config";
    static constexpr std::string_view description = {};

    static constexpr FieldSchema field(std::string_view name) {
        if (name == "version")
            return {.title = "Version", .readOnly = true};
        if (name == "enabled")
            return {.title = "Enabled", .description = "Turns clange_me behavior on or off."};
        if (name == "showButton")
            return {.title = "Show Buttons", .description = "Shows or hides on-screen LMB and RMB buttons."};
        if (name == "leftKeybind")
            return {.title = "Left Click Keybind", .description = "Key code (0-512) assigned to Left Click."};
        if (name == "rightKeybind")
            return {.title = "Right Click Keybind", .description = "Key code (0-512) assigned to Right Click."};
        if (name == "message")
            return {.title = "Message", .description = "Message written when the mod is enabled."};
        return {};
    }
};
