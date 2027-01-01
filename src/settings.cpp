#include "settings.hpp"
#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {

std::string trimCopy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lowerCopy(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string canonicalKey(const std::string& raw, bool& ok) {
    std::string k = lowerCopy(trimCopy(raw));
    if (k == "default_target") k = "default-target";
    if (k == "message_format") k = "message-format";
    ok = (k == "lang" || k == "color" || k == "default-target" || k == "message-format");
    return k;
}

std::string stripComment(const std::string& line) {
    char quote = 0;
    bool escape = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (quote) {
            if (quote == '"' && escape) {
                escape = false;
            } else if (quote == '"' && c == '\\') {
                escape = true;
            } else if (c == quote) {
                quote = 0;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '#') {
            return line.substr(0, i);
        }
    }
    return line;
}

// Parse a TOML-like string value: "..." or '...'. Values used by settings are
// plain ASCII tokens, but basic escapes are accepted in double-quoted strings.
bool parseStringValue(const std::string& raw, std::string& out, std::string& error) {
    std::string v = trimCopy(raw);
    if (v.empty()) {
        error = "missing string value";
        return false;
    }
    if (v.size() < 2 || (v.front() != '"' && v.front() != '\'') || v.back() != v.front()) {
        error = "expected a quoted string value";
        return false;
    }
    char q = v.front();
    if (q == '\'') {
        out = v.substr(1, v.size() - 2);
        return true;
    }
    out.clear();
    for (size_t i = 1; i + 1 < v.size(); ++i) {
        char c = v[i];
        if (c == '\\' && i + 2 < v.size()) {
            char n = v[++i];
            switch (n) {
                case 'n': out.push_back('\n'); break;
                case 't': out.push_back('\t'); break;
                case 'r': out.push_back('\r'); break;
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                default:
                    error = "unsupported escape sequence in string value";
                    return false;
            }
        } else if (c == '"') {
            error = "unexpected quote in string value";
            return false;
        } else {
            out.push_back(c);
        }
    }
    return true;
}

CompilerSettings g_globalSettings;
CompilerSettings g_projectSettings;
CompilerSettings g_envSettings;
CompilerSettings g_cliSettings;

std::string pickValue(const CompilerSettings& s, const std::string& key) {
    if (key == "lang") return s.lang.value_or("");
    if (key == "color") return s.color.value_or("");
    if (key == "default-target") return s.defaultTarget.value_or("");
    if (key == "message-format") return s.messageFormat.value_or("");
    return "";
}

void assignValue(CompilerSettings& s, const std::string& key, const std::string& value) {
    if (key == "lang") s.lang = value;
    else if (key == "color") s.color = value;
    else if (key == "default-target") s.defaultTarget = value;
    else if (key == "message-format") s.messageFormat = value;
}

}  // namespace

bool CompilerSettings::empty() const {
    return !lang && !color && !defaultTarget && !messageFormat;
}

const std::vector<std::string>& settingKeys() {
    static const std::vector<std::string> keys = {
        "lang", "color", "default-target", "message-format"};
    return keys;
}

std::string settingDefaultValue(const std::string& key) {
    if (key == "lang") return "en";
    if (key == "color") return "auto";
    if (key == "default-target") return "auto";
    if (key == "message-format") return "human";
    return "";
}

