// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(SettingsException);

class ConfigFile;
class FileSystem;

struct ResourcePackInfo
{
    string Name {};
    string ConfigDir {};
    vector<string> InputDirs {};
    vector<string> InputFiles {};
    vector<string> IncludePatterns {};
    vector<string> ExcludePatterns {};
    bool ServerOnly {};
    bool ClientOnly {};
    bool MapperOnly {};
    vector<string> Bakers {};
};

struct SubConfigInfo
{
    string Name {};
    string ConfigDir {};
    map<string, string> Settings {};
};

struct BaseSettings
{
public:
    BaseSettings() = default;
    BaseSettings(const BaseSettings&) = delete;
    BaseSettings(BaseSettings&&) noexcept = default;
    auto operator=(const BaseSettings&) -> BaseSettings& = delete;
    auto operator=(BaseSettings&&) noexcept -> BaseSettings& = delete;

    [[nodiscard]] auto GetResourcePacks() const -> const_span<ResourcePackInfo>;
    [[nodiscard]] auto GetServerResourcePacks() const -> vector<string>;
    [[nodiscard]] auto GetClientResourcePacks() const -> vector<string>;
    [[nodiscard]] auto GetMapperResourcePacks() const -> vector<string>;
    [[nodiscard]] auto GetResourcePackDeclarations() const -> string;
    [[nodiscard]] auto GetSubConfigs() const noexcept -> const_span<SubConfigInfo> { return _subConfigs; }
    [[nodiscard]] auto GetAppliedConfigs() const -> const_span<string> { return _appliedConfigs; }
    [[nodiscard]] auto GetResourceConfigContent() const noexcept -> const optional<string>& { return _resourceConfigContent; }
    [[nodiscard]] auto FindSettingValue(string_view name) const -> nptr<const string>;

protected:
    vector<ResourcePackInfo> _resourcePacks {};
    vector<SubConfigInfo> _subConfigs {};
    vector<string> _appliedConfigs {};
    unordered_set<string> _appliedSettings {};
    map<string, string> _settingValues {};
    optional<string> _resourceConfigContent {};
};

