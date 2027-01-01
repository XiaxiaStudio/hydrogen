#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// User-configurable compiler behavior. Every field is optional so the four
// layers (global config, project hydrogen.toml [compiler], environment, CLI)
// can be merged by "highest defined layer wins" without losing the source of
// the effective value.
struct CompilerSettings {
    std::optional<std::string> lang;            // en | zh-CN
    std::optional<std::string> color;           // auto | always | never
    std::optional<std::string> defaultTarget;   // auto | aarch64-linux | x86_64-linux | x86_64-windows
    std::optional<std::string> messageFormat;   // human | json

    bool empty() const;
};

struct SettingInfo {
    std::string key;
    std::string value;
    std::string source;  // cli | env | project | global | default
};

// Canonical setting keys in display order.
const std::vector<std::string>& settingKeys();
std::string settingDefaultValue(const std::string& key);
bool normalizeSettingValue(const std::string& key, const std::string& raw,
                           std::string& normalized, std::string& error);
bool applySetting(CompilerSettings& settings, const std::string& key,
                  const std::string& raw, std::string& error);
bool canonicalSettingKey(const std::string& raw, std::string& canonical);
void clearSetting(CompilerSettings& settings, const std::string& key);

// User-wide config file (config.toml). HYDROGEN_CONFIG overrides its path.
std::filesystem::path globalConfigPath();
bool loadGlobalSettings(CompilerSettings& out, std::string& error);
bool saveGlobalSettings(const CompilerSettings& settings, std::string& error);

// Environment variables: HYDROGEN_LANG / HYDROGEN_COLOR /
// HYDROGEN_DEFAULT_TARGET / HYDROGEN_MESSAGE_FORMAT.
CompilerSettings loadEnvSettings(std::string& error);

// Runtime resolution. Precedence: cli > env > project > global > default.
void setGlobalSettings(const CompilerSettings& settings);
void setProjectSettings(const CompilerSettings& settings);
void setEnvSettings(const CompilerSettings& settings);
void setCliSettings(const CompilerSettings& settings);
CompilerSettings effectiveSettings();
std::string effectiveSettingValue(const std::string& key);
std::vector<SettingInfo> effectiveSettingList();
void applyEffectiveSettings();