bool normalizeSettingValue(const std::string& rawKey, const std::string& raw,
                           std::string& normalized, std::string& error) {
    error.clear();
    bool keyOk = false;
    std::string key = canonicalKey(rawKey, keyOk);
    if (!keyOk) {
        error = "unknown setting '" + trimCopy(rawKey) + "' (expected lang, color, default-target, or message-format)";
        return false;
    }
    std::string v = lowerCopy(trimCopy(raw));
    if (v.empty()) {
        error = "missing value for setting '" + key + "'";
        return false;
    }
    if (key == "lang") {
        if (v == "en" || v == "en-us" || v == "en_us") {
            normalized = "en";
            return true;
        }
        if (v == "zh" || v == "zh-cn" || v == "zh_cn" || v == "zh-hans" ||
            v == "cn" || v == "chinese" || v == "中文" || v == "简体中文") {
            normalized = "zh-CN";
            return true;
        }
        error = "invalid value '" + trimCopy(raw) +
                "' for setting 'lang' (expected en or zh-CN)";
        return false;
    }
    if (key == "color") {
        if (v == "auto" || v == "always" || v == "never") {
            normalized = v;
            return true;
        }
        error = "invalid value '" + trimCopy(raw) +
                "' for setting 'color' (expected auto, always, or never)";
        return false;
    }
    if (key == "default-target") {
        if (v == "auto" || v == "host") normalized = "auto";
        else if (v == "aarch64" || v == "arm64" || v == "aarch64-linux") normalized = "aarch64-linux";
        else if (v == "x86_64" || v == "x86-64" || v == "x64" || v == "x86_64-linux")
            normalized = "x86_64-linux";
        else if (v == "x86_64-windows" || v == "x86-64-windows" || v == "x64-windows" || v == "win64")
            normalized = "x86_64-windows";
        else {
            error = "invalid value '" + trimCopy(raw) +
                    "' for setting 'default-target' (expected auto, aarch64-linux, "
                    "x86_64-linux, or x86_64-windows)";
            return false;
        }
        return true;
    }
    if (key == "message-format") {
        if (v == "human" || v == "json") {
            normalized = v;
            return true;
        }
        error = "invalid value '" + trimCopy(raw) +
                "' for setting 'message-format' (expected human or json)";
        return false;
    }
    error = "unknown setting '" + trimCopy(rawKey) + "'";
    return false;
}

bool canonicalSettingKey(const std::string& raw, std::string& canonical) {
    bool ok = false;
    canonical = canonicalKey(raw, ok);
    return ok;
}

void clearSetting(CompilerSettings& settings, const std::string& key) {
    if (key == "lang") settings.lang.reset();
    else if (key == "color") settings.color.reset();
    else if (key == "default-target") settings.defaultTarget.reset();
    else if (key == "message-format") settings.messageFormat.reset();
}

bool applySetting(CompilerSettings& settings, const std::string& key,
                  const std::string& raw, std::string& error) {
    bool keyOk = false;
    std::string canon = canonicalKey(key, keyOk);
    if (!keyOk) {
        error = "unknown setting '" + trimCopy(key) +
                "' (expected lang, color, default-target, or message-format)";
        return false;
    }
    std::string normalized;
    if (!normalizeSettingValue(canon, raw, normalized, error)) return false;
    assignValue(settings, canon, normalized);
    return true;
}

fs::path globalConfigPath() {
    const char* overridePath = std::getenv("HYDROGEN_CONFIG");
    if (overridePath && *overridePath) return fs::path(overridePath);
#if defined(_WIN32)
    const char* appdata = std::getenv("APPDATA");
    if (appdata && *appdata) return fs::path(appdata) / "hydrogen" / "config.toml";
    const char* profile = std::getenv("USERPROFILE");
    if (profile && *profile) return fs::path(profile) / ".config" / "hydrogen" / "config.toml";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return fs::path(xdg) / "hydrogen" / "config.toml";
    const char* home = std::getenv("HOME");
    if (home && *home) return fs::path(home) / ".config" / "hydrogen" / "config.toml";
#endif
    return fs::current_path() / ".hydrogen-config.toml";
}

bool loadGlobalSettings(CompilerSettings& out, std::string& error) {
    out = CompilerSettings{};
    error.clear();
    fs::path path = globalConfigPath();
    std::error_code ec;
    if (!fs::exists(path, ec)) return true;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open config file: " + path.string();
        return false;
    }
    std::string line;
    std::string section;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string clean = trimCopy(stripComment(line));
        if (clean.empty()) continue;
        if (clean.front() == '[') {
            if (clean.size() < 3 || clean.back() != ']') {
                error = path.string() + ":" + std::to_string(lineNo) + ": malformed section header";
                return false;
            }
            section = trimCopy(clean.substr(1, clean.size() - 2));
            if (section != "compiler") {
                error = path.string() + ":" + std::to_string(lineNo) + ": unknown section '[" +
                        section + "]' (expected [compiler])";
                return false;
            }
            continue;
        }
        size_t eq = clean.find('=');
        if (eq == std::string::npos) {
            error = path.string() + ":" + std::to_string(lineNo) + ": expected 'key = \"value\"'";
            return false;
        }
        std::string key = trimCopy(clean.substr(0, eq));
        std::string rawValue = trimCopy(clean.substr(eq + 1));
        std::string value;
        std::string parseErr;
        if (!parseStringValue(rawValue, value, parseErr)) {
            error = path.string() + ":" + std::to_string(lineNo) + ": " + parseErr;
            return false;
        }
        std::string setErr;
        if (!applySetting(out, key, value, setErr)) {
            error = path.string() + ":" + std::to_string(lineNo) + ": " + setErr;
            return false;
        }
    }
    return true;
}