// A group owns its settings as a nested aggregate named after it, so a setting is addressed as Settings.Group.Name
// and two groups may share a short name
#define SETTING_GROUP(group, ...) \
    struct group##Settings : __VA_ARGS__ \
    { \
        group##Settings() = default; \
        group##Settings(const group##Settings&) = delete; \
        group##Settings(group##Settings&&) noexcept = default; \
        auto operator=(const group##Settings&) -> group##Settings& = delete; \
        auto operator=(group##Settings&&) noexcept -> group##Settings& = delete; \
        struct group##Group \
        {
#define SETTING_GROUP_END(group) \
    } \
    group {}; \
    }
#define SETTING(type, group, name, ...) \
    const type name \
    { \
    }
#include "Settings.inc"

// Scripts change custom settings while other threads read them, so a value leaves this class only as a copy
class CustomSettings final
{
public:
    CustomSettings() = default;
    CustomSettings(const CustomSettings&) = delete;
    CustomSettings(CustomSettings&& other) noexcept;
    auto operator=(const CustomSettings&) -> CustomSettings& = delete;
    auto operator=(CustomSettings&&) noexcept -> CustomSettings& = delete;
    ~CustomSettings() = default;

    [[nodiscard]] auto Find(string_view name) const -> optional<any_t>;
    [[nodiscard]] auto GetAll() const -> unordered_map<string, any_t>;
    [[nodiscard]] auto IsEmpty() const -> bool;
    // Moves after every change, so a value that was read after it is at least as new as this generation
    [[nodiscard]] auto GetGeneration() const noexcept -> uint64_t { return _generation; }

    void Set(string_view name, any_t value);
    void Assign(unordered_map<string, any_t> values);

private:
    mutable shared_mutex _locker {};
    unordered_map<string, any_t> _values FO_TSA_GUARDED_BY(_locker) {};
    std::atomic<uint64_t> _generation {};
};

struct GlobalSettings : virtual ClientSettings, virtual ServerSettings, virtual MapperSettings, virtual BakingSettings, virtual BaseSettings
{
public:
    explicit GlobalSettings(bool baking_mode);
    GlobalSettings(const GlobalSettings&) = delete;
    GlobalSettings(GlobalSettings&&) noexcept = default;
    auto operator=(const GlobalSettings&) -> GlobalSettings& = delete;
    auto operator=(GlobalSettings&&) noexcept -> GlobalSettings& = delete;
    ~GlobalSettings() = default;

    [[nodiscard]] auto GetCustomSetting(string_view name) const -> any_t;
    [[nodiscard]] auto FindCustomSetting(string_view name) const -> optional<any_t>;
    [[nodiscard]] auto GetCustomSettingsGeneration() const noexcept -> uint64_t { return _customSettings.GetGeneration(); }
    [[nodiscard]] auto GetCommandLineArgs() const -> CommandLineArgs;
    [[nodiscard]] auto GetLocalConfigCachePath() const noexcept -> const optional<string>& { return _localConfigCachePath; }
    [[nodiscard]] auto GetPackagedRuntimeName() const noexcept -> const string& { return _packagedRuntimeName; }
    [[nodiscard]] auto HasEngineSettingsChanges(const GlobalSettings& other) const -> bool;
    [[nodiscard]] auto HasCompleteConfig() const noexcept -> bool { return _setupState == SetupState::Complete; }
    // Names matching DataBase.Storage, ServerNetwork.UpdateManifestSigningKey or Common.SecretSettingTokens, case-insensitively
    [[nodiscard]] auto IsSecretSettingName(string_view name) const -> bool;
    // Current text of every engine and custom setting, with secret values replaced by ***
    [[nodiscard]] auto CollectSettingTexts() const -> map<string, string>;
    // Words a choice setting accepts, empty for a setting that is not a choice; an empty value of a choice means its default
    [[nodiscard]] static auto GetSettingWords(string_view name) noexcept -> const_span<string_view>;
    // Where the value of a setting that no person may write comes from, empty for any other setting
    [[nodiscard]] static auto GetReadOnlySettingSource(string_view name) noexcept -> string_view;
    // What to write instead of a retired setting, empty for any other name
    [[nodiscard]] static auto GetRetiredSettingAdvice(string_view name) noexcept -> string_view;

    void SetupConfigAtPath(string_view config_name, string_view config_dir);
    void SetupInternalConfig();
    void SetupResourceConfig(string_view content);
    void SetupDefaultSettings();
    void ApplyConfigFile(ConfigFile& config, string_view config_dir);
    // Applies the options a player saved on this machine: what the current program does not accept is skipped with a warning
    void ApplyLocalConfig(ConfigFile& config);
    // An installed client is started by its player, so there an argument that it does not accept is skipped with a warning
    void ApplyCommandLine(CommandLineArgs args, bool installed_client = false);
    void ApplyGameSettings(const GlobalSettings& other);
    void ApplyStartupOverrides(const GlobalSettings& source);
    void ApplySubConfigSection(string_view name);
    void ApplyAutoSettings(string_view packaged_runtime_name);
    void ApplyWritableRoot(string_view root);
    void SetLocalConfigCachePath(string path);
    void CopyFrom(const GlobalSettings& other);
    // These two set the settings up before other threads read them
    void SetSettingValue(string_view name, string_view value);
    void SetCustomSetting(string_view name, any_t value);
    // These two serve running scripts on any thread
    auto GetRuntimeSetting(const string& name) const -> string;
    void SetRuntimeSetting(const string& name, const string& value);
    auto Save() const -> map<string, string>;

private:
    enum class SetupState : uint8_t
    {
        Fresh,
        Initialized,
        Complete,
    };

    void VerifyFreshSettings() const;
    void SetWrittenValue(const string& setting_name, const string& setting_value, string_view config_dir);
    void SetValue(const string& setting_name, const string& setting_value, string_view config_dir = "");
    // Applies a value that a player wrote, maybe for another version or machine; false when this build does not accept it
    auto TrySetPlayerValue(string_view name, string_view value) -> bool;
    void AddResourcePacks(const vector<ptr<map<string_view, string_view>>>& res_packs, string_view config_dir);
    void AddSubConfigs(const vector<ptr<map<string_view, string_view>>>& sub_configs, string_view config_dir);
    void ApplyIgnoreInputDirs();

    // Why a person may not write a setting under this name, empty when he may
    static auto DescribeNameRefusal(string_view name) -> string;
    static void VerifyNameIsNotRetired(string_view name);

    bool _bakingMode {};
    SetupState _setupState {SetupState::Fresh};
    vector<ResourcePackInfo> _declaredResourcePacks {};
    CustomSettings _customSettings {};
    string _packagedRuntimeName {};
    vector<string> _commandLineArgs {};
    optional<string> _localConfigCachePath {};
    vector<pair<string, string>> _startupOverrides {};
};

auto ReadInternalConfigValue(string_view name) -> string;
auto ReadResourceConfig(const FileSystem& resources, bool required) -> optional<string>;
auto ReadLocalConfig(const GlobalSettings& settings) -> optional<string>;
void PreserveLocalConfig(const GlobalSettings& previous, const GlobalSettings& updated);
auto ResolveSettingValue(string_view name, const string& value, string_view config_dir, bool baking_mode) -> optional<string>;
auto GetEmbeddedConfigDir() -> string;

// Typed read of one builtin numeric or bool setting, so the managed bridge skips the format/parse round trip.
// Settings are immutable, so there is no write half; exactly one Read* member is set, by the declared type
struct NumericSettingAccess
{
    bool (*ReadBool)(ptr<const GlobalSettings>) {};
    int64_t (*ReadSigned)(ptr<const GlobalSettings>) {};
    uint64_t (*ReadUnsigned)(ptr<const GlobalSettings>) {};
    float64_t (*ReadFloat)(ptr<const GlobalSettings>) {};
};

auto SplitSettingPath(string_view setting_name) -> vector<string>;
auto FindNumericSettingAccess(string_view name) -> nptr<const NumericSettingAccess>;

FO_END_NAMESPACE