bool saveGlobalSettings(const CompilerSettings& settings, std::string& error) {
    error.clear();
    fs::path path = globalConfigPath();
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    if (ec) {
        error = "cannot create config directory '" + path.parent_path().string() + "': " + ec.message();
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot write config file: " + path.string();
        return false;
    }
    out << "# Hydrogen compiler settings (written by `hydrogen config`).\n";
    out << "# Priority: --flag > environment > hydrogen.toml [compiler] > this file > defaults.\n";
    for (const auto& key : settingKeys()) {
        std::string value = pickValue(settings, key);
        if (!value.empty()) out << key << " = \"" << value << "\"\n";
    }
    if (!out) {
        error = "failed to write config file: " + path.string();
        return false;
    }
    return true;
}

CompilerSettings loadEnvSettings(std::string& error) {
    error.clear();
    CompilerSettings out;
    struct EnvVar { const char* env; const char* key; };
    static const EnvVar vars[] = {
        {"HYDROGEN_LANG", "lang"},
        {"HYDROGEN_COLOR", "color"},
        {"HYDROGEN_DEFAULT_TARGET", "default-target"},
        {"HYDROGEN_MESSAGE_FORMAT", "message-format"},
    };
    for (const auto& v : vars) {
        const char* raw = std::getenv(v.env);
        if (!raw || !*raw) continue;
        std::string setErr;
        if (!applySetting(out, v.key, raw, setErr)) {
            error = std::string(v.env) + ": " + setErr;
            return CompilerSettings{};
        }
    }
    return out;
}

void setGlobalSettings(const CompilerSettings& settings) { g_globalSettings = settings; }
void setProjectSettings(const CompilerSettings& settings) { g_projectSettings = settings; }
void setEnvSettings(const CompilerSettings& settings) { g_envSettings = settings; }
void setCliSettings(const CompilerSettings& settings) { g_cliSettings = settings; }

CompilerSettings effectiveSettings() {
    CompilerSettings out;
    // Lowest priority first; later assignments overwrite earlier ones.
    out = g_globalSettings;
    for (const auto& key : settingKeys()) {
        std::string v = pickValue(g_projectSettings, key);
        if (!v.empty()) assignValue(out, key, v);
    }
    for (const auto& key : settingKeys()) {
        std::string v = pickValue(g_envSettings, key);
        if (!v.empty()) assignValue(out, key, v);
    }
    for (const auto& key : settingKeys()) {
        std::string v = pickValue(g_cliSettings, key);
        if (!v.empty()) assignValue(out, key, v);
    }
    return out;
}

std::string effectiveSettingValue(const std::string& key) {
    bool keyOk = false;
    std::string canon = canonicalKey(key, keyOk);
    if (!keyOk) return "";
    CompilerSettings e = effectiveSettings();
    std::string v = pickValue(e, canon);
    return v.empty() ? settingDefaultValue(canon) : v;
}

std::vector<SettingInfo> effectiveSettingList() {
    std::vector<SettingInfo> rows;
    for (const auto& key : settingKeys()) {
        SettingInfo info;
        info.key = key;
        std::string v;
        const char* source = "default";
        v = pickValue(g_cliSettings, key);
        if (!v.empty()) source = "cli";
        if (v.empty()) { v = pickValue(g_envSettings, key); if (!v.empty()) source = "env"; }
        if (v.empty()) { v = pickValue(g_projectSettings, key); if (!v.empty()) source = "project"; }
        if (v.empty()) { v = pickValue(g_globalSettings, key); if (!v.empty()) source = "global"; }
        if (v.empty()) { v = settingDefaultValue(key); source = "default"; }
        info.value = v;
        info.source = source;
        rows.push_back(info);
    }
    return rows;
}

void applyEffectiveSettings() {
    CompilerSettings e = effectiveSettings();
    setDiagnosticLanguage(e.lang.value_or("en"));
    setDiagnosticColor(e.color.value_or("auto"));
    setDiagnosticFormat(e.messageFormat.value_or("human"));
}
