// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "AnyData.h"
#include "Application.h"
#include "CacheStorage.h"
#include "ConfigFile.h"
#include "DiskFileSystem.h"
#include "ResourcePack.h"
#include "Settings.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

static auto MakeTempSettingsDir(string_view name) -> string
{
    auto base {std::filesystem::temp_directory_path() / std::format("lf_{}_{}", name, std::chrono::steady_clock::now().time_since_epoch().count())};
    return fs::path_to_string(base);
}

static auto ReadTestResourceConfig(const GlobalSettings& settings, bool required) -> optional<string>
{
    FileSystem metadata_source {};

    if (settings.Common.Packaged) {
        AddClientPackSource(metadata_source, settings, METADATA_PACK_NAME, !required);
    }
    else {
        metadata_source.AddPackSource(false, settings.Baking.BakeOutput, METADATA_PACK_NAME, !required);
    }

    return ReadResourceConfig(metadata_source, required);
}

// Lines the action writes to the log, only the warnings on request
static auto CollectLog(const function<void()>& action, bool only_warnings = false) -> vector<string>
{
    vector<string> lines {};
    logging::set_callback("settings_test_log", [&lines, only_warnings](logging::type type, string_view message, nptr<const stack_trace::catched_data>) {
        if (!only_warnings || type == logging::type::warning) {
            lines.emplace_back(message);
        }
    });
    auto remove_callback {scope_exit([]() noexcept { logging::set_callback("settings_test_log", nullptr); })};

    action();

    return lines;
}

static auto HasLogText(const vector<string>& lines, string_view text) -> bool
{
    return std::ranges::any_of(lines, [text](const string& line) { return line.find(text) != string::npos; });
}

TEST_CASE("SettingPathParsing")
{
    CHECK(SplitSettingPath("Android.GradleDependency.Sample") == (vector<string> {"Android", "GradleDependency", "Sample"}));
    CHECK(SplitSettingPath("A_B.A.B") == (vector<string> {"A_B", "A", "B"}));
    CHECK(SplitSettingPath("Ungrouped") == (vector<string> {"Ungrouped"}));

    for (string_view name : {"", ".Name", "Name.", "Domain..Name", ".", "Domain...Name"}) {
        CAPTURE(name);
        CHECK_THROWS_AS(SplitSettingPath(name), SettingsException);
    }
}

TEST_CASE("CommandLineArgsSettingLookup")
{
    SECTION("SettingNameNormalizationMatchesTheSettingsParser")
    {
        vector<string> values {"lf_tests", "--Audio.MixRate ", "-1"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyCommandLine(args);

        CHECK(settings.Audio.MixRate == -1);
        CHECK(args.GetSettingValue(SettingNames::Audio_MixRate) == "-1");
    }

    SECTION("LastOccurrenceAndExplicitText")
    {
        vector<string> values {"lf_tests", "--Probe.Mode", "False", "-Probe.Mode", "True", "--Probe.Number", "-1", "--Probe.Empty", "", "--Probe.Text", " C:\\path\\\"quoted\" "};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};

        CHECK(args.GetSettingValue("Probe.Mode") == "True");
        CHECK(args.GetSettingValue("Probe.Number") == "-1");
        CHECK(args.GetSettingValue("Probe.Empty") == "");
        CHECK(args.GetSettingValue("Probe.Text") == " C:\\path\\\"quoted\" ");
        CHECK_FALSE(args.GetSettingValue("Probe"));
        CHECK_FALSE(args.GetSettingValue("probe.Mode"));
        CHECK_FALSE(args.GetSettingValue("--Probe.Mode"));
    }

    SECTION("ImplicitValuesBeforeAnotherOptionAndAtEnd")
    {
        vector<string> values {"lf_tests", "--Probe.Flag", "--Probe.Other", "value", "-Probe.Last"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};

        CHECK(args.GetSettingValue("Probe.Flag") == "1");
        CHECK(args.GetSettingValue("Probe.Other") == "value");
        CHECK(args.GetSettingValue("Probe.Last") == "1");
        CHECK_FALSE(args.GetSettingValue("Probe.Absent"));
        CHECK_FALSE(CommandLineArgs {}.GetSettingValue("Probe.Flag"));
    }

    SECTION("EarlyBooleanMatchesFinalCommandLineOverride")
    {
        vector<string> values {"lf_tests", "--Common.NonInteractive", "False", "-Common.NonInteractive"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyCommandLine(args);

        CHECK(args.GetSettingValue(SettingNames::Common_NonInteractive) == "1");
        CHECK(settings.Common.NonInteractive);
        CHECK(strvex(args.GetSettingValue(SettingNames::Common_NonInteractive).value_or("0")).to_bool() == settings.Common.NonInteractive);
    }

    SECTION("ExplicitOnlyPolicySkipsValuelessOccurrences")
    {
        // A bare flag after an explicit path must not answer the explicit-only getter: the earlier
        // value is the one the caller asked for, while the ordinary policy still takes the last entry
        vector<string> values {"lf_tests", "--ClientLibPath", "old.dll", "--ClientLibPath"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};

        CHECK(args.GetSettingValue(CommandLineSettings::ClientLibPath, std::nullopt) == "old.dll");
        CHECK(args.GetSettingValue(CommandLineSettings::ClientLibPath) == "1");

        vector<string> empty_values {"lf_tests", "--ClientLibPath", ""};
        vector<CommandLineArg> empty_argv {};

        for (string& value : empty_values) {
            empty_argv.emplace_back(value.data());
        }

        CommandLineArgs empty_args {empty_argv};

        CHECK(empty_args.GetSettingValue(CommandLineSettings::ClientLibPath, std::nullopt) == "");
        CHECK(empty_args.GetSettingValue(CommandLineSettings::ClientLibPath) == "");
    }

    SECTION("GetSettingsKeepsOrderDuplicatesAndValueKinds")
    {
        vector<string> values {"lf_tests", "--ApplySubConfig", "First", "--ApplySubConfig", "Second", "--Probe.Flag", "--Probe.Next", "", "--Probe.Raw", " C:\\path\\\"quoted\" "};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};

        vector<CommandLineSetting> sub_configs {args.GetSettings(CommandLineSettings::ApplySubConfig)};

        REQUIRE(sub_configs.size() == 2);
        CHECK(sub_configs[0].Name == CommandLineSettings::ApplySubConfig);
        CHECK(sub_configs[0].Value == "First");
        CHECK(sub_configs[1].Name == CommandLineSettings::ApplySubConfig);
        CHECK(sub_configs[1].Value == "Second");

        // The whole enumeration keeps every distinct entry in command-line order, with raw borrowed
        // values and implicit flags told apart from explicit empty strings
        vector<CommandLineSetting> all {args.GetSettings()};

        REQUIRE(all.size() == 5);
        CHECK(all[0].Name == CommandLineSettings::ApplySubConfig);
        CHECK(all[0].Value == "First");
        CHECK(all[1].Name == CommandLineSettings::ApplySubConfig);
        CHECK(all[1].Value == "Second");
        CHECK(all[2].Name == "Probe.Flag");
        CHECK_FALSE(all[2].Value.has_value());
        CHECK(all[3].Name == "Probe.Next");
        REQUIRE(all[3].Value.has_value());
        CHECK(all[3].Value->empty());
        CHECK(all[4].Name == "Probe.Raw");
        CHECK(all[4].Value == " C:\\path\\\"quoted\" ");

        CHECK(args.GetSettings("probe").empty());
        CHECK(args.GetSettings("--ApplySubConfig").empty());
    }

    SECTION("FlagPresenceMatchesWholeOptionNames")
    {
        vector<string> values {"lf_tests", "--Probe.Path", "C:\\tmp\\--server-service-start", "--server-service-delete-extra", "--fork", "False"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CommandLineArgs args {argv};

        CHECK_FALSE(args.GetSettingValue(CommandLineSettings::ServerServiceStart).has_value());
        CHECK_FALSE(args.GetSettingValue(CommandLineSettings::ServerServiceDelete).has_value());
        CHECK(args.GetSettingValue(CommandLineSettings::Fork).has_value());
        CHECK(args.GetSettingValue(CommandLineSettings::Fork) == "False");
    }
}

TEST_CASE("Settings")
{
    SECTION("ServerAdmissionDefaultsBoundUnauthenticatedSessions")
    {
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();

        CHECK(settings.ServerNetwork.InactivityTimeoutMs == 60000);
        CHECK(settings.ServerNetwork.HandshakeTimeoutMs == 15000);
        CHECK(settings.ServerNetwork.LoginTimeoutMs == 300000);
        CHECK(settings.ServerNetwork.MaxConnections == 1000);
        CHECK(settings.ServerNetwork.MaxPreLoginConnections == 100);
        CHECK(settings.ServerNetwork.MaxPlayers == 900);
        CHECK(settings.ServerNetwork.NewConnectionRatePerSec == 20);
    }

    SECTION("ProjectDayCurvesAreNotEngineSettings")
    {
        GlobalSettings settings {false};

        for (string name : {"View.GlobalDayColorTime", "View.GlobalDayColor"}) {
            CAPTURE(name);
            CHECK_NOTHROW(settings.SetRuntimeSetting(name, "project-owned"));
            CHECK(settings.GetCustomSetting(name) == "project-owned");
        }
    }

    SECTION("GetResourcePacksThrowsWhenNothingApplied")
    {
        GlobalSettings settings {false};

        CHECK_THROWS_AS(settings.GetResourcePacks(), SettingsException);
    }

    SECTION("SubConfigMultiParentMergesLeftToRight")
    {
        GlobalSettings settings {false};
        ConfigFile config {"[SubConfig]\n"
                           "Name = BaseA\n"
                           "OnlyA = fromA\n"
                           "Shared = fromA\n"
                           "[SubConfig]\n"
                           "Name = BaseB\n"
                           "OnlyB = fromB\n"
                           "Shared = fromB\n"
                           "[SubConfig]\n"
                           "Name = Mixed\n"
                           "Parent = BaseA BaseB\n"
                           "Own = child\n"};

        settings.ApplyConfigFile(config, "cfg");
        settings.ApplySubConfigSection("Mixed");

        // Multiple parents merge (not replace): both parents' unique keys survive, later parents
        // override earlier ones on shared keys, and the child's own settings sit on top
        CHECK(settings.GetCustomSetting("OnlyA") == "fromA");
        CHECK(settings.GetCustomSetting("OnlyB") == "fromB");
        CHECK(settings.GetCustomSetting("Shared") == "fromB");
        CHECK(settings.GetCustomSetting("Own") == "child");
    }

    SECTION("ApplyConfigFileParsesSubConfigsAndResourcePacks")
    {
        GlobalSettings settings {false};
        ConfigFile config {"UnknownSetting = root\n"
                           "[SubConfig]\n"
                           "Name = Base\n"
                           "Shared = parent\n"
                           "Mode = base\n"
                           "[SubConfig]\n"
                           "Name = Child\n"
                           "Parent = Base\n"
                           "Mode = child\n"
                           "Leaf = extra\n"
                           "[ResourcePack]\n"
                           "Name = CommonPack\n"
                           "InputDirs = dirA dirB\n"
                           "InputFiles = fileA fileB\n"
                           "IncludePatterns = **/*.fos *.fos\n"
                           "ExcludePatterns = **/Generated/** **/_*\n"
                           "Bakers = BakerA BakerB\n"
                           "[ResourcePack]\n"
                           "Name = ServerPack\n"
                           "InputDirs = server_dir\n"
                           "ServerOnly = true\n"};

        settings.ApplyConfigFile(config, "cfg");

        CHECK(settings.GetCustomSetting("UnknownSetting") == "root");
        REQUIRE(settings.GetSubConfigs().size() == 2);
        CHECK(settings.GetSubConfigs()[0].Name == "Base");
        CHECK(settings.GetSubConfigs()[1].Name == "Child");

        settings.ApplySubConfigSection("Child");
        CHECK(settings.GetCustomSetting("Shared") == "parent");
        CHECK(settings.GetCustomSetting("Mode") == "child");
        CHECK(settings.GetCustomSetting("Leaf") == "extra");

        auto packs {settings.GetResourcePacks()};
        REQUIRE(packs.size() == 2);
        CHECK(packs[0].Name == "CommonPack");
        REQUIRE(packs[0].InputDirs.size() == 2);
        CHECK(packs[0].InputDirs[0] == strex("cfg").combine_path("dirA").str());
        CHECK(packs[0].InputDirs[1] == strex("cfg").combine_path("dirB").str());
        REQUIRE(packs[0].InputFiles.size() == 2);
        CHECK(packs[0].InputFiles[0] == strex("cfg").combine_path("fileA").str());
        CHECK(packs[0].InputFiles[1] == strex("cfg").combine_path("fileB").str());
        REQUIRE(packs[0].IncludePatterns.size() == 2);
        CHECK(packs[0].IncludePatterns[0] == "**/*.fos");
        CHECK(packs[0].IncludePatterns[1] == "*.fos");
        REQUIRE(packs[0].ExcludePatterns.size() == 2);
        CHECK(packs[0].ExcludePatterns[0] == "**/Generated/**");
        CHECK(packs[0].ExcludePatterns[1] == "**/_*");
        REQUIRE(packs[0].Bakers.size() == 2);
        CHECK(packs[0].Bakers[0] == "BakerA");
        CHECK(packs[0].Bakers[1] == "BakerB");
        CHECK_FALSE(packs[0].ServerOnly);
        CHECK(packs[1].ServerOnly);
        CHECK_FALSE(packs[1].ClientOnly);
    }

    SECTION("IgnoreInputDirsFromASubConfigLeaveTheDirectoryOutOfEveryPack")
    {
        ConfigFile config {"[SubConfig]\n"
                           "Name = Shipping\n"
                           "Baking.IgnoreInputDirs = scripts/tests\n"
                           "[ResourcePack]\n"
                           "Name = ScriptPack\n"
                           "InputDirs = scripts scripts/tests\n"
                           "[ResourcePack]\n"
                           "Name = MetadataPack\n"
                           "InputDirs = scripts/tests scripts\n"
                           "[ResourcePack]\n"
                           "Name = ArtPack\n"
                           "InputDirs = art\n"};
        string scripts_dir {strex("cfg").combine_path("scripts").str()};
        string tests_dir {strex("cfg").combine_path("scripts/tests").str()};
        string art_dir {strex("cfg").combine_path("art").str()};

        GlobalSettings development {false};
        development.SetupDefaultSettings();
        development.ApplyConfigFile(config, "cfg");
        development.ApplyAutoSettings({});

        CHECK(development.GetResourcePacks()[0].InputDirs == vector<string> {scripts_dir, tests_dir});
        CHECK(development.GetResourcePacks()[1].InputDirs == vector<string> {tests_dir, scripts_dir});

        GlobalSettings shipping {false};
        shipping.SetupDefaultSettings();
        shipping.ApplyConfigFile(config, "cfg");
        shipping.ApplySubConfigSection("Shipping");

        // Applying twice matters: the second pass must not report the already left out directory as unknown
        shipping.ApplyAutoSettings({});
        shipping.ApplyAutoSettings({});

        REQUIRE(shipping.GetResourcePacks().size() == 3);
        CHECK(shipping.GetResourcePacks()[0].InputDirs == vector<string> {scripts_dir});
        CHECK(shipping.GetResourcePacks()[1].InputDirs == vector<string> {scripts_dir});
        CHECK(shipping.GetResourcePacks()[2].InputDirs == vector<string> {art_dir});
    }

    SECTION("PackDeclarationsWrittenForAPackagedConfigRestoreEveryPackList")
    {
        ConfigFile authored {"[SubConfig]\n"
                             "Name = Shipping\n"
                             "Baking.IgnoreInputDirs = scripts/tests\n"
                             "[ResourcePack]\n"
                             "Name = Scripts\n"
                             "InputDirs = scripts scripts/tests\n"
                             "[ResourcePack]\n"
                             "Name = ServerData\n"
                             "InputDirs = server\n"
                             "ServerOnly = True\n"
                             "[ResourcePack]\n"
                             "Name = Art\n"
                             "InputDirs = art\n"
                             "ClientOnly = True\n"
                             "[ResourcePack]\n"
                             "Name = MapperData\n"
                             "InputDirs = mapper\n"
                             "MapperOnly = True\n"};

        GlobalSettings baking {false};
        baking.SetupDefaultSettings();
        baking.ApplyConfigFile(authored, "cfg");
        baking.ApplySubConfigSection("Shipping");
        baking.ApplyAutoSettings({});

        // What a packaged application sees: the baked settings, the ignored inputs among them, then the pack sections
        ConfigFile baked {strex("Baking.IgnoreInputDirs=scripts/tests\n{}", baking.GetResourcePackDeclarations()).str()};
        GlobalSettings packaged {false};
        packaged.SetupDefaultSettings();
        packaged.ApplyConfigFile(baked, "");

        REQUIRE_NOTHROW(packaged.ApplyAutoSettings({}));
        CHECK(packaged.GetServerResourcePacks() == baking.GetServerResourcePacks());
        CHECK(packaged.GetClientResourcePacks() == baking.GetClientResourcePacks());
        CHECK(packaged.GetMapperResourcePacks() == baking.GetMapperResourcePacks());
        CHECK(packaged.GetServerResourcePacks() == vector<string> {"Scripts", "ServerData"});
        CHECK(packaged.GetClientResourcePacks() == vector<string> {"Scripts", "Art"});
        CHECK(packaged.GetMapperResourcePacks() == vector<string> {"MapperData"});
        CHECK(std::ranges::all_of(packaged.GetResourcePacks(), [](const ResourcePackInfo& pack) { return pack.InputDirs.empty(); }));
    }

    SECTION("IgnoredInputDirThatNoPackReadsIsRejected")
    {
        ConfigFile config {"[SubConfig]\n"
                           "Name = Misspelled\n"
                           "Baking.IgnoreInputDirs = scripts/test\n"
                           "[ResourcePack]\n"
                           "Name = ScriptPack\n"
                           "InputDirs = scripts scripts/tests\n"};

        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyConfigFile(config, "cfg");
        settings.ApplySubConfigSection("Misspelled");

        CHECK_THROWS_AS(settings.ApplyAutoSettings({}), SettingsException);
        CHECK(settings.GetResourcePacks()[0].InputDirs.size() == 2);
    }

    SECTION("ApplyCommandLineSetsCustomValuesAndImplicitFlags")
    {
        GlobalSettings settings {false};
        char arg0[] {"lf_tests"};
        char arg1[] {"--CustomCli"};
        char arg2[] {"123"};
        char arg3[] {"--FlagOnly"};
        vector<CommandLineArg> argv {arg0, arg1, arg2, arg3};

        settings.ApplyCommandLine(CommandLineArgs {argv});

        CHECK(settings.GetCustomSetting("CustomCli") == "123");
        CHECK(settings.GetCustomSetting("FlagOnly") == "1");
    }

    SECTION("CommandLineOptionIsADashBeforeASettingName")
    {
        CHECK(CommandLineArgs::IsOption("--Audio.MixRate"));
        CHECK(CommandLineArgs::IsOption("-ApplySubConfig"));
        CHECK(CommandLineArgs::IsOption("--custom"));

        CHECK_FALSE(CommandLineArgs::IsOption("-1"));
        CHECK_FALSE(CommandLineArgs::IsOption("-0.5"));
        CHECK_FALSE(CommandLineArgs::IsOption("-.5"));
        CHECK_FALSE(CommandLineArgs::IsOption("-5 5 10 10"));
        CHECK_FALSE(CommandLineArgs::IsOption("-"));
        CHECK_FALSE(CommandLineArgs::IsOption("--"));
        CHECK_FALSE(CommandLineArgs::IsOption(""));
        CHECK_FALSE(CommandLineArgs::IsOption("+Tag"));
        CHECK_FALSE(CommandLineArgs::IsOption("Value"));
    }

    SECTION("ApplyCommandLineKeepsNegativeValues")
    {
        // Read as the next option, a negative value would leave its setting at the implicit flag value 1 and
        // add a stray custom setting named after its digits
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();

        char arg0[] {"lf_tests"};
        char arg1[] {"--Render.FrameRateCap"};
        char arg2[] {"60"};
        char arg3[] {"--Audio.MixRate"};
        char arg4[] {"-1"};
        char arg5[] {"--Probe.Offset"};
        char arg6[] {"-0.5"};
        char arg7[] {"--Probe.Area"};
        char arg8[] {"-5 5 10 10"};
        char arg9[] {"--Probe.Flag"};
        vector<CommandLineArg> argv {arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, arg9};

        settings.ApplyCommandLine(CommandLineArgs {argv});

        CHECK(settings.Render.FrameRateCap == 60);
        CHECK(settings.Audio.MixRate == -1);
        CHECK(settings.GetCustomSetting("Probe.Offset") == "-0.5");
        CHECK(settings.GetCustomSetting("Probe.Area") == "-5 5 10 10");
        CHECK(settings.GetCustomSetting("Probe.Flag") == "1");
        CHECK_FALSE(settings.FindCustomSetting("1"));
        CHECK_FALSE(settings.FindCustomSetting("0.5"));
        CHECK_FALSE(settings.FindCustomSetting("5 5 10 10"));
    }

    SECTION("CommandLineArgsAcceptEmptyNativeArgv")
    {
        CommandLineArgs args {0, nullptr};

        CHECK(args.empty());
    }

    SECTION("ProgramArgsKeepTheArgumentsInUtf8")
    {
        char arg0[] {"lf_tests"};
        char arg1[] {"--Common.UserWritablePath"};
        char arg2[] {"\xD0\xA2\xD0\xB5\xD1\x81\xD1\x82"};
        char* argv[] {arg0, arg1, arg2};

        ProgramArgs program_args {3, argv};
        CommandLineArgs args {program_args.GetArgs()};

#if FO_WINDOWS
        // The console argv is not trusted there: the arguments come from the wide command line of this process
        REQUIRE_FALSE(args.empty());
        auto exe_path {platform::get_exe_path()};
        REQUIRE(exe_path.has_value());
        CHECK(strex(args.Get(0)).extract_file_name().erase_file_extension().lower().str() == strex(exe_path.value()).extract_file_name().erase_file_extension().lower().str());
#else
        REQUIRE(args.size() == 3);
        CHECK(args.Get(0) == "lf_tests");
        CHECK(args.Get(2) == "\xD0\xA2\xD0\xB5\xD1\x81\xD1\x82");
#endif
    }

    SECTION("ApplyCommandLineMasksSecretValuesInLog")
    {
        // Capture the "Set <name> to <value>" lines emitted by the logging pass
        string captured {};
        logging::set_callback("settings_secret_redaction_test", [&captured](logging::type, string_view message, nptr<const stack_trace::catched_data>) { captured += message; });
        auto remove_callback {scope_exit([]() noexcept { logging::set_callback("settings_secret_redaction_test", nullptr); })};

        GlobalSettings settings {false};
        // Real flow logs command-line overrides only after defaults (and the config) are applied, so the
        // Common.SecretSettingTokens list (default includes "token") is populated by then
        settings.SetupDefaultSettings();

        char arg0[] {"lf_tests"};
        char arg1[] {"--Probe.AccessToken"};
        char arg2[] {"super-secret-value"};
        char arg3[] {"--Common.GameName"};
        char arg4[] {"RedactionProbe"};
        char arg5[] {"--Common.SecretSettingTokens"};
        char arg6[] {"custom-only"};
        char arg7[] {"--DataBase.Storage"};
        char arg8[] {"Mongo mongodb://user:database-password-canary@database.invalid/test World"};
        char arg9[] {"--ServerNetwork.UpdateManifestSigningKey"};
        char arg10[] {"1:public-key:signing-seed-canary"};
        char* argv[] {arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, arg9, arg10};

        settings.ApplyCommandLine(CommandLineArgs {11, argv});

        // Token matches, the database connection and the signing key are masked even when this pass replaces the list
        CHECK(captured.find("Set Probe.AccessToken to ***") != string::npos);
        CHECK(captured.find("Set DataBase.Storage to ***") != string::npos);
        CHECK(captured.find("super-secret-value") == string::npos);
        CHECK(captured.find("Set ServerNetwork.UpdateManifestSigningKey to ***") != string::npos);
        CHECK(captured.find("database-password-canary") == string::npos);
        CHECK(captured.find("signing-seed-canary") == string::npos);

        // Non-secret values are logged verbatim, while every override is still applied
        CHECK(captured.find("Set Common.GameName to RedactionProbe") != string::npos);
        CHECK(settings.GetCustomSetting("Probe.AccessToken") == "super-secret-value");
        CHECK(settings.Common.GameName == "RedactionProbe");
        CHECK(settings.Common.SecretSettingTokens == vector<string> {"custom-only"});
        CHECK(settings.DataBase.Storage == arg8);
        CHECK(settings.ServerNetwork.UpdateManifestSigningKey == arg10);

        // The fixed names stay secret in any letter case, a longer name does not
        CHECK(settings.IsSecretSettingName("database.storage"));
        CHECK(settings.IsSecretSettingName("servernetwork.updatemanifestsigningkey"));
        CHECK_FALSE(settings.IsSecretSettingName("DataBase.StorageNote"));
    }

    SECTION("ApplyCommandLineAppendAccumulatesPerCall")
    {
        // '+'-prefixed overrides append, so applying one command line twice doubles the result — the hazard the
        // single-application flow exists to avoid
        GlobalSettings settings {false};
        char arg0[] {"lf_tests"};
        char arg1[] {"--Common.GameName"};
        char arg2[] {"+Tag"};
        char* argv[] {arg0, arg1, arg2};

        settings.ApplyCommandLine(CommandLineArgs {3, argv});
        CHECK(settings.Common.GameName == "Tag");

        // A second pass over the same object appends again — what the two-pass flow used to do
        settings.ApplyCommandLine(CommandLineArgs {3, argv});
        CHECK(settings.Common.GameName == "Tag Tag");
    }

    SECTION("StringSettingsKeepBackslashesAsWritten")
    {
        // Each path holds a sequence the AnyData coded-string grammar rewrites: \n, \r and a doubled backslash
        string unc_path {R"(\\server\share\none\runs\Baking)"};
        string drive_path {R"(C:\work\none\Baking)"};

        GlobalSettings from_command_line {false};
        from_command_line.SetupDefaultSettings();
        string path_arg {unc_path};
        std::array<char*, 3> argv {const_cast<char*>("app"), const_cast<char*>("--Baking.BakeOutput"), path_arg.data()};
        from_command_line.ApplyCommandLine(CommandLineArgs {numeric_cast<int32_t>(argv.size()), argv.data()});

        CHECK(from_command_line.Baking.BakeOutput == unc_path);

        GlobalSettings from_config {false};
        from_config.SetupDefaultSettings();
        ConfigFile config {strex("Baking.BakeOutput = {}\nManagedScript.Dirs = {}\t{}\n", drive_path, drive_path, unc_path).str()};
        from_config.ApplyConfigFile(config, "");

        CHECK(from_config.Baking.BakeOutput == drive_path);
        CHECK(from_config.ManagedScript.Dirs == vector<string> {drive_path, unc_path});
    }

    SECTION("StringSettingsSurviveTheBakedConfigRoundTrip")
    {
        // The config baker writes Save() as key=value lines that a packaged application parses back, so a value
        // rewritten on read would drift further with every bake
        string unc_path {R"(\\server\share\none\runs\Baking)"};

        GlobalSettings baking {true};
        baking.SetupDefaultSettings();
        ConfigFile authored {strex("Baking.BakeOutput = {}\nManagedScript.Dirs = {} Scripts\n", unc_path, unc_path).str()};
        baking.ApplyConfigFile(authored, "");
        auto saved {baking.Save()};

        GlobalSettings packaged {false};
        packaged.SetupDefaultSettings();
        ConfigFile baked {strex("Baking.BakeOutput={}\nManagedScript.Dirs={}\n", saved.at(string(SettingNames::Baking_BakeOutput)), saved.at(string(SettingNames::ManagedScript_Dirs))).str()};
        packaged.ApplyConfigFile(baked, "");

        CHECK(packaged.Baking.BakeOutput == unc_path);
        CHECK(packaged.ManagedScript.Dirs == vector<string> {unc_path, "Scripts"});
    }

    SECTION("SetupConfigAtPathResolvesFileVariables")
    {
        string temp_dir {MakeTempSettingsDir("settings_config")};
        bool removed_before {fs::remove_dir_tree(temp_dir)};
        ignore_unused(removed_before);

        REQUIRE(fs::write_file(strex(temp_dir).combine_path("payload.txt").str(), string_view {"  loaded value  "}));
        REQUIRE(fs::write_file(strex(temp_dir).combine_path("main.fomain").str(), string_view {"ExternalValue = $FILE{payload.txt}\n"}));

        GlobalSettings settings {false};
        settings.SetupConfigAtPath("main.fomain", temp_dir);

        CHECK(settings.GetAppliedConfigs().size() == 1);
        CHECK(settings.GetCustomSetting("ExternalValue") == "loaded value");

        CHECK(fs::remove_dir_tree(temp_dir));
    }

    SECTION("BakedConfigResolvesRelativeTargetFileFromExecutableDirectory")
    {
        string exe_dir {GetEmbeddedConfigDir()};
        REQUIRE_FALSE(exe_dir.empty());

        auto stamp {std::chrono::steady_clock::now().time_since_epoch().count()};
        string baked_dir_name {strex("lf_target_file_baked_{}", stamp).str()};
        string baked_dir {strex(exe_dir).combine_path(baked_dir_name).str()};
        string cli_dir_name {strex("lf_target_file_cli_{}", stamp).str()};
        string cli_dir {fs::path_to_string(std::filesystem::current_path() / fs::make_path(cli_dir_name))};
        string absolute_dir {MakeTempSettingsDir("target_file_absolute")};
        auto remove_probes {scope_exit([&]() noexcept {
            safe_call([&] {
                ignore_unused(fs::remove_dir_tree(baked_dir));
                ignore_unused(fs::remove_dir_tree(cli_dir));
                ignore_unused(fs::remove_dir_tree(absolute_dir));
            });
        })};

        REQUIRE(fs::create_directories(baked_dir));
        REQUIRE(fs::write_file(strex(baked_dir).combine_path("secret.txt").str(), string_view {"  baked target  "}));
        REQUIRE(fs::create_directories(cli_dir));
        REQUIRE(fs::write_file(strex(cli_dir).combine_path("secret.txt").str(), string_view {"cli target"}));
        REQUIRE(fs::create_directories(absolute_dir));
        string absolute_path {strex(absolute_dir).combine_path("secret.txt").str()};
        REQUIRE(fs::write_file(absolute_path, string_view {"absolute target"}));

        // A packaged server applies its baked config like this, whatever directory its service manager started it in
        string baked_relative {strex(baked_dir_name).combine_path("secret.txt").str()};
        GlobalSettings baked {false};
        baked.SetupResourceConfig(strex("Probe.Relative = $TARGET_FILE{{{}}}\nProbe.Absolute = $TARGET_FILE{{{}}}\n", baked_relative, absolute_path).str());

        CHECK(baked.GetCustomSetting("Probe.Relative") == "baked target");
        CHECK(baked.GetCustomSetting("Probe.Absolute") == "absolute target");

        // A command-line value has no config directory and keeps resolving from the working directory
        string cli_value {strex("$TARGET_FILE{{{}}}", strex(cli_dir_name).combine_path("secret.txt").str()).str()};
        char arg0[] {"lf_tests"};
        char arg1[] {"--Probe.Cli"};
        vector<CommandLineArg> argv {arg0, arg1, cli_value.data()};
        baked.ApplyCommandLine(CommandLineArgs {argv});

        CHECK(baked.GetCustomSetting("Probe.Cli") == "cli target");
    }

    SECTION("SetupConfigAtPathThrowsForMissingConfig")
    {
        GlobalSettings settings {false};

        CHECK_THROWS_AS(settings.SetupConfigAtPath("missing.fomain", "/tmp/not_there"), SettingsException);
    }

    SECTION("FindCustomSettingReturnsNullableLookup")
    {
        GlobalSettings settings {false};

        auto missing {settings.FindCustomSetting("Missing")};
        CHECK_FALSE(static_cast<bool>(missing));
        CHECK(settings.GetCustomSetting("Missing").empty());

        settings.SetCustomSetting("Present", any_t(string("value")));
        auto present {settings.FindCustomSetting("Present")};

        REQUIRE(static_cast<bool>(present));
        CHECK(*present == "value");
        CHECK(settings.GetCustomSetting("Present") == "value");
    }

    SECTION("RuntimeSettingRejectsEngineSettingsAndKeepsCustomValues")
    {
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();

        // Every engine setting is read-only at runtime: a configured value is a knob someone turned, and the
        // system that owns a value which changes while the game runs keeps that value itself
        bool original_scroll {settings.Mapper.WindowedMouseScroll};
        CHECK_THROWS_AS(settings.SetRuntimeSetting(string(SettingNames::Mapper_WindowedMouseScroll), "True"), SettingsException);
        CHECK(settings.Mapper.WindowedMouseScroll == original_scroll);
        CHECK_FALSE(static_cast<bool>(settings.FindCustomSetting(SettingNames::Mapper_WindowedMouseScroll)));

        // The group is part of the name: a bare short name reaches no engine setting and is kept as a custom
        // one, which is what lets two groups declare the same short name without one answering for the other
        settings.SetRuntimeSetting("WindowedMouseScroll", "False");
        CHECK(settings.Mapper.WindowedMouseScroll == original_scroll);
        CHECK(settings.GetCustomSetting("WindowedMouseScroll") == "False");
        CHECK(settings.GetRuntimeSetting("WindowedMouseScroll") == "False");

        // A custom write moves the generation, a rejected engine write does not: the managed typed-setting cell
        // re-parses a custom value only when this counter moved
        uint64_t generation_before {settings.GetCustomSettingsGeneration()};
        settings.SetRuntimeSetting("Project.RuntimeValue", "value");
        CHECK(settings.GetCustomSetting("Project.RuntimeValue") == "value");
        CHECK(settings.GetCustomSettingsGeneration() == generation_before + 1);
        CHECK_THROWS_AS(settings.SetRuntimeSetting(string(SettingNames::Mapper_WindowedMouseScroll), "False"), SettingsException);
        CHECK(settings.GetCustomSettingsGeneration() == generation_before + 1);
        settings.SetCustomSetting("Project.RuntimeValue", any_t("other"));
        CHECK(settings.GetCustomSettingsGeneration() == generation_before + 2);

        string original_game_name {settings.Common.GameName};
        CHECK_THROWS_AS(settings.SetRuntimeSetting(string(SettingNames::Common_GameName), "Changed"), SettingsException);
        CHECK(settings.Common.GameName == original_game_name);
        CHECK_FALSE(static_cast<bool>(settings.FindCustomSetting(SettingNames::Common_GameName)));

        string name_collision {"Common.GameName"};
        name_collision.push_back('\0');
        name_collision += "Custom";
        REQUIRE(const_hash(name_collision.c_str()) == const_hash(SettingNames::Common_GameName.data()));
        settings.SetRuntimeSetting(name_collision, "custom");
        CHECK(settings.Common.GameName == original_game_name);
        CHECK(settings.GetCustomSetting(name_collision) == "custom");
        CHECK(settings.GetRuntimeSetting(name_collision) == "custom");
        CHECK(settings.GetRuntimeSetting(string(SettingNames::Common_GameName)) == settings.Common.GameName);

        // A bare engine-setting name is not the setting either: it writes a custom value instead of throwing
        settings.SetRuntimeSetting("GameName", "Bare");
        CHECK(settings.Common.GameName == original_game_name);
        CHECK(settings.GetRuntimeSetting("GameName") == "Bare");
    }

    SECTION("ConfigKeyWithoutGroupDoesNotReachTheSetting")
    {
        // The dotted key is the whole name of a setting, so an unqualified key is an unknown setting and is
        // kept as a custom value; that is what leaves the short name free for another group to declare
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();

        ConfigFile config {"ServerPort = 5555\nNetwork.ServerPort = 4444\n"};
        settings.ApplyConfigFile(config, "");

        CHECK(settings.Network.ServerPort == 4444);
        CHECK(settings.GetCustomSetting("ServerPort") == "5555");
    }

    SECTION("BakingModeSaveReturnsAppliedSettings")
    {
        GlobalSettings settings {true};
        ConfigFile config {"CustomSaved = value\n"};

        settings.ApplyConfigFile(config, "");

        auto saved {settings.Save()};
        auto it {saved.find("CustomSaved")};
        REQUIRE(it != saved.end());
        CHECK(it->second == "value");
    }

    SECTION("UpdateFilesInMemoryCanBeOverriddenBySubConfigs")
    {
        GlobalSettings settings {false};
        ConfigFile config {"ServerNetwork.UpdateFilesInMemory = False\n"
                           "[SubConfig]\n"
                           "Name = PublicGame\n"
                           "ServerNetwork.UpdateFilesInMemory = True\n"
                           "[SubConfig]\n"
                           "Name = Staging\n"
                           "Parent = PublicGame\n"
                           "ServerNetwork.UpdateFilesInMemory = False\n"};

        settings.ApplyConfigFile(config, "cfg");
        settings.ApplySubConfigSection("PublicGame");

        CHECK(settings.ServerNetwork.UpdateFilesInMemory);

        settings.ApplySubConfigSection("Staging");

        CHECK_FALSE(settings.ServerNetwork.UpdateFilesInMemory);
    }

    SECTION("WritableRootFromCommandLineCreatesTheDirectory")
    {
        // An explicit path on the command line is the one source that outranks everything, because it is
        // the only one available before any file has been read
        string root {MakeTempSettingsDir("settings_writable_root")};
        ignore_unused(fs::remove_dir_tree(root));

        string root_arg {root};
        std::array<char*, 3> argv {const_cast<char*>("app"), const_cast<char*>("--Common.UserWritablePath"), root_arg.data()};
        string resolved {ResolveWritableRoot(CommandLineArgs {numeric_cast<int32_t>(argv.size()), argv.data()})};

        CHECK(resolved == fs::resolve_path(root));
        CHECK(fs::is_dir(resolved));

        ignore_unused(fs::remove_dir_tree(root));
    }

    SECTION("CommandLinePassKeepsTheResolvedWritableRoot")
    {
        // The startup resolves "*" to the per-user data directory, and read again as a setting value it became "*"
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyWritableRoot("/home/player/.local/share/Game");

        char arg0[] {"app"};
        char arg1[] {"--Common.UserWritablePath"};
        char arg2[] {"*"};
        char* argv[] {arg0, arg1, arg2};
        settings.ApplyCommandLine(CommandLineArgs {3, argv});

        CHECK(settings.Common.UserWritablePath == "/home/player/.local/share/Game");
    }

    SECTION("WritableRootWithoutMarkerStaysInTheWorkingDirectory")
    {
        // No path argument and no installer marker next to the test exe: everything stays relative
        std::array<char*, 1> argv {const_cast<char*>("app")};

        CHECK(ResolveWritableRoot(CommandLineArgs {numeric_cast<int32_t>(argv.size()), argv.data()}).empty());
    }

    SECTION("WritableRootFailsafeReturnsToTheWorkingDirectory")
    {
        // A root whose parent is a regular file can't be created: the resolver must fail safe rather than
        // brick startup
        string temp_dir {MakeTempSettingsDir("settings_writable_blocker")};
        ignore_unused(fs::remove_dir_tree(temp_dir));
        string blocker {strex(temp_dir).combine_path("blocker").str()};
        REQUIRE(fs::write_file(blocker, string_view {"x"}));

        string blocked_root {strex(blocker).combine_path("sub").str()};
        std::array<char*, 3> argv {const_cast<char*>("app"), const_cast<char*>("--Common.UserWritablePath"), blocked_root.data()};

        CHECK(ResolveWritableRoot(CommandLineArgs {numeric_cast<int32_t>(argv.size()), argv.data()}).empty());

        ignore_unused(fs::remove_dir_tree(temp_dir));
    }

    SECTION("WritableRootTakesFirstValidExplicitPath")
    {
        // Valueless and empty occurrences are skipped, and the first explicit path that survives wins,
        // even when a later occurrence is valid too
        string temp_dir {MakeTempSettingsDir("settings_writable_first")};
        auto cleanup {scope_exit([temp_dir]() noexcept { ignore_unused(fs::remove_dir_tree(temp_dir)); })};
        REQUIRE(fs::create_directories(temp_dir));

        string root_a {strex(temp_dir).combine_path("root_a").str()};
        string root_b {strex(temp_dir).combine_path("root_b").str()};
        vector<string> values {"app", "--Common.UserWritablePath", "--Common.UserWritablePath", "", "--Common.UserWritablePath", root_a, "--Common.UserWritablePath", root_b};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        string resolved {ResolveWritableRoot(CommandLineArgs {argv})};

        CHECK(resolved == fs::resolve_path(root_a));
        CHECK(fs::is_dir(root_a));
        CHECK_FALSE(fs::is_dir(root_b));
    }

    SECTION("LoadAppSettingsAppliesSubConfigsInCommandLineOrder")
    {
        string temp_dir {MakeTempSettingsDir("settings_load_app_order")};
        auto cleanup {scope_exit([temp_dir]() noexcept { ignore_unused(fs::remove_dir_tree(temp_dir)); })};
        REQUIRE(fs::create_directories(temp_dir));

        string config_path {strex(temp_dir).combine_path("main.fomain").str()};
        REQUIRE(fs::write_file(config_path,
            string_view {"Common.GameName = Base\n"
                         "[SubConfig]\n"
                         "Name = First\n"
                         "Common.GameName = First\n"
                         "[SubConfig]\n"
                         "Name = Second\n"
                         "Common.GameName = Second\n"}));

        string writable_ordered {strex(temp_dir).combine_path("writable_ordered").str()};
        vector<string> ordered_values {"app", "--ApplyConfig", config_path, "--ApplySubConfig", "First", "--ApplySubConfig", "Second", "--Common.UserWritablePath", writable_ordered};
        vector<CommandLineArg> ordered_argv {};

        for (string& value : ordered_values) {
            ordered_argv.emplace_back(value.data());
        }

        GlobalSettings ordered {LoadAppSettings(CommandLineArgs {ordered_argv})};

        CHECK(ordered.Common.GameName == "Second");

        string writable_reversed {strex(temp_dir).combine_path("writable_reversed").str()};
        vector<string> reversed_values {"app", "--ApplyConfig", config_path, "--ApplySubConfig", "Second", "--ApplySubConfig", "First", "--Common.UserWritablePath", writable_reversed};
        vector<CommandLineArg> reversed_argv {};

        for (string& value : reversed_values) {
            reversed_argv.emplace_back(value.data());
        }

        GlobalSettings reversed {LoadAppSettings(CommandLineArgs {reversed_argv})};

        CHECK(reversed.Common.GameName == "First");
    }

    SECTION("LoadAppSettingsThrowsForBareConfigNameBeforeLaterValidOccurrence")
    {
        string temp_dir {MakeTempSettingsDir("settings_load_app_bare_config")};
        auto cleanup {scope_exit([temp_dir]() noexcept { ignore_unused(fs::remove_dir_tree(temp_dir)); })};
        REQUIRE(fs::create_directories(temp_dir));

        string config_path {strex(temp_dir).combine_path("main.fomain").str()};
        REQUIRE(fs::write_file(config_path,
            string_view {"Common.GameName = Base\n"
                         "[SubConfig]\n"
                         "Name = First\n"
                         "Common.GameName = First\n"}));

        string writable {strex(temp_dir).combine_path("writable").str()};
        vector<string> values {"app", "--ApplyConfig", "--ApplyConfig", config_path, "--Common.UserWritablePath", writable};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CHECK_THROWS_AS(LoadAppSettings(CommandLineArgs {argv}), AppInitException);
    }

    SECTION("LoadAppSettingsThrowsForBareSubConfigNameBeforeLaterValidOccurrence")
    {
        string temp_dir {MakeTempSettingsDir("settings_load_app_bare_subconfig")};
        auto cleanup {scope_exit([temp_dir]() noexcept { ignore_unused(fs::remove_dir_tree(temp_dir)); })};
        REQUIRE(fs::create_directories(temp_dir));

        string config_path {strex(temp_dir).combine_path("main.fomain").str()};
        REQUIRE(fs::write_file(config_path,
            string_view {"Common.GameName = Base\n"
                         "[SubConfig]\n"
                         "Name = First\n"
                         "Common.GameName = First\n"}));

        string writable {strex(temp_dir).combine_path("writable").str()};
        vector<string> values {"app", "--ApplyConfig", config_path, "--ApplySubConfig", "--ApplySubConfig", "First", "--Common.UserWritablePath", writable};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        CHECK_THROWS_AS(LoadAppSettings(CommandLineArgs {argv}), AppInitException);
    }

    SECTION("ApplyCommandLineKeepsSequentialReplaceAndAppendOperations")
    {
        // The scalar getter answers the last occurrence, but the command-line pass applies every entry
        // in order: replacing the token list and appending twice cannot collapse into the final entry
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();

        char arg0[] {"lf_tests"};
        char arg1[] {"--Common.SecretSettingTokens"};
        char arg2[] {"base"};
        char arg3[] {"-Common.SecretSettingTokens"};
        char arg4[] {"+tail"};
        char arg5[] {"--Common.SecretSettingTokens"};
        char arg6[] {"+last"};
        char* argv[] {arg0, arg1, arg2, arg3, arg4, arg5, arg6};

        settings.ApplyCommandLine(CommandLineArgs {7, argv});

        CHECK(settings.Common.SecretSettingTokens == vector<string> {"base", "tail", "last"});

        char arg7[] {"--Probe.Scalar"};
        char arg8[] {"first"};
        char arg9[] {"-Probe.Scalar"};
        char arg10[] {"second"};
        char* last_argv[] {arg0, arg7, arg8, arg9, arg10};

        settings.ApplyCommandLine(CommandLineArgs {5, last_argv});

        CHECK(settings.GetCustomSetting("Probe.Scalar") == "second");
    }
}

TEST_CASE("WritableRootConfigCannotReplaceStartupResolution")
{
    for (bool baking_mode : {false, true}) {
        GlobalSettings settings {baking_mode};
        settings.SetupDefaultSettings();
        settings.ApplyWritableRoot("resolved/startup/root");

        for (string_view value : {"other/root", "+other/root", "*", "$ENV{FONLINE_UNUSED_WRITABLE_ROOT}"}) {
            CAPTURE(baking_mode, value);
            ConfigFile config {strex("Common.UserWritablePath = {}\n", value)};

            CHECK_THROWS_AS(settings.ApplyConfigFile(config, ""), SettingsException);
            CHECK(settings.Common.UserWritablePath == "resolved/startup/root");
            CHECK(settings.GetRuntimeSetting(string(SettingNames::Common_UserWritablePath)) == "resolved/startup/root");
        }

        ConfigFile empty_config {"Common.UserWritablePath =\n"};

        CHECK_NOTHROW(settings.ApplyConfigFile(empty_config, ""));
        CHECK(settings.Common.UserWritablePath == "resolved/startup/root");
        CHECK(settings.GetRuntimeSetting(string(SettingNames::Common_UserWritablePath)) == "resolved/startup/root");
    }
}

TEST_CASE("ApplicationWritableRootRejectsLateConfigSources")
{
    string root {MakeTempSettingsDir("application_writable_root")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string config_path {strex(root).combine_path("Startup.fomain").str()};
    string config {"Audio.MixRate = 7\n"};
    char program[] {"settings_test"};
    char apply_config[] {"--ApplyConfig"};
    char writable_path[] {"--Common.UserWritablePath"};
    char apply_subconfig[] {"--ApplySubConfig"};
    char subconfig_name[] {"Late"};
    vector<CommandLineArg> args {program, apply_config, config_path.data(), writable_path, root.data()};

    SECTION("MainConfig")
    {
        config += "Common.UserWritablePath = other/root\n";
    }

    SECTION("SubConfig")
    {
        config += "[SubConfig]\nName = Late\nCommon.UserWritablePath = other/root\n";
        args.emplace_back(apply_subconfig);
        args.emplace_back(subconfig_name);
    }

    REQUIRE(fs::write_file(config_path, config));
    CHECK_THROWS_AS(LoadAppSettings(CommandLineArgs {args}), SettingsException);
}

TEST_CASE("ApplicationSettings")
{
    string root {MakeTempSettingsDir("application_settings")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string config_path {strex(root).combine_path("Startup.fomain").str()};
    REQUIRE(fs::write_file(config_path,
        string_view {"Common.CachePath = Cache\n"
                     "Audio.MixRate = 7\n"
                     "Network.NetBufferSize = 8192\n"
                     "[SubConfig]\n"
                     "Name = Override\n"
                     "Audio.MixRate = 11\n"}));

    char program[] {"settings_test"};
    char apply_config[] {"--ApplyConfig"};
    char writable_path[] {"--Common.UserWritablePath"};
    vector<CommandLineArg> args {program, apply_config, config_path.data(), writable_path, root.data()};

    auto configured {LoadAppSettings(CommandLineArgs {args})};
    CHECK(configured.SpriteMesh.MaxTriangles == 0);
    CHECK(configured.ServerNetwork.PingPeriodMs == 0);
    CHECK(configured.Common.CachePath == "Cache");
    CHECK(configured.Common.SecretSettingTokens.empty());
    CHECK(configured.Network.NetBufferSize == 8192);
    CHECK(configured.Audio.MixRate == 7);
    CHECK(configured.Common.UserWritablePath == fs::resolve_path(root));

    char apply_subconfig[] {"--ApplySubConfig"};
    char subconfig_name[] {"Override"};
    args.emplace_back(apply_subconfig);
    args.emplace_back(subconfig_name);
    auto overlaid {LoadAppSettings(CommandLineArgs {args})};
    CHECK(overlaid.Audio.MixRate == 11);
    CHECK(overlaid.SpriteMesh.MaxTriangles == 0);

    {
        CacheStorage cache {strex(root).combine_path("Cache").str()};
        cache.SetString(LOCAL_CONFIG_NAME, "Audio.MixRate = 13\nCommon.UserWritablePath = other/root\n");
    }

    auto cached {LoadAppSettings(CommandLineArgs {args})};
    CHECK(cached.Audio.MixRate == 13);
    CHECK(cached.Common.UserWritablePath == fs::resolve_path(root));
    CHECK(cached.ServerNetwork.PingPeriodMs == 0);

    char mix_rate_setting[] {"--Audio.MixRate"};
    char zero[] {"0"};
    args.emplace_back(mix_rate_setting);
    args.emplace_back(zero);
    auto command_line {LoadAppSettings(CommandLineArgs {args})};
    CHECK(command_line.Audio.MixRate == 0);
    CHECK(command_line.Network.NetBufferSize == 8192);
    CHECK(command_line.SpriteMesh.MaxTriangles == 0);
}

TEST_CASE("LocalConfigSourceTracksThePathUsedDuringSettingsLoad", "[settings]")
{
    string root {MakeTempSettingsDir("local_config_source")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string config_path {strex(root).combine_path("Startup.fomain").str()};
    REQUIRE(fs::write_file(config_path, "Common.CachePath = Cache\nClient.Language = russ\n"));

    CacheStorage cache {strex(root).combine_path("Cache").str()};
    cache.SetString(LOCAL_CONFIG_NAME, "Common.CachePath = OtherCache\nClient.Language = ru18\n");
    char program[] {"settings_test"};
    char apply_config[] {"--ApplyConfig"};
    char writable_path[] {"--Common.UserWritablePath"};
    vector<CommandLineArg> args {program, apply_config, config_path.data(), writable_path, root.data()};
    auto loaded {LoadAppSettings(CommandLineArgs {args})};
    REQUIRE(loaded.GetLocalConfigCachePath().has_value());
    CHECK(*loaded.GetLocalConfigCachePath() == fs::make_writable_path(fs::resolve_path(root), "Cache"));
    CHECK(loaded.Common.CachePath == "OtherCache");
    CHECK(loaded.Client.Language == "ru18");

    GlobalSettings copied {false};
    copied.CopyFrom(loaded);
    CHECK(copied.GetLocalConfigCachePath() == loaded.GetLocalConfigCachePath());
    CHECK_FALSE(copied.HasEngineSettingsChanges(loaded));
    GlobalSettings game {false};
    game.CopyFrom(loaded);
    game.ApplyGameSettings(copied);
    CHECK(game.GetLocalConfigCachePath() == copied.GetLocalConfigCachePath());

    char cache_setting[] {"--Common.CachePath"};
    char cache_value[] {"CommandCache"};
    args.emplace_back(cache_setting);
    args.emplace_back(cache_value);
    auto command_line {LoadAppSettings(CommandLineArgs {args})};
    REQUIRE(command_line.GetLocalConfigCachePath().has_value());
    CHECK(*command_line.GetLocalConfigCachePath() == fs::make_writable_path(fs::resolve_path(root), "CommandCache"));
    CHECK(command_line.Common.CachePath == "CommandCache");
    CHECK(command_line.Client.Language == "russ");
    CHECK_FALSE(command_line.FindSettingValue("LocalConfigCachePath"));

    auto checked_path {*command_line.GetLocalConfigCachePath()};
    command_line.ApplyStartupOverrides(loaded);
    REQUIRE(command_line.GetLocalConfigCachePath().has_value());
    CHECK(*command_line.GetLocalConfigCachePath() == checked_path);
    game.ApplyGameSettings(command_line);
    CHECK(game.GetLocalConfigCachePath() == loaded.GetLocalConfigCachePath());
    CHECK(game.Common.CachePath == "OtherCache");
    GlobalSettings no_source {false};
    game.ApplyGameSettings(no_source);
    CHECK(game.GetLocalConfigCachePath() == loaded.GetLocalConfigCachePath());
}

TEST_CASE("ResourceUpdateKeepsTheActualLocalConfigurationSource", "[settings]")
{
    string root {MakeTempSettingsDir("local_config_update")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    char program[] {"settings_test"};
    vector<CommandLineArg> args {program};
    string old_path {fs::make_writable_path(root, "CacheA")};
    CacheStorage old_cache {old_path};
    string old_config {"Common.CachePath = CacheB\nClient.Language = ru18\nGame.Preference = kept\n"};
    old_cache.SetString(LOCAL_CONFIG_NAME, old_config);

    GlobalSettings previous {false};
    previous.SetupResourceConfig("Common.CachePath = CacheA\nClient.Language = russ\n");
    previous.ApplyWritableRoot(root);
    ApplyAppSettingsOverrides(previous, CommandLineArgs {args});
    REQUIRE(previous.Client.Language == "ru18");
    REQUIRE(previous.Common.CachePath == "CacheB");
    REQUIRE(previous.GetCustomSetting("Game.Preference") == "kept");

    SECTION("RestartCopiesFromTheActualSource")
    {
        GlobalSettings updated {false};
        updated.SetupResourceConfig("Common.CachePath = CacheC\nClient.Language = russ\n");
        updated.ApplyWritableRoot(root);
        ApplyAppSettingsOverrides(updated, CommandLineArgs {args});
        PreserveLocalConfig(previous, updated);
        CacheStorage new_cache {fs::make_writable_path(root, "CacheC")};
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == old_config);
    }

    SECTION("GameOnlyRefreshRetainsLocalOverrides")
    {
        GlobalSettings updated {false};
        updated.SetupResourceConfig("Common.CachePath = CacheB\nClient.Language = ru18\n");
        updated.ApplyWritableRoot(root);
        ApplyAppSettingsOverrides(updated, CommandLineArgs {args}, &previous);
        CacheStorage destination {fs::make_writable_path(root, "CacheB")};
        CHECK_FALSE(destination.HasEntry(LOCAL_CONFIG_NAME));
        updated.ApplyStartupOverrides(previous);
        REQUIRE_FALSE(previous.HasEngineSettingsChanges(updated));

        PreserveLocalConfig(previous, updated);
        CHECK(destination.GetString(LOCAL_CONFIG_NAME) == old_config);
        CHECK(old_cache.GetString(LOCAL_CONFIG_NAME) == old_config);
        previous.ApplyGameSettings(updated);
        CHECK(previous.GetCustomSetting("Game.Preference") == "kept");
    }

    SECTION("GameOnlyRefreshKeepsExistingDestination")
    {
        CacheStorage new_cache {fs::make_writable_path(root, "CacheB")};
        new_cache.SetString(LOCAL_CONFIG_NAME, "Game.Preference = destination\n");

        GlobalSettings updated {false};
        updated.SetupResourceConfig("Common.CachePath = CacheB\nClient.Language = ru18\n");
        updated.ApplyWritableRoot(root);
        ApplyAppSettingsOverrides(updated, CommandLineArgs {args}, &previous);
        updated.ApplyStartupOverrides(previous);
        REQUIRE_FALSE(previous.HasEngineSettingsChanges(updated));

        PreserveLocalConfig(previous, updated);
        previous.ApplyGameSettings(updated);
        CHECK(previous.GetCustomSetting("Game.Preference") == "destination");
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == "Game.Preference = destination\n");
    }

    SECTION("GameOnlyRefreshKeepsEmptyDestination")
    {
        CacheStorage new_cache {fs::make_writable_path(root, "CacheB")};
        new_cache.SetString(LOCAL_CONFIG_NAME, "");

        GlobalSettings updated {false};
        updated.SetupResourceConfig("Common.CachePath = CacheB\nClient.Language = ru18\n");
        updated.ApplyWritableRoot(root);
        ApplyAppSettingsOverrides(updated, CommandLineArgs {args}, &previous);
        updated.ApplyStartupOverrides(previous);
        REQUIRE_FALSE(previous.HasEngineSettingsChanges(updated));

        PreserveLocalConfig(previous, updated);
        previous.ApplyGameSettings(updated);
        CHECK_FALSE(previous.FindCustomSetting("Game.Preference"));
        CHECK(new_cache.HasEntry(LOCAL_CONFIG_NAME));
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME).empty());
    }
}

TEST_CASE("LocalConfigReadFailureIsNotTreatedAsEmpty", "[settings]")
{
    int32_t mode {GENERATE(0, 1, 2, 3)};
    string root {MakeTempSettingsDir("local_config_read_failure")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string cache_path {fs::make_writable_path(root, "CacheA")};

    if (mode == 1) {
        CacheStorage cache {cache_path};
        cache.SetString(LOCAL_CONFIG_NAME, "");
    }
    else if (mode == 2) {
        REQUIRE(fs::create_directories(strex(cache_path).combine_path(LOCAL_CONFIG_NAME).str()));
    }
    else if (mode == 3) {
        REQUIRE(fs::write_file(cache_path, "not-a-directory"));
    }

    GlobalSettings settings {false};
    settings.SetupResourceConfig("Common.CachePath = CacheA\nClient.Language = russ\n");
    settings.ApplyWritableRoot(root);
    char program[] {"settings_test"};
    vector<CommandLineArg> args {program};

    if (mode >= 2) {
        CHECK_THROWS_AS(ApplyAppSettingsOverrides(settings, CommandLineArgs {args}), SettingsException);
    }
    else {
        CHECK_NOTHROW(ApplyAppSettingsOverrides(settings, CommandLineArgs {args}));
        CHECK(settings.Client.Language == "russ");
    }
}

TEST_CASE("AppSettingsAppendExpandsFileBeforeApplyingValue", "[settings]")
{
    bool leading_plus {GENERATE(false, true)};
    bool target_file {GENERATE(false, true)};
    string value {leading_plus ? "+tail" : "tail"};
    string root {MakeTempSettingsDir("append-file-setting")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(root); })};
    string source {strex(root).combine_path("append.txt").str()};
    REQUIRE(fs::write_file(source, strex("{}\n", value).str()));
    string expected_setting {strex("base {}", value).str()};
    string expected_cache {fs::make_writable_path(root, expected_setting)};
    CacheStorage cache {expected_cache};
    cache.SetString(LOCAL_CONFIG_NAME, "Game.Preference = loaded\n");

    GlobalSettings settings {false};
    settings.SetupResourceConfig("Common.CachePath = base\nCommon.SecretSettingTokens = first\n");
    settings.ApplyWritableRoot(root);
    string append {target_file ? strex("+$TARGET_FILE{{{}}}", source).str() : strex("+$FILE{{{}}}", source).str()};
    vector<string> values {"settings_test", "--Common.CachePath", append, "--Common.SecretSettingTokens", append};
    vector<CommandLineArg> args {};
    for (string& argument : values) {
        args.emplace_back(argument.data());
    }

    ApplyAppSettingsOverrides(settings, CommandLineArgs {args});
    CHECK(settings.Common.CachePath == expected_setting);
    CHECK(settings.Common.SecretSettingTokens == vector<string> {"first", value});
    REQUIRE(settings.GetLocalConfigCachePath().has_value());
    CHECK(*settings.GetLocalConfigCachePath() == expected_cache);
    CHECK(settings.GetCustomSetting("Game.Preference") == "loaded");
}

TEST_CASE("SettingsAppendKeepsPlusFromEnvironmentValue", "[settings]")
{
    constexpr char name[] {"LF_TEST_APPEND_SETTING_VALUE"};
    auto original {make_nptr(std::getenv(name))};
    optional<string> previous {original ? optional<string> {original.get()} : std::nullopt};
    auto cleanup {scope_exit([&]() noexcept {
#if FO_WINDOWS
        (void)_putenv_s(name, previous ? previous->c_str() : "");
#else
        if (previous) {
            (void)setenv(name, previous->c_str(), 1);
        }
        else {
            (void)unsetenv(name);
        }
#endif
    })};
#if FO_WINDOWS
    REQUIRE(_putenv_s(name, "+tail") == 0);
#else
    REQUIRE(setenv(name, "+tail", 1) == 0);
#endif
    GlobalSettings settings {false};
    settings.SetSettingValue("Common.SecretSettingTokens", "first");
    settings.SetSettingValue("Common.SecretSettingTokens", "+$ENV{LF_TEST_APPEND_SETTING_VALUE}");
    settings.SetSettingValue("Common.SecretSettingTokens", "+$TARGET_ENV{LF_TEST_APPEND_SETTING_VALUE}");
    CHECK(settings.Common.SecretSettingTokens == vector<string> {"first", "+tail", "+tail"});
}

TEST_CASE("PreserveLocalConfigReportsAnUnreadableSource", "[settings]")
{
    string root {MakeTempSettingsDir("unreadable_local_config")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string old_path {fs::make_writable_path(root, "CacheA")};
    REQUIRE(fs::create_directories(strex(old_path).combine_path(LOCAL_CONFIG_NAME).str()));
    GlobalSettings previous {false};
    previous.SetLocalConfigCachePath(old_path);
    GlobalSettings updated {false};
    updated.SetLocalConfigCachePath(fs::make_writable_path(root, "CacheB"));
    CHECK_THROWS(PreserveLocalConfig(previous, updated));
    CacheStorage new_cache {fs::make_writable_path(root, "CacheB")};
    CHECK_FALSE(new_cache.HasEntry(LOCAL_CONFIG_NAME));
}

TEST_CASE("PreserveLocalConfigKeepsEmptyAndExistingFiles", "[settings]")
{
    string root {MakeTempSettingsDir("empty_local_config")};
    auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
    string old_path {fs::make_writable_path(root, "CacheA")};
    string new_path {fs::make_writable_path(root, "CacheB")};
    CacheStorage old_cache {old_path};
    CacheStorage new_cache {new_path};
    GlobalSettings previous {false};
    previous.SetLocalConfigCachePath(old_path);
    GlobalSettings updated {false};
    updated.SetLocalConfigCachePath(new_path);

    SECTION("EmptySourceIsCopied")
    {
        old_cache.SetString(LOCAL_CONFIG_NAME, "");
        PreserveLocalConfig(previous, updated);
        CHECK(new_cache.HasEntry(LOCAL_CONFIG_NAME));
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME).empty());
    }

    SECTION("EmptyDestinationWins")
    {
        old_cache.SetString(LOCAL_CONFIG_NAME, "Client.Language = ru18\n");
        new_cache.SetString(LOCAL_CONFIG_NAME, "");
        PreserveLocalConfig(previous, updated);
        CHECK(new_cache.HasEntry(LOCAL_CONFIG_NAME));
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME).empty());
    }

    SECTION("ExistingDestinationDoesNotReadBadSource")
    {
        REQUIRE(fs::create_directories(strex(old_path).combine_path(LOCAL_CONFIG_NAME).str()));
        new_cache.SetString(LOCAL_CONFIG_NAME, "Client.Language = en18\n");
        CHECK_NOTHROW(PreserveLocalConfig(previous, updated));
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == "Client.Language = en18\n");
    }
}

TEST_CASE("InternalConfigBootstrap", "[.][settings]")
{
    auto expected {make_nptr(std::getenv("FO_TEST_RESOURCE_DIRECTORY"))};
    REQUIRE(expected);
    CHECK(ReadInternalConfigValue(SettingNames::Common_ResourcesPath) == expected.get());
    CHECK(ReadInternalConfigValue("Common.ResourcesPathPrefix").empty());
}

TEST_CASE("PackagedApplicationSettings", "[.][settings]")
{
    if (!GetApp()->Settings.Common.Packaged) {
        SKIP("Requires a packaged unit-test binary with a Metadata bootstrap pack");
    }

    string root {MakeTempSettingsDir("packaged_application_settings")};
    auto cleanup {scope_exit([&root]() noexcept { safe_call([&root] { (void)fs::remove_dir_tree(root); }); })};
    char program[] {"settings_test"};
    char writable_path[] {"--Common.UserWritablePath"};
    char append_setting[] {"--Common.SecretSettingTokens"};
    char append_value[] {"+startup-probe"};
    char direct_draw[] {"--View.MapDirectDraw"};
    char enabled[] {"1"};
    char compatibility[] {"--Network.ForceCompatibilityVersion"};
    char compatibility_value[] {"startup-probe-version"};
    vector<CommandLineArg> args {program, writable_path, root.data(), append_setting, append_value, direct_draw, enabled, compatibility, compatibility_value};
    size_t append_logs {0};
    logging::set_callback("packaged_settings_once_test", [&append_logs](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        if (message.find("Set Common.SecretSettingTokens to ") != string_view::npos) {
            append_logs++;
        }
    });
    auto remove_callback {scope_exit([]() noexcept { logging::set_callback("packaged_settings_once_test", nullptr); })};

    SECTION("MissingResourceAppliesCommandLineOnce")
    {
        auto settings {LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient)};
        CHECK_FALSE(settings.GetResourceConfigContent());
        CHECK(std::ranges::count(settings.Common.SecretSettingTokens, "startup-probe") == 1);
        CHECK(append_logs == 1);
        CHECK(settings.Common.Packaged);
        CHECK(settings.View.MapDirectDraw);
        CHECK_FALSE(settings.View.MapZoomEnabled);
        CHECK(settings.Network.CompatibilityVersion == compatibility_value);
    }

    SECTION("WritableClientProfileHasPriority")
    {
        string installed {strex(root).combine_path("InstalledResources").str()};
        string overlay {strex(root).combine_path("Resources").str()};
        REQUIRE(fs::create_directories(installed));
        REQUIRE(fs::create_directories(overlay));
        string old_content {"Common.GameVersion=installed-client\n"};
        string new_content {"#" FO_COMPATIBILITY_VERSION "\nCommon.GameVersion=writable-client\n"};

        {
            ResourcePackWriter writer {strex(installed).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-client", make_const_span(old_content));
            writer.Finish();
        }
        {
            ResourcePackWriter writer {strex(overlay).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-client", make_const_span(new_content));
            writer.Finish();
        }

        char resource_option[] {"--Common.ResourcesPath"};
        args.emplace_back(resource_option);
        args.emplace_back(installed.data());
        auto settings {LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient)};
        CHECK(settings.Common.GameVersion == "writable-client");
        CHECK(settings.GetResourceConfigContent() == new_content);
    }

    SECTION("OlderResourceProfileDefersToUpdatedBinary")
    {
        string resources {strex(root).combine_path("Resources").str()};
        REQUIRE(fs::create_directories(resources));
        string legacy {"Render.FixedFPS=60\nCommon.GameVersion=older-resources\n"};

        {
            ResourcePackWriter writer {strex(resources).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-client", make_const_span(legacy));
            writer.Finish();
        }

        auto settings {LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient)};
        CHECK_FALSE(settings.GetResourceConfigContent());
        CHECK(settings.Common.GameVersion == "bootstrap-version");
    }

    SECTION("SubConfigRequestContinuesWithMainProfile")
    {
        char apply_subconfig[] {"--ApplySubConfig"};
        char subconfig[] {"Ignored"};
        args.emplace_back(apply_subconfig);
        args.emplace_back(subconfig);
        CHECK_NOTHROW(LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient));
    }

    SECTION("OnlyTheClientStartsWithARefusedArgument")
    {
        FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

        char retired_setting[] {"--Render.ForceOpenGL"};
        args.emplace_back(retired_setting);
        args.emplace_back(enabled);

        auto settings {LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient)};
        CHECK(settings.View.MapDirectDraw);
        CHECK(settings.GetCommandLineArgs().GetSettingValue("Render.ForceOpenGL") == enabled);
        CHECK_THROWS_AS(LoadAppSettings(CommandLineArgs {args}), SettingsException);
    }

    SECTION("ResourceLocationOverrideAndFinalPrecedence")
    {
        string resources {strex(root).combine_path("Resources").str()};
        REQUIRE(fs::create_directories(resources));
        string content {"#" FO_COMPATIBILITY_VERSION "\n"
                        "Common.ResourcesPath=Resources\nCommon.GameVersion=resource-version\n"
                        "Client.Language=russ\nCommon.SecretSettingTokens=resource-secret\n"
                        "Common.CachePath=ResourceCache\n"
                        "[ResourcePack]\nName=Metadata\n"};
        {
            ResourcePackWriter writer {strex(resources).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-client", make_const_span(content));
            // The reader filters by config suffix and never parses the metadata payload
            string metadata_content {"metadata-bytes"};
            writer.AddFile("Metadata.fometa-client", make_const_span(metadata_content));
            writer.Finish();
        }
        string cache_path {strex(root).combine_path("SelectedCache").str()};
        {
            CacheStorage cache {cache_path};
            cache.SetString(LOCAL_CONFIG_NAME, "Client.Language=ru18\nCommon.SecretSettingTokens=local-secret\n");
        }
        char cache_setting[] {"--Common.CachePath"};
        char language[] {"--Client.Language"};
        char language_value[] {"en18"};
        char resources_setting[] {"--Common.ResourcesPath"};
        args.emplace_back(resources_setting);
        args.emplace_back(resources.data());
        args.emplace_back(cache_setting);
        args.emplace_back(cache_path.data());
        args.emplace_back(language);
        args.emplace_back(language_value);
        auto settings {LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient)};
        REQUIRE(settings.GetResourceConfigContent());
        CHECK(*settings.GetResourceConfigContent() == content);
        CHECK(settings.Common.GameVersion == "resource-version");
        CHECK(GetClientWritableResourceDir(settings) == resources);
        CHECK(settings.Common.CachePath == cache_path);
        CHECK(settings.Client.Language == "en18");
        CHECK(std::ranges::count(settings.Common.SecretSettingTokens, "local-secret") == 1);
        CHECK(std::ranges::count(settings.Common.SecretSettingTokens, "startup-probe") == 1);
        CHECK(append_logs == 1);
        CHECK(settings.Common.Packaged);
        CHECK_FALSE(settings.View.MapZoomEnabled);
        CHECK(settings.Network.CompatibilityVersion == compatibility_value);
    }
}

TEST_CASE("PackagedServerApplicationSettings", "[.][settings]")
{
    if (!GetApp()->Settings.Common.Packaged) {
        SKIP("Requires a packaged unit-test binary with a Metadata bootstrap pack");
    }

    string root {MakeTempSettingsDir("packaged_server_settings")};
    auto cleanup {scope_exit([&root]() noexcept { safe_call([&root] { (void)fs::remove_dir_tree(root); }); })};
    REQUIRE(fs::create_directories(root));
    auto previous_path {std::filesystem::current_path()};
    auto restore_path {scope_exit([&previous_path]() noexcept { std::filesystem::current_path(previous_path); })};
    std::filesystem::current_path(fs::make_path(root));
    string server_resources {strex(root).combine_path("Resources").str()};
    char program[] {"settings_test"};
    char writable_path[] {"--Common.UserWritablePath"};
    char append_setting[] {"--Common.SecretSettingTokens"};
    char append_value[] {"+server-startup-probe"};
    vector<CommandLineArg> args {program, writable_path, root.data(), append_setting, append_value};

    SECTION("ReadsServerResourceAndKeepsServerSettings")
    {
        REQUIRE(fs::create_directories(server_resources));
        {
            string content {"Common.ResourcesPath=Resources\nCommon.CachePath=Cache\nCommon.GameVersion=server-resource-version\nDataBase.Storage=JSON\nServer.AutoStartClientOnServer=2\n"
                            "[ResourcePack]\nName=Metadata\n"};
            ResourcePackWriter writer {strex(server_resources).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-server", make_const_span(content));
            string client_content {"Common.GameVersion=client-resource-version\n"};
            writer.AddFile("Selected.fomain-client", make_const_span(client_content));
            // The reader filters by config suffix and never parses the metadata payload
            string metadata_content {"metadata-bytes"};
            writer.AddFile("Metadata.fometa-server", make_const_span(metadata_content));
            writer.Finish();
        }
        {
            CacheStorage cache {strex(root).combine_path("Cache").str()};
            cache.SetString(LOCAL_CONFIG_NAME, "ServerWindow.Height=600\n");
        }
        char height[] {"--ServerWindow.Height"};
        char height_value[] {"720"};
        args.emplace_back(height);
        args.emplace_back(height_value);
        auto settings {LoadAppSettings(CommandLineArgs {args})};
        CHECK(settings.Common.GameVersion == "server-resource-version");
        CHECK(settings.DataBase.Storage == "JSON");
        CHECK(settings.Server.AutoStartClientOnServer == 2);
        CHECK(settings.ServerWindow.Height == 720);
        CHECK(std::ranges::count(settings.Common.SecretSettingTokens, "server-startup-probe") == 1);
    }

    SECTION("MissingServerConfigurationFallsBackToClient")
    {
        REQUIRE(fs::create_directories(server_resources));
        string content {"Common.GameVersion=client-fallback-version\n[ResourcePack]\nName=Metadata\n"};
        {
            ResourcePackWriter writer {strex(server_resources).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-client", make_const_span(content));
            string metadata_content {"metadata-bytes"};
            writer.AddFile("Metadata.fometa-client", make_const_span(metadata_content));
            writer.Finish();
        }
        auto settings {LoadAppSettings(CommandLineArgs {args})};
        CHECK(settings.Common.GameVersion == "client-fallback-version");
        CHECK(settings.GetResourceConfigContent() == content);
        CHECK(std::ranges::count(settings.Common.SecretSettingTokens, "server-startup-probe") == 1);
    }

    SECTION("ServerBaseIgnoresWritableClientMetadata")
    {
        string writable {strex(root).combine_path("Writable").str()};
        string overlay {strex(writable).combine_path("Resources").str()};
        REQUIRE(fs::create_directories(server_resources));
        REQUIRE(fs::create_directories(overlay));
        string server_content {"#" FO_COMPATIBILITY_VERSION "\nCommon.ResourcesPath=Resources\nDataBase.Storage=JSON\nCommon.GameVersion=server-base\n"};
        string client_content {"#" FO_COMPATIBILITY_VERSION "\nCommon.ResourcesPath=Resources\nCommon.GameVersion=client-overlay\n"};

        {
            ResourcePackWriter writer {strex(server_resources).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-server", make_const_span(server_content));
            writer.Finish();
        }
        {
            ResourcePackWriter writer {strex(overlay).combine_path("Metadata.fores").str()};
            writer.AddFile("Selected.fomain-client", make_const_span(client_content));
            writer.Finish();
        }

        args[2] = writable.data();
        auto settings {LoadAppSettings(CommandLineArgs {args})};
        CHECK(settings.DataBase.Storage == "JSON");
        CHECK(settings.Common.GameVersion == "server-base");
        CHECK(settings.GetResourceConfigContent() == server_content);
        REQUIRE(fs::write_file(strex(overlay).combine_path("Metadata.patch.fores").str(), string_view {"client-only-invalid-patch"}));
        auto unpatched_server {LoadAppSettings(CommandLineArgs {args})};
        CHECK(unpatched_server.GetResourceConfigContent() == server_content);
        auto client {LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient)};
        CHECK(client.GetResourceConfigContent() == client_content);
    }

    SECTION("MissingResourcesKeepBootstrap")
    {
        auto settings {LoadAppSettings(CommandLineArgs {args})};
        CHECK_FALSE(settings.GetResourceConfigContent());
        CHECK(settings.Common.GameVersion == "bootstrap-version");
        CHECK(std::ranges::count(settings.Common.SecretSettingTokens, "server-startup-probe") == 1);
    }
}

TEST_CASE("SettingsCopyFromZeroSnapshot", "[settings]")
{
    auto settings {GlobalSettings(true)};

    settings.SetupDefaultSettings();
    ConfigFile config {"AAA.Value=1\n[ResourcePack]\nName=Metadata\n[SubConfig]\nName=Child\n"};
    settings.ApplyConfigFile(config, "");
    settings.SetRuntimeSetting("Runtime.Value", "old");
    uint64_t changed_generation {settings.GetCustomSettingsGeneration()};
    settings.CopyFrom(GlobalSettings {true});
    CHECK(settings.Network.NetBufferSize == 0);
    CHECK_FALSE(settings.Client.PropertyOverlay);
    CHECK_FALSE(settings.FindCustomSetting("AAA.Value"));
    CHECK_FALSE(settings.FindCustomSetting("Runtime.Value"));
    CHECK_THROWS_AS(settings.GetResourcePacks(), SettingsException);
    CHECK(settings.GetSubConfigs().empty());
    CHECK_FALSE(settings.HasCompleteConfig());
    CHECK(settings.GetCustomSettingsGeneration() > changed_generation);
    settings.SetSettingValue(SettingNames::Common_GameName, "StillBaking");
    CHECK(settings.Save().at(string(SettingNames::Common_GameName)) == "StillBaking");
}

TEST_CASE("SettingsSetupRequiresFreshBase")
{
    string directory {MakeTempSettingsDir("setup_fresh_base")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(directory); })};
    REQUIRE(fs::create_directories(directory));
    REQUIRE(fs::write_file(strex(directory).combine_path("Root.fomain").str(), "Audio.MixRate=7\nGame.Keep=base\n"));
    GlobalSettings settings {false};

    SECTION("Defaults")
    {
        settings.SetupDefaultSettings();
    }

    SECTION("RootFile")
    {
        settings.SetupConfigAtPath("Root.fomain", directory);
    }

    SECTION("ResourceProfile")
    {
        settings.SetupResourceConfig("Audio.MixRate=7\nGame.Keep=base\n");
    }

    SECTION("NativeOverlayIncludingZero")
    {
        settings.SetSettingValue("Audio.MixRate", "0");
    }

    SECTION("GameOverlay")
    {
        settings.SetCustomSetting("Game.Keep", any_t {string {"custom"}});
    }

    SECTION("WritableRootIncludingEmpty")
    {
        settings.ApplyWritableRoot("");
    }

    SECTION("AutoWithEmptyIdentity")
    {
        settings.ApplyAutoSettings({});
    }

    SECTION("DefaultsAfterEmptyGameRefresh")
    {
        settings.SetupDefaultSettings();
        GlobalSettings empty {false};
        settings.ApplyGameSettings(empty);
    }

    GlobalSettings before {false};
    before.CopyFrom(settings);
    string game_before {settings.GetRuntimeSetting("Game.Keep")};
    auto source_before {settings.GetResourceConfigContent()};

    CHECK_THROWS_WITH(settings.SetupDefaultSettings(), Catch::Matchers::ContainsSubstring("Settings setup requires fresh settings"));
    CHECK_THROWS_WITH(settings.SetupConfigAtPath("Root.fomain", directory), Catch::Matchers::ContainsSubstring("Settings setup requires fresh settings"));
    CHECK_THROWS_WITH(settings.SetupInternalConfig(), Catch::Matchers::ContainsSubstring("Settings setup requires fresh settings"));
    CHECK_THROWS_WITH(settings.SetupResourceConfig("Game.Keep=replaced\n"), Catch::Matchers::ContainsSubstring("Settings setup requires fresh settings"));
    CHECK_FALSE(settings.HasEngineSettingsChanges(before));
    CHECK(settings.GetRuntimeSetting("Game.Keep") == game_before);
    CHECK(settings.GetResourceConfigContent() == source_before);
}

TEST_CASE("SettingsSetupPreservesPartialApplyAndRetry")
{
    SECTION("DefaultsThenPartialConfig")
    {
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        ConfigFile overlay {"Audio.MixRate=11\nGame.Value=overlay\n"};
        settings.ApplyConfigFile(overlay, "");
        CHECK(settings.Audio.MixRate == 11);
        CHECK(settings.Client.PropertyOverlay);
        CHECK(settings.GetCustomSetting("Game.Value") == "overlay");
        CHECK_FALSE(settings.HasCompleteConfig());
    }

    SECTION("EmptyFileNameRejectsWithoutMutation")
    {
        GlobalSettings settings {false};
        CHECK_THROWS_AS(settings.SetupConfigAtPath("", ""), SettingsException);
        REQUIRE_NOTHROW(settings.SetupDefaultSettings());
        CHECK(settings.Client.PropertyOverlay);
    }

    SECTION("UnpatchedInternalConfigAllowsAnotherSetup")
    {
        if (!GetApp()->Settings.Common.Packaged) {
            GlobalSettings settings {false};
            CHECK_THROWS_AS(settings.SetupInternalConfig(), SettingsException);
            REQUIRE_NOTHROW(settings.SetupDefaultSettings());
            CHECK(settings.Client.PropertyOverlay);
        }
    }
}

TEST_CASE("SettingsSetupFileFailureAllowsRetry")
{
    string directory {MakeTempSettingsDir("setup_file_retry")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(directory); })};
    REQUIRE(fs::create_directories(directory));
    string path {strex(directory).combine_path("Root.fomain").str()};
    REQUIRE(fs::write_file(path, "AAA.Partial=old\nClient.PropertyOverlay=invalid-bool\n"));
    GlobalSettings settings {true};

    CHECK_THROWS(settings.SetupConfigAtPath("Root.fomain", directory));
    CHECK_FALSE(settings.FindCustomSetting("AAA.Partial"));
    CHECK(settings.GetAppliedConfigs().empty());
    CHECK(settings.Audio.MixRate == 0);
    REQUIRE(fs::write_file(path, "Audio.MixRate=9\nGame.Current=retry\n"));
    REQUIRE_NOTHROW(settings.SetupConfigAtPath("Root.fomain", directory));
    CHECK(settings.Audio.MixRate == 9);
    CHECK(settings.GetCustomSetting("Game.Current") == "retry");
    CHECK(settings.GetAppliedConfigs().size() == 1);
    CHECK_FALSE(settings.HasCompleteConfig());
}

TEST_CASE("ResourceConfigurationFailurePreservesSnapshot", "[settings]")
{
    auto settings {GlobalSettings(false)};
    CHECK_THROWS(settings.SetupResourceConfig("AAA.Partial=1\nClient.PropertyOverlay=invalid-bool\n"));
    CHECK_FALSE(settings.FindCustomSetting("AAA.Partial"));
    CHECK_FALSE(settings.Client.PropertyOverlay);
    CHECK_FALSE(settings.HasCompleteConfig());

    REQUIRE_NOTHROW(settings.SetupResourceConfig("Game.Current=original\n"));
    CHECK(settings.HasCompleteConfig());
    CHECK_THROWS(settings.SetupResourceConfig("AAA.Partial=2\nClient.PropertyOverlay=invalid-bool\n"));
    CHECK(settings.GetCustomSetting("Game.Current") == "original");
    CHECK_FALSE(settings.FindCustomSetting("AAA.Partial"));
    CHECK(settings.HasCompleteConfig());
    auto copied {GlobalSettings(false)};
    copied.CopyFrom(settings);
    CHECK(copied.HasCompleteConfig());
    copied.CopyFrom(GlobalSettings {false});
    CHECK_FALSE(copied.HasCompleteConfig());
}

TEST_CASE("ResourceConfigurationStartsFromZero", "[settings]")
{
    auto settings {GlobalSettings(false)};
    string content {"Audio.MixRate=7\nGame.Caption=0\nGame.Word=false\n"};
    REQUIRE_NOTHROW(settings.SetupResourceConfig(content));
    CHECK(settings.Audio.MixRate == 7);
    CHECK_FALSE(settings.Client.PropertyOverlay);
    CHECK(settings.Network.NetBufferSize == 0);
    CHECK(settings.GetCustomSetting("Game.Caption") == "0");
    CHECK(settings.GetCustomSetting("Game.Word") == "false");
}

TEST_CASE("ApplicationDirectoriesAreSetApart")
{
    auto settings {GlobalSettings(false)};
    settings.SetSettingValue("Common.ResourcesPath", "Content/Nested");
    settings.SetSettingValue("Common.CachePath", "UserCache");
    settings.SetSettingValue("Common.PlatformBinariesPath", "Runtime");
    CHECK(settings.Common.ResourcesPath == "Content/Nested");
    CHECK(settings.Common.CachePath == "UserCache");
    CHECK(settings.Common.PlatformBinariesPath == "Runtime");
}

TEST_CASE("SettingNameTablesFollowTheDeclaration", "[settings]")
{
    GlobalSettings defaults {false};
    defaults.SetupDefaultSettings();
    vector<string_view> choices {};
    vector<string_view> read_only {};

    auto check_setting {[&](string_view name, const auto& default_value) {
        CAPTURE(name);
        CHECK(GlobalSettings::GetRetiredSettingAdvice(name).empty());

        if (auto words {GlobalSettings::GetSettingWords(name)}; !words.empty()) {
            choices.emplace_back(name);
            string default_word {strex("{}", default_value).str()};
            CHECK((default_word.empty() || vec_exists(words, default_word)));
        }
        if (!GlobalSettings::GetReadOnlySettingSource(name).empty()) {
            read_only.emplace_back(name);
        }
    }};

#define SETTING_GROUP(group, ...)
#define SETTING_GROUP_END(group)
#define SETTING(type, group, name, ...) check_setting(SettingNames::group##_##name, defaults.group.name)
#include "Settings.inc"

    std::ranges::sort(choices);
    std::ranges::sort(read_only);

    CHECK(choices == vector<string_view> {"ClientNetwork.ProxyType", "Model.Quality", "Render.Backend", "Render.ImGuiColorStyle", "Server.MapInstanceGridType", "Server.ProtoMapGridType", "Updater.InfoPosition", "Updater.SplashLayout"});
    CHECK(read_only == vector<string_view> {"Agent.EmbeddedIndex", "Common.Packaged", "Geometry.MapCameraAngle", "Geometry.MapHexHeight", "Geometry.MapHexLineHeight", "Geometry.MapHexWidth", "Network.CompatibilityVersion"});
}

TEST_CASE("RetiredSettingAdviceNeedsTheExactName", "[settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    CHECK(GlobalSettings::GetRetiredSettingAdvice("Render.FixedFPS") == "write Render.FrameRateCap");
    CHECK(GlobalSettings::GetRetiredSettingAdvice("Render.ForceVulkan") == "write Render.Backend = Vulkan for a true value, remove a false one");
    CHECK(GlobalSettings::GetRetiredSettingAdvice("Render.ForceMetal") == "remove it, there is no Metal renderer");

    // The first and the last name of the table
    CHECK_FALSE(GlobalSettings::GetRetiredSettingAdvice("Agent.MaxEvents").empty());
    CHECK_FALSE(GlobalSettings::GetRetiredSettingAdvice("Web.LoadingImage").empty());

    for (string_view name : {"", "A", "Render.FixedFP", "Render.FixedFPS2", "Render.fixedfps", "FixedFPS", "Game.Preference", "Zone.Name"}) {
        CAPTURE(name);
        CHECK(GlobalSettings::GetRetiredSettingAdvice(name).empty());
    }
}

TEST_CASE("RetiredSettingNameIsRefused", "[settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    constexpr auto refusal {"Render.ForceOpenGL is retired: write Render.Backend = OpenGL for a true value, remove a false one"};
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();

    SECTION("Config")
    {
        ConfigFile config {"Render.ForceOpenGL = canary\n"};
        CHECK_THROWS_WITH(settings.ApplyConfigFile(config, ""), Catch::Matchers::ContainsSubstring(refusal) && !Catch::Matchers::ContainsSubstring("canary"));
    }

    SECTION("SubConfig")
    {
        ConfigFile config {"[SubConfig]\nName = Old\nRender.ForceOpenGL = canary\n"};
        REQUIRE_NOTHROW(settings.ApplyConfigFile(config, ""));
        CHECK_THROWS_WITH(settings.ApplySubConfigSection("Old"), Catch::Matchers::ContainsSubstring(refusal) && !Catch::Matchers::ContainsSubstring("canary"));
    }

    SECTION("CommandLine")
    {
        char program[] {"lf_tests"};
        char option[] {"--Render.ForceOpenGL"};
        char value[] {"canary"};
        vector<CommandLineArg> args {program, option, value};
        auto log {CollectLog([&] { CHECK_THROWS_WITH(settings.ApplyCommandLine(CommandLineArgs {args}), Catch::Matchers::ContainsSubstring(refusal) && !Catch::Matchers::ContainsSubstring("canary")); })};
        CHECK_FALSE(HasLogText(log, "canary"));
    }

    SECTION("StartOfAnUnpackagedClient")
    {
        string root {MakeTempSettingsDir("retired_argument")};
        auto cleanup {scope_exit([&root]() noexcept { (void)fs::remove_dir_tree(root); })};
        string config_path {strex(root).combine_path("Startup.fomain").str()};
        REQUIRE(fs::write_file(config_path, "Common.GameName = Probe\n"));
        char program[] {"lf_tests"};
        char apply_config[] {"--ApplyConfig"};
        char writable_path[] {"--Common.UserWritablePath"};
        char option[] {"--Render.ForceOpenGL"};
        char value[] {"1"};
        vector<CommandLineArg> args {program, apply_config, config_path.data(), writable_path, root.data(), option, value};
        CHECK_THROWS_WITH(LoadAppSettings(CommandLineArgs {args}, AppInitFlags::StandaloneClient), Catch::Matchers::ContainsSubstring(refusal));
    }

    SECTION("NativeCode")
    {
        CHECK_THROWS_WITH(settings.SetSettingValue("Render.ForceOpenGL", "canary"), Catch::Matchers::ContainsSubstring(refusal) && !Catch::Matchers::ContainsSubstring("canary"));
    }

    SECTION("Script")
    {
        CHECK_THROWS_WITH(settings.SetRuntimeSetting("Render.ForceOpenGL", "canary"), Catch::Matchers::ContainsSubstring(refusal) && !Catch::Matchers::ContainsSubstring("canary"));
        CHECK_THROWS_WITH(settings.GetRuntimeSetting("Render.ForceOpenGL"), Catch::Matchers::ContainsSubstring(refusal));
    }

    // Kept as a setting of the project, the value would look accepted and change nothing
    CHECK_FALSE(settings.FindCustomSetting("Render.ForceOpenGL"));
    CHECK(settings.Render.Backend.empty());
}

TEST_CASE("RefusedDatabaseConnectionIsNeitherReadNorShown", "[settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    // The referenced file does not exist, so an attempt to read it would leave its path in the log
    string value {"Mongo mongodb://user:canary@database.invalid/test $TARGET_FILE{canary-secret.txt}"};
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    vector<string> log {};

    SECTION("Config")
    {
        ConfigFile config {strex("Server.DbStorage = {}\n", value).str()};
        log = CollectLog([&] { CHECK_THROWS_WITH(settings.ApplyConfigFile(config, ""), Catch::Matchers::ContainsSubstring("Server.DbStorage is retired: write DataBase.Storage") && !Catch::Matchers::ContainsSubstring("canary")); });
    }

    SECTION("CommandLine")
    {
        char program[] {"lf_tests"};
        char option[] {"--Server.DbStorage"};
        vector<CommandLineArg> args {program, option, value.data()};
        log = CollectLog([&] { CHECK_THROWS_WITH(settings.ApplyCommandLine(CommandLineArgs {args}), Catch::Matchers::ContainsSubstring("Server.DbStorage is retired: write DataBase.Storage") && !Catch::Matchers::ContainsSubstring("canary")); });
    }

    SECTION("NativeCode")
    {
        log = CollectLog([&] { CHECK_THROWS_WITH(settings.SetSettingValue("Server.DbStorage", value), Catch::Matchers::ContainsSubstring("Server.DbStorage is retired: write DataBase.Storage") && !Catch::Matchers::ContainsSubstring("canary")); });
    }

    CHECK_FALSE(HasLogText(log, "canary"));
}

TEST_CASE("UnclosedReferenceIsReportedWithoutTheValue", "[settings]")
{
    GlobalSettings settings {false};
    CHECK_THROWS_WITH(settings.SetSettingValue("DataBase.Storage", "Mongo canary $TARGET_ENV{UNCLOSED"), Catch::Matchers::ContainsSubstring("DataBase.Storage") && !Catch::Matchers::ContainsSubstring("canary"));
}

TEST_CASE("InstalledClientSkipsArgumentsItMayNotTake", "[settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    vector<string> values {"lf_tests", "--Render.ForceOpenGL", "canary", "--Geometry.MapHexWidth", "8", "--Client.Language", "ru18"};
    vector<CommandLineArg> args {};

    for (string& value : values) {
        args.emplace_back(value.data());
    }

    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    auto warnings {CollectLog([&] { settings.ApplyCommandLine(CommandLineArgs {args}, true); }, true)};

    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0].find("Command line argument is skipped: Render.ForceOpenGL is retired: write Render.Backend = OpenGL") != string::npos);
    CHECK(warnings[1].find("Command line argument is skipped: Geometry.MapHexWidth comes from the build option FO_MAP_HEX_WIDTH") != string::npos);
    CHECK_FALSE(HasLogText(warnings, "canary"));
    CHECK_FALSE(settings.FindCustomSetting("Render.ForceOpenGL"));
    CHECK(settings.Render.Backend.empty());
    CHECK(settings.Geometry.MapHexWidth == 0);
    CHECK(settings.Client.Language == "ru18");

    // The project may still act on a skipped argument, and the updater applies the recorded ones to a new profile
    CHECK(settings.GetCommandLineArgs().GetSettingValue("Render.ForceOpenGL") == "canary");

    GlobalSettings updated {false};
    updated.SetupDefaultSettings();
    CHECK_NOTHROW(updated.ApplyCommandLine(settings.GetCommandLineArgs(), true));
    CHECK(updated.Client.Language == "ru18");
}

TEST_CASE("InstalledClientSkipsArgumentsWithAValueItDoesNotAccept", "[settings]")
{
    vector<string> values {"lf_tests", "--Render.ImGuiColorStyle", "canary", "--Render.Backend", "opengl", "--Window.Width", "1920canary", "--Model.Quality", "Fixed", "--Updater.InfoPosition", ""};
    vector<CommandLineArg> args {};

    for (string& value : values) {
        args.emplace_back(value.data());
    }

    GlobalSettings settings {false};
    settings.SetupResourceConfig("Model.Quality = Balanced\nRender.ImGuiColorStyle = Dark\nUpdater.InfoPosition = Top\nWindow.Width = 1600\n");
    auto warnings {CollectLog([&] { settings.ApplyCommandLine(CommandLineArgs {args}, true); }, true)};

    REQUIRE(warnings.size() == 3);
    CHECK(warnings[0].find("Command line argument is skipped: Render.ImGuiColorStyle does not accept its value") != string::npos);
    CHECK(warnings[1].find("Command line argument is skipped: Render.Backend does not accept its value") != string::npos);
    CHECK(warnings[2].find("Command line argument is skipped: Window.Width does not accept its value") != string::npos);
    CHECK_FALSE(HasLogText(warnings, "canary"));

    CHECK(settings.Render.ImGuiColorStyle == "Dark");
    CHECK(settings.Render.Backend.empty());
    CHECK(settings.Window.Width == 1600);
    CHECK(settings.Model.Quality == "Fixed");
    CHECK(settings.Updater.InfoPosition.empty());

    // The updater repeats the recorded arguments over a new profile
    GlobalSettings updated {false};
    updated.SetupResourceConfig("Render.ImGuiColorStyle = Classic\n");
    CHECK_NOTHROW(updated.ApplyCommandLine(settings.GetCommandLineArgs(), true));
    CHECK(updated.Render.ImGuiColorStyle == "Classic");
    CHECK(updated.Model.Quality == "Fixed");
}

TEST_CASE("PlayerNeverConnectsPastTheChosenProxy", "[settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    struct ProxyCase
    {
        string_view Written {};
        string_view Applied {};
    };

    // An older version saved a number, and an unknown word is left for the connection to refuse
    for (const ProxyCase& proxy : {ProxyCase {"0", "None"}, ProxyCase {"1", "Socks4"}, ProxyCase {"2", "Socks5"}, ProxyCase {"3", "Http"}, ProxyCase {"4", "4"}, ProxyCase {"Socks5", "Socks5"}, ProxyCase {"Socks", "Socks"}}) {
        CAPTURE(proxy.Written);

        GlobalSettings saved {false};
        saved.SetupDefaultSettings();
        ConfigFile config {strex("ClientNetwork.ProxyType = {}\n", proxy.Written).str()};
        CHECK(CollectLog([&] { saved.ApplyLocalConfig(config); }, true).empty());
        CHECK(saved.ClientNetwork.ProxyType == proxy.Applied);

        GlobalSettings started {false};
        started.SetupDefaultSettings();
        char program[] {"lf_tests"};
        char option[] {"--ClientNetwork.ProxyType"};
        string value {proxy.Written};
        vector<CommandLineArg> args {program, option, value.data()};
        CHECK(CollectLog([&] { started.ApplyCommandLine(CommandLineArgs {args}, true); }, true).empty());
        CHECK(started.ClientNetwork.ProxyType == proxy.Applied);
    }
}

TEST_CASE("PlayerHasOnlyTheBackendsOfThisBuild", "[settings]")
{
    struct BackendCase
    {
        string_view Word {};
        bool Built {};
    };

    for (const BackendCase& backend : {BackendCase {"OpenGL", FO_HAVE_OPENGL != 0}, BackendCase {"Direct3D", FO_HAVE_DIRECT_3D != 0}, BackendCase {"Vulkan", FO_HAVE_VULKAN != 0}, BackendCase {"SDLGpu", FO_HAVE_SDL_GPU != 0}}) {
        CAPTURE(backend.Word);
        size_t warning_count {backend.Built ? size_t {0} : size_t {1}};

        GlobalSettings saved {false};
        saved.SetupDefaultSettings();
        ConfigFile config {strex("Render.Backend = {}\n", backend.Word).str()};
        CHECK(CollectLog([&] { saved.ApplyLocalConfig(config); }, true).size() == warning_count);
        CHECK(saved.Render.Backend == (backend.Built ? backend.Word : string_view {}));

        GlobalSettings started {false};
        started.SetupDefaultSettings();
        char program[] {"lf_tests"};
        char option[] {"--Render.Backend"};
        string word {backend.Word};
        vector<CommandLineArg> args {program, option, word.data()};
        CHECK(CollectLog([&] { started.ApplyCommandLine(CommandLineArgs {args}, true); }, true).size() == warning_count);
        CHECK(started.Render.Backend == (backend.Built ? backend.Word : string_view {}));

        // Any other program was given the word by its owner, and the application then names the missing backend
        GlobalSettings tool {false};
        tool.SetupDefaultSettings();
        CHECK(CollectLog([&] { tool.ApplyCommandLine(CommandLineArgs {args}); }, true).empty());
        CHECK(tool.Render.Backend == backend.Word);
    }
}

TEST_CASE("ReadOnlySettingIsRefusedWhereAPersonWritesIt", "[settings]")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();

    SECTION("Config")
    {
        ConfigFile config {"Geometry.MapHexWidth = 8\n"};
        CHECK_THROWS_WITH(settings.ApplyConfigFile(config, ""), Catch::Matchers::ContainsSubstring("Geometry.MapHexWidth comes from the build option FO_MAP_HEX_WIDTH, remove the line"));
        CHECK(settings.Geometry.MapHexWidth == 0);
    }

    SECTION("SubConfig")
    {
        ConfigFile config {"[SubConfig]\nName = Embedded\nAgent.EmbeddedIndex = 2\n"};
        REQUIRE_NOTHROW(settings.ApplyConfigFile(config, ""));
        CHECK_THROWS_WITH(settings.ApplySubConfigSection("Embedded"), Catch::Matchers::ContainsSubstring("Agent.EmbeddedIndex is set by the server for its embedded clients, remove the line"));
        CHECK(settings.Agent.EmbeddedIndex == 0);
    }

    SECTION("CommandLine")
    {
        char program[] {"lf_tests"};
        char option[] {"--Common.Packaged"};
        vector<CommandLineArg> args {program, option};
        CHECK_THROWS_WITH(settings.ApplyCommandLine(CommandLineArgs {args}), Catch::Matchers::ContainsSubstring("Common.Packaged is set by the packager, remove the line"));
        CHECK_FALSE(settings.Common.Packaged);
    }
}

TEST_CASE("ReadOnlySettingsTakeTheValuesOfTheirSource", "[settings]")
{
    GlobalSettings settings {false};
    settings.SetupResourceConfig("Common.GameName = Embedded\n");
    // The server gives an embedded client its index before the client applies its auto settings
    settings.SetSettingValue(SettingNames::Agent_EmbeddedIndex, "3");
    settings.ApplyAutoSettings({});

    CHECK(settings.Agent.EmbeddedIndex == 3);
    CHECK(settings.Geometry.MapHexWidth == GameSettings::MAP_HEX_WIDTH);
    CHECK(settings.Geometry.MapHexHeight == GameSettings::MAP_HEX_HEIGHT);
    CHECK(settings.Geometry.MapHexLineHeight == GameSettings::MAP_HEX_LINE_HEIGHT);
    CHECK(settings.Geometry.MapCameraAngle == GameSettings::MAP_CAMERA_ANGLE);
    CHECK(settings.Network.CompatibilityVersion == FO_COMPATIBILITY_VERSION);

    GlobalSettings refreshed {false};
    refreshed.SetupResourceConfig("Common.GameName = Refreshed\n");
    REQUIRE_NOTHROW(refreshed.ApplyStartupOverrides(settings));
    CHECK(refreshed.Agent.EmbeddedIndex == 3);
}

TEST_CASE("LocalConfigSkipsWhatTheProgramDoesNotAccept", "[settings]")
{
    FO_TEMPORARY_COMPAT(RetiredSettingNames, "2027-12-31");

    GlobalSettings settings {false};
    settings.SetupResourceConfig("Audio.MixRate = 7\nClient.Language = en\nModel.Quality = Balanced\n");
    settings.ApplyWritableRoot("resolved/root");

    SECTION("OneWarningEachNamesTheSettingAndNotTheValue")
    {
        ConfigFile config {"Audio.MixRate = canary\n"
                           "Client.Language = ru18\n"
                           "Common.UserWritablePath = canary\n"
                           "Game.Preference = kept\n"
                           "Geometry.MapHexWidth = canary\n"
                           "Model.Quality = canary\n"
                           "Render.Backend = OpenGL\n"
                           "Render.FixedFPS = canary\n"
                           "Updater.InfoPosition =\n"
                           "[ResourcePack]\n"
                           "Name = Saved\n"
                           "[SubConfig]\n"
                           "Name = Saved\n"};
        auto warnings {CollectLog([&] { settings.ApplyLocalConfig(config); }, true)};

        REQUIRE(warnings.size() == 5);
        CHECK(warnings[0].find("Saved option is skipped: Audio.MixRate does not accept its value") != string::npos);
        CHECK(warnings[1].find("Saved option is skipped: Common.UserWritablePath does not accept its value") != string::npos);
        CHECK(warnings[2].find("Saved option is skipped: Geometry.MapHexWidth comes from the build option FO_MAP_HEX_WIDTH") != string::npos);
        CHECK(warnings[3].find("Saved option is skipped: Model.Quality does not accept its value") != string::npos);
        CHECK(warnings[4].find("Saved option is skipped: Render.FixedFPS is retired: write Render.FrameRateCap") != string::npos);
        CHECK_FALSE(HasLogText(warnings, "canary"));

        CHECK(settings.Audio.MixRate == 7);
        CHECK(settings.Common.UserWritablePath == "resolved/root");
        CHECK(settings.Geometry.MapHexWidth == 0);
        CHECK(settings.Model.Quality == "Balanced");
        CHECK_FALSE(settings.FindCustomSetting("Render.FixedFPS"));

        CHECK(settings.Client.Language == "ru18");
        CHECK(settings.Render.Backend == "OpenGL");
        CHECK(settings.GetCustomSetting("Game.Preference") == "kept");

        // Packs and sub-configs belong to the project, not to the options of a player
        CHECK_THROWS_AS(settings.GetResourcePacks(), SettingsException);
        CHECK(settings.GetSubConfigs().empty());
    }

    SECTION("OldNameBesideItsReplacementIsSilent")
    {
        ConfigFile config {"Render.FixedFPS = 61\nRender.FrameRateCap = 62\n"};
        auto warnings {CollectLog([&] { settings.ApplyLocalConfig(config); }, true)};

        CHECK(warnings.empty());
        CHECK(settings.Render.FrameRateCap == 62);
        CHECK_FALSE(settings.FindCustomSetting("Render.FixedFPS"));
    }

    SECTION("OldNameBesideTheSameOptionOfTheProjectIsSilent")
    {
        ConfigFile config {"Game.FullscreenMouseScroll = True\nHex.FullscreenMouseScroll = False\n"};
        auto warnings {CollectLog([&] { settings.ApplyLocalConfig(config); }, true)};

        CHECK(warnings.empty());
        CHECK(settings.GetCustomSetting("Game.FullscreenMouseScroll") == "True");
        CHECK_FALSE(settings.FindCustomSetting("Hex.FullscreenMouseScroll"));
    }

    SECTION("OldNamesDoNotSilenceEachOther")
    {
        ConfigFile config {"AngelScript.OverrunReportTime = 1\nManagedScript.OverrunReportTime = 2\n"};
        CHECK(CollectLog([&] { settings.ApplyLocalConfig(config); }, true).size() == 2);
    }
}

TEST_CASE("ResourceBootstrapDoesNotReadClientDistribution")
{
    string root {MakeTempSettingsDir("resource_bootstrap")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(root); })};
    string resources_dir {strex(root).combine_path("Resources").str()};
    string client_dir {strex(resources_dir).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str()};
    REQUIRE(fs::create_directories(client_dir));
    string client_content {"Common.GameVersion=distributed-client\n"};

    {
        ResourcePackWriter writer {strex(client_dir).combine_path("Metadata.fores").str()};
        writer.AddFile("Selected.fomain-client", make_const_span(client_content));
        writer.Finish();
    }

    FileSystem empty_server_source {};
    empty_server_source.AddPackSource(true, resources_dir, METADATA_PACK_NAME, true);
    CHECK_FALSE(ReadResourceConfig(empty_server_source, false));

    FileSystem client_source {};
    client_source.AddPackSource(true, client_dir, METADATA_PACK_NAME);
    CHECK(ReadResourceConfig(client_source, true) == client_content);
    string server_content {"Common.GameVersion=server\n"};

    {
        ResourcePackWriter writer {strex(resources_dir).combine_path("Metadata.fores").str()};
        writer.AddFile("Selected.fomain-server", make_const_span(server_content));
        writer.Finish();
    }

    FileSystem server_source {};
    server_source.AddPackSource(true, resources_dir, METADATA_PACK_NAME);
    CHECK(ReadResourceConfig(server_source, true) == server_content);
}

TEST_CASE("ResourceConfigurationPriority")
{
    string root {MakeTempSettingsDir("resource_config_priority")};
    auto cleanup {scope_exit([&root]() noexcept { safe_call([&root] { (void)fs::remove_dir_tree(root); }); })};
    auto settings {GlobalSettings(false)};
    settings.SetupDefaultSettings();
    ConfigFile declarations {"[ResourcePack]\nName=Metadata\n"};
    settings.ApplyConfigFile(declarations, "");
    string server_content {"Common.GameVersion=server-version\nDataBase.Storage=JSON\n"};
    string client_content {"Common.GameVersion=client-version\n"};

    SECTION("ServerConfigurationPrecedesClientInTheSamePack")
    {
        settings.SetSettingValue("Baking.BakeOutput", root);
        string directory {strex(root).combine_path("Metadata").str()};
        REQUIRE(fs::create_directories(directory));
        string server_path {strex(directory).combine_path("Selected.fomain-server").str()};
        REQUIRE(fs::write_file(server_path, string_view {server_content}));
        REQUIRE(fs::write_file(strex(directory).combine_path("Selected.fomain-client").str(), string_view {client_content}));
        CHECK(ReadTestResourceConfig(settings, true) == server_content);
        REQUIRE(fs::remove_file(server_path));
        CHECK(ReadTestResourceConfig(settings, true) == client_content);
    }

    SECTION("MetadataPackWithoutConfigurationIsAbsent")
    {
        // The pack carries its metadata payload but no baked configuration of either role:
        // the reader ignores the metadata files and reports the configuration as absent
        settings.SetSettingValue("Baking.BakeOutput", root);
        string directory {strex(root).combine_path("Metadata").str()};
        REQUIRE(fs::create_directories(directory));
        REQUIRE(fs::write_file(strex(directory).combine_path("Metadata.fometa-server").str(), string_view {"metadata-bytes"}));
        REQUIRE(fs::write_file(strex(directory).combine_path("Metadata.fometa-client").str(), string_view {"metadata-bytes"}));
        CHECK_FALSE(ReadTestResourceConfig(settings, false));
        CHECK_THROWS_AS(ReadTestResourceConfig(settings, true), BaseEngineException);
    }
}

// Requires a test-binary copy with its internal config patched and its unpackaged marker retained
TEST_CASE("ServerConfiguration", "[.][settings]")
{
    string content {"Common.ResourcesPath=Resources\nCommon.CachePath=Cache\nCommon.GameVersion=server-resource-version\nDataBase.Storage=JSON\nServer.AutoStartClientOnServer=2\n"
                    "[ResourcePack]\nName=Metadata\n"};
    auto settings {GlobalSettings(false)};
    settings.SetupResourceConfig(content);

    SECTION("ReplacesServerSnapshot")
    {
        CHECK(settings.Common.GameVersion == "server-resource-version");
        CHECK(settings.DataBase.Storage == "JSON");
        CHECK(settings.Server.AutoStartClientOnServer == 2);
        CHECK_FALSE(settings.Render.AllowSoftwareRenderer);
        REQUIRE(settings.GetResourceConfigContent());
        CHECK(*settings.GetResourceConfigContent() == content);
    }

    SECTION("PrefersServerAndRejectsMultipleServerConfigurations")
    {
        string root {MakeTempSettingsDir("server_resource_config")};
        auto cleanup {scope_exit([&root]() noexcept { safe_call([&root] { (void)fs::remove_dir_tree(root); }); })};
        settings.SetSettingValue("Baking.BakeOutput", root);
        CHECK_FALSE(ReadTestResourceConfig(settings, false));
        CHECK_THROWS_AS(ReadTestResourceConfig(settings, true), BaseEngineException);
        string directory {strex(root).combine_path("Metadata").str()};
        REQUIRE(fs::create_directories(directory));
        REQUIRE(fs::write_file(strex(directory).combine_path("Selected.fomain-server").str(), string_view {content}));
        CHECK(ReadTestResourceConfig(settings, true) == content);
        REQUIRE(fs::write_file(strex(directory).combine_path("Other.fomain-server").str(), string_view {content}));
        CHECK_THROWS_AS(ReadTestResourceConfig(settings, true), BaseEngineException);
        bool removed {fs::remove_file(strex(directory).combine_path("Other.fomain-server").str())};
        REQUIRE(removed);
        REQUIRE(fs::write_file(strex(directory).combine_path("Selected.fomain-client").str(), string_view {content}));
        CHECK(ReadTestResourceConfig(settings, true) == content);
    }
}

TEST_CASE("ClientConfiguration", "[.][settings]")
{
    string content {"Common.GameVersion=0.3.1482\n"
                    "Client.Language=russ\nRender.AllowSoftwareRenderer=0\nClientMovement.DirectMoveRetargetMinMs=0\nClientMovement.DirectMoveSlide=0\nGame.Enabled=false\nGame.Caption=\n"
                    "[ResourcePack]\nName=Metadata\n"};
    auto build_settings {[](string_view text) {
        auto result {GlobalSettings(false)};
        result.SetupResourceConfig(text);
        return result;
    }};

    SECTION("ResourceProfileStartsFromZero")
    {
        auto updated {build_settings(content)};
        CHECK(updated.Common.GameVersion == "0.3.1482");
        CHECK(updated.Client.Language == "russ");
        CHECK_FALSE(updated.Render.AllowSoftwareRenderer);
        CHECK(updated.ClientMovement.DirectMoveRetargetMinMs == 0);
        CHECK_FALSE(updated.ClientMovement.DirectMoveSlide);
        CHECK(updated.GetCustomSetting("Game.Enabled") == "false");
        CHECK(updated.GetCustomSetting("Game.Caption").empty());
        CHECK_FALSE(updated.FindCustomSetting("Game.Removed"));
        CHECK_THROWS_AS(updated.SetRuntimeSetting("Common.GameVersion", "changed"), SettingsException);
    }

    SECTION("UserConfigurationAndCommandLineRemainHigherPriority")
    {
        auto updated {build_settings(content)};
        ConfigFile preferences {"Client.Language=engl\nRender.AllowSoftwareRenderer=0\n"};
        updated.ApplyConfigFile(preferences, "");
        CHECK(updated.Client.Language == "engl");
        CHECK_FALSE(updated.Render.AllowSoftwareRenderer);
        char program[] {"lf_tests"};
        char option[] {"--Client.Language"};
        char value[] {"ru18"};
        vector<CommandLineArg> argv {program, option, value};
        updated.ApplyCommandLine(CommandLineArgs {argv});
        CHECK(updated.Client.Language == "ru18");
    }

    SECTION("ChangingCacheDirectoryPreservesPreferencesAndExistingDestinationWins")
    {
        string directory {MakeTempSettingsDir("client_preferences")};
        auto cleanup {scope_exit([&directory]() noexcept { safe_call([&directory] { (void)fs::remove_dir_tree(directory); }); })};
        auto previous {build_settings(content)};
        previous.ApplyWritableRoot(directory);
        previous.SetSettingValue("Common.CachePath", "old-cache");
        auto updated {build_settings(content)};
        updated.ApplyWritableRoot(directory);
        updated.SetSettingValue("Common.CachePath", "new-cache");
        auto old_cache {CacheStorage(fs::make_writable_path(directory, previous.Common.CachePath))};
        old_cache.SetString(LOCAL_CONFIG_NAME, "Client.Language=ru18\n");
        PreserveLocalConfig(previous, updated);
        auto new_cache {CacheStorage(fs::make_writable_path(directory, updated.Common.CachePath))};
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == "Client.Language=ru18\n");
        new_cache.SetString(LOCAL_CONFIG_NAME, "Client.Language=en18\n");
        PreserveLocalConfig(previous, updated);
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == "Client.Language=en18\n");
    }

    SECTION("ResourceProfileAndSecondStartup")
    {
        string directory {MakeTempSettingsDir("client_config")};
        auto cleanup {scope_exit([&directory]() noexcept { safe_call([&directory] { (void)fs::remove_dir_tree(directory); }); })};
        auto settings {build_settings(content)};
        settings.SetSettingValue("Baking.BakeOutput", directory);
        CHECK_FALSE(ReadTestResourceConfig(settings, false));
        CHECK_THROWS_AS(ReadTestResourceConfig(settings, true), BaseEngineException);
        string pack_directory {strex(directory).combine_path("Metadata").str()};
        REQUIRE(fs::create_directories(pack_directory));
        string path {strex(pack_directory).combine_path("Test.fomain-client").str()};
        REQUIRE(fs::write_file(path, string_view {content}));
        auto applied {ReadTestResourceConfig(settings, true)};
        REQUIRE(applied);
        auto running {build_settings(*applied)};
        CHECK(running.GetResourceConfigContent() == applied);

        string next {content};
        next.replace(next.find("0.3.1482"), 8, "0.3.1483");
        REQUIRE(fs::write_file(path, string_view {next}));
        auto downloaded {ReadTestResourceConfig(settings, true)};
        REQUIRE(downloaded);
        CHECK(*downloaded == next);
        CHECK(running.GetResourceConfigContent() != downloaded);
        CHECK(running.Common.GameVersion == "0.3.1482");
        auto relaunched {build_settings(*downloaded)};
        CHECK(relaunched.Common.GameVersion == "0.3.1483");
        CHECK(relaunched.GetResourceConfigContent() == ReadTestResourceConfig(settings, true));
        CHECK_FALSE(fs::exists(strex(directory).combine_path(".client-config").str()));
        REQUIRE(fs::write_file(strex(pack_directory).combine_path("Other.fomain-client"), string_view {content}));
        CHECK_THROWS_AS(ReadTestResourceConfig(settings, true), BaseEngineException);
    }

    SECTION("ProfileMemorySurvivesCopyAndPreferenceOverrides")
    {
        auto applied {build_settings(content)};
        auto copied {GlobalSettings(false)};
        CHECK_FALSE(copied.GetResourceConfigContent());
        copied.CopyFrom(applied);
        copied.SetSettingValue("Client.Language", "en18");
        REQUIRE(copied.GetResourceConfigContent());
        CHECK(*copied.GetResourceConfigContent() == content);
        CHECK(copied.Client.Language == "en18");
    }
}

TEST_CASE("PackagedResourceConfiguration", "[.][settings]")
{
    if (!GetApp()->Settings.Common.Packaged) {
        SKIP("Requires a packaged test binary with a patched internal config");
    }

    auto bootstrap {GlobalSettings(false)};
    bootstrap.SetupInternalConfig();
    CHECK(bootstrap.Common.GameVersion == "bootstrap-version");
    CHECK(bootstrap.GetCustomSetting("Game.Removed") == "old");
    CHECK(bootstrap.Render.AllowSoftwareRenderer);

    string content {"Common.GameVersion=resource-version\nRender.AllowSoftwareRenderer=0\n"
                    "[ResourcePack]\nName=Metadata\n"};
    auto updated {GlobalSettings(false)};
    updated.SetupResourceConfig(content);
    CHECK(updated.Common.GameVersion == "resource-version");
    CHECK_FALSE(updated.Render.AllowSoftwareRenderer);
    CHECK_FALSE(updated.FindCustomSetting("Game.Removed"));
    REQUIRE(updated.GetResourceConfigContent());
    CHECK(*updated.GetResourceConfigContent() == content);
    CHECK(bootstrap.Common.GameVersion == "bootstrap-version");

    string next {"Common.GameVersion=next-version\nRender.AllowSoftwareRenderer=0\n"
                 "[ResourcePack]\nName=Metadata\n"};
    auto relaunched {GlobalSettings(false)};
    relaunched.SetupResourceConfig(next);
    CHECK(relaunched.Common.GameVersion == "next-version");
    CHECK_FALSE(relaunched.Render.AllowSoftwareRenderer);
    CHECK(updated.Common.GameVersion == "resource-version");
    CHECK(updated.GetResourceConfigContent() != relaunched.GetResourceConfigContent());

    CHECK(updated.Common.GameVersion == "resource-version");
    CHECK(*updated.GetResourceConfigContent() == content);
}

TEST_CASE("EngineSettingsChanges")
{
    SECTION("PristineAndEquivalentNativeValuesCompareEqual")
    {
        GlobalSettings left {false};
        GlobalSettings right {false};

        CHECK_FALSE(left.HasEngineSettingsChanges(right));
        CHECK_FALSE(right.HasEngineSettingsChanges(left));

        left.SetupDefaultSettings();
        right.SetupDefaultSettings();

        CHECK_FALSE(left.HasEngineSettingsChanges(right));

        left.SetSettingValue("Window.Resizable", "0");
        left.SetSettingValue("Audio.MixRate", "0");
        left.SetSettingValue("Common.SecretSettingTokens", "alpha\tbeta");
        left.SetSettingValue("View.MapRenderTargetScale", "1");
        right.SetSettingValue("Window.Resizable", "false");
        right.SetSettingValue("Audio.MixRate", "0");
        right.SetSettingValue("Common.SecretSettingTokens", "alpha beta");
        right.SetSettingValue("View.MapRenderTargetScale", "1.0");

        CHECK_FALSE(left.HasEngineSettingsChanges(right));
        CHECK_FALSE(right.HasEngineSettingsChanges(left));
    }

    SECTION("ScalarVectorAndPathChangesCount")
    {
        GlobalSettings left {false};
        GlobalSettings right {false};

        left.SetupDefaultSettings();
        right.SetupDefaultSettings();

        CHECK_FALSE(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Audio.MixRate", "1");
        CHECK(left.HasEngineSettingsChanges(right));
        CHECK(right.HasEngineSettingsChanges(left));

        right.SetSettingValue("Audio.MixRate", "44100");
        CHECK_FALSE(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Common.SecretSettingTokens", "custom tokens");
        CHECK(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Common.SecretSettingTokens", "secret token password apikey");
        CHECK_FALSE(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Common.GameName", "OtherGame");
        CHECK(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Common.GameName", "FOnline");
        CHECK_FALSE(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Common.ResourcesPath", "Content/Other");
        CHECK(left.HasEngineSettingsChanges(right));

        right.SetSettingValue("Common.ResourcesPath", "Resources");
        CHECK_FALSE(left.HasEngineSettingsChanges(right));
    }

    SECTION("ResourcePackDeclarationsFollowNamesFlagsAndOrder")
    {
        GlobalSettings declared {false};
        ConfigFile declared_config {"Game.Value = one\n[ResourcePack]\nName = Alpha\n[ResourcePack]\nName = Beta\nServerOnly = true\n"};
        declared.ApplyConfigFile(declared_config, "");

        GlobalSettings same {false};
        ConfigFile same_config {"Game.Value = two\nGame.Caption =\n[ResourcePack]\nName = Alpha\n[ResourcePack]\nName = Beta\nServerOnly = true\n"};
        same.ApplyConfigFile(same_config, "");

        CHECK_FALSE(declared.HasEngineSettingsChanges(same));
        CHECK_FALSE(same.HasEngineSettingsChanges(declared));

        GlobalSettings renamed {false};
        ConfigFile renamed_config {"Game.Value = one\n[ResourcePack]\nName = Alpha\n[ResourcePack]\nName = Other\nServerOnly = true\n"};
        renamed.ApplyConfigFile(renamed_config, "");
        CHECK(declared.HasEngineSettingsChanges(renamed));
        CHECK(renamed.HasEngineSettingsChanges(declared));

        GlobalSettings reordered {false};
        ConfigFile reordered_config {"Game.Value = one\n[ResourcePack]\nName = Beta\nServerOnly = true\n[ResourcePack]\nName = Alpha\n"};
        reordered.ApplyConfigFile(reordered_config, "");
        CHECK(declared.HasEngineSettingsChanges(reordered));

        GlobalSettings role_changed {false};
        ConfigFile role_changed_config {"Game.Value = one\n[ResourcePack]\nName = Alpha\nClientOnly = true\n[ResourcePack]\nName = Beta\n"};
        role_changed.ApplyConfigFile(role_changed_config, "");
        CHECK(declared.HasEngineSettingsChanges(role_changed));
    }

    SECTION("RawProfileTextAndCommentsAreIgnored")
    {
        GlobalSettings left {false};
        left.SetupResourceConfig("Audio.MixRate=7\nGame.Mode=one\n");

        GlobalSettings right {false};
        right.SetupResourceConfig("# comment\nAudio.MixRate = 7 # trailing comment\nGame.Mode = two\nGame.Caption =\n");

        CHECK_FALSE(left.HasEngineSettingsChanges(right));
        CHECK_FALSE(right.HasEngineSettingsChanges(left));
    }

    SECTION("GameOnlyValuesCommandLineAndGenerationAreIgnored")
    {
        GlobalSettings base {false};
        ConfigFile base_config {"Game.Mode = one\n"};
        base.ApplyConfigFile(base_config, "");

        GlobalSettings updated {false};
        ConfigFile updated_config {"Game.Mode = two\nGame.Caption =\n"};
        updated.ApplyConfigFile(updated_config, "");

        char program[] {"lf_tests"};
        char option[] {"--Game.CliMode"};
        char value[] {"live"};
        char* argv[] {program, option, value};
        updated.ApplyCommandLine(CommandLineArgs {3, argv});

        CHECK(base.GetCustomSetting("Game.Mode") == "one");
        CHECK(updated.GetCustomSetting("Game.Mode") == "two");
        CHECK(updated.GetCustomSetting("Game.Caption").empty());
        CHECK(updated.GetCustomSetting("Game.CliMode") == "live");
        CHECK(updated.GetCustomSettingsGeneration() != base.GetCustomSettingsGeneration());
        CHECK_FALSE(updated.GetCommandLineArgs().empty());

        CHECK_FALSE(base.HasEngineSettingsChanges(updated));
        CHECK_FALSE(updated.HasEngineSettingsChanges(base));
    }
}

TEST_CASE("GameSettingsApply")
{
    SECTION("ReplacesOnlyCustomSettingsAndSelectedProfile")
    {
        string running_content {"Audio.MixRate=7\n"
                                "Common.GameName=RunningGame\n"
                                "Common.SecretSettingTokens=old token\n"
                                "Game.Present=before\n"
                                "Game.Enabled=true\n"
                                "Game.Caption=old-caption\n"
                                "Game.Removed=old-nonzero\n"
                                "Game.Empty=\n"};
        string updated_content {"Audio.MixRate=99\n"
                                "Common.GameName=UpdatedGame\n"
                                "Common.SecretSettingTokens=fresh token\n"
                                "Game.Present=after\n"
                                "Game.Enabled=false\n"
                                "Game.Caption=\n"
                                "Game.New=new-value\n"
                                "[ResourcePack]\n"
                                "Name=UpdatedPack\n"};

        GlobalSettings running {false};
        running.SetupResourceConfig(running_content);
        running.ApplyWritableRoot("running/root");

        GlobalSettings updated {false};
        updated.SetupResourceConfig(updated_content);
        updated.ApplyWritableRoot("updated/root");

        GlobalSettings native_snapshot {false};
        native_snapshot.CopyFrom(running);

        string_view game_name_view {running.Common.GameName.data(), running.Common.GameName.size()};
        const_span<string> secret_tokens_view {running.Common.SecretSettingTokens};
        uint64_t generation_before {running.GetCustomSettingsGeneration()};

        running.ApplyGameSettings(updated);

        CHECK(running.Common.GameName == "RunningGame");
        CHECK(running.Audio.MixRate == 7);
        CHECK(running.Common.UserWritablePath == "running/root");
        CHECK(running.Common.SecretSettingTokens == vector<string> {"old", "token"});
        CHECK(running.Common.GameName.data() == game_name_view.data());
        CHECK(running.Common.SecretSettingTokens.data() == secret_tokens_view.data());
        CHECK(running.Common.SecretSettingTokens.size() == secret_tokens_view.size());
        CHECK_FALSE(running.HasEngineSettingsChanges(native_snapshot));
        CHECK(running.GetCustomSettingsGeneration() == generation_before + 1);

        REQUIRE(running.GetResourceConfigContent());
        CHECK(*running.GetResourceConfigContent() == updated_content);
        CHECK(running.HasCompleteConfig());

        CHECK(running.GetCustomSetting("Game.Present") == "after");
        CHECK(running.GetCustomSetting("Game.New") == "new-value");
        CHECK(running.GetCustomSetting("Game.Enabled") == "false");
        CHECK(running.GetCustomSetting("Game.Caption").empty());
        CHECK(static_cast<bool>(running.FindCustomSetting("Game.Enabled")));
        CHECK(static_cast<bool>(running.FindCustomSetting("Game.Caption")));
        CHECK_FALSE(static_cast<bool>(running.FindCustomSetting("Game.Removed")));
        CHECK_FALSE(static_cast<bool>(running.FindCustomSetting("Game.Empty")));
        CHECK(running.GetCustomSetting("Game.Removed").empty());

        CHECK_FALSE(static_cast<bool>(running.FindSettingValue("Game.Removed")));
        CHECK_FALSE(static_cast<bool>(running.FindSettingValue("Game.Empty")));

        auto new_value {running.FindSettingValue("Game.New")};
        REQUIRE(static_cast<bool>(new_value));
        CHECK(*new_value == "new-value");

        auto enabled_value {running.FindSettingValue("Game.Enabled")};
        REQUIRE(static_cast<bool>(enabled_value));
        CHECK(*enabled_value == "false");

        auto caption_value {running.FindSettingValue("Game.Caption")};
        REQUIRE(static_cast<bool>(caption_value));
        CHECK(caption_value->empty());

        auto native_value {running.FindSettingValue("Audio.MixRate")};
        REQUIRE(static_cast<bool>(native_value));
        CHECK(*native_value == "7");

        auto game_name_value {running.FindSettingValue("Common.GameName")};
        REQUIRE(static_cast<bool>(game_name_value));
        CHECK(*game_name_value == "RunningGame");

        auto writable_value {running.FindSettingValue(SettingNames::Common_UserWritablePath)};
        REQUIRE(static_cast<bool>(writable_value));
        CHECK(*writable_value == "running/root");
    }

    SECTION("RuntimeCustomValuesWithoutSourceEntriesDoNotBringOne")
    {
        GlobalSettings running {false};
        running.SetupResourceConfig("Game.Source=old\n");

        GlobalSettings updated {false};
        updated.SetRuntimeSetting("Game.Source", "runtime");
        updated.SetRuntimeSetting("Game.OnlyRuntime", "value");

        running.ApplyGameSettings(updated);

        CHECK(running.GetCustomSetting("Game.Source") == "runtime");
        CHECK(running.GetCustomSetting("Game.OnlyRuntime") == "value");
        CHECK_FALSE(static_cast<bool>(running.FindSettingValue("Game.Source")));
        CHECK_FALSE(static_cast<bool>(running.FindSettingValue("Game.OnlyRuntime")));
    }

    SECTION("EmptyReplacementKeepsNativeStateUntilZeroCopy")
    {
        GlobalSettings running {false};
        running.SetupDefaultSettings();
        CHECK(running.Common.GameName == "FOnline");

        GlobalSettings empty {false};
        uint64_t generation_before {running.GetCustomSettingsGeneration()};
        running.ApplyGameSettings(empty);

        CHECK(running.Common.GameName == "FOnline");
        CHECK_FALSE(running.GetResourceConfigContent());
        CHECK_FALSE(running.HasCompleteConfig());
        CHECK(running.GetCustomSettingsGeneration() == generation_before + 1);

        running.CopyFrom(GlobalSettings {false});

        CHECK(running.Common.GameName.empty());
        CHECK(running.GetCommandLineArgs().empty());
    }

    SECTION("CopyFromKeepsReplacementSemantics")
    {
        GlobalSettings source {false};
        source.SetupResourceConfig("Audio.MixRate=7\nGame.New=new\n[ResourcePack]\nName=Pack\n");

        GlobalSettings copied {false};
        copied.CopyFrom(source);

        CHECK(copied.Audio.MixRate == 7);
        CHECK(copied.GetCustomSetting("Game.New") == "new");
        REQUIRE(copied.GetResourceConfigContent());
        CHECK(*copied.GetResourceConfigContent() == "Audio.MixRate=7\nGame.New=new\n[ResourcePack]\nName=Pack\n");
        CHECK(copied.HasCompleteConfig());

        uint64_t generation {copied.GetCustomSettingsGeneration()};
        copied.CopyFrom(GlobalSettings {false});

        CHECK(copied.Audio.MixRate == 0);
        CHECK_FALSE(static_cast<bool>(copied.FindCustomSetting("Game.New")));
        CHECK_FALSE(copied.GetResourceConfigContent());
        CHECK_FALSE(copied.HasCompleteConfig());
        CHECK(copied.GetCustomSettingsGeneration() > generation);
    }
}

// Scripts of a multi-threaded server write settings while its other jobs read them
TEST_CASE("RuntimeSettingsMayChangeWhileOtherThreadsReadThem")
{
    static constexpr int32_t READER_COUNT {4};
    static constexpr int32_t CHANGE_COUNT {20000};
    static constexpr int32_t ADDED_COUNT {2000};

    GlobalSettings settings {false};
    settings.SetRuntimeSetting("Race.Value", string(64, 'a'));
    REQUIRE(settings.GetCustomSettingsGeneration() == 1);

    std::atomic_bool stopped {};
    std::atomic<size_t> torn_count {};
    std::atomic<size_t> read_count {};
    vector<std::thread> readers {};

    for (int32_t reader {0}; reader != READER_COUNT; ++reader) {
        readers.emplace_back([&] {
            uint64_t last_generation {};

            while (!stopped) {
                uint64_t generation {settings.GetCustomSettingsGeneration()};
                string value {settings.GetRuntimeSetting("Race.Value")};
                optional<any_t> found {settings.FindCustomSetting("Race.Value")};

                // Every written value repeats one letter
                bool is_whole {value.size() >= 64 && std::ranges::all_of(value, [&value](char ch) { return ch == value.front(); })};
                bool is_found_whole {found && found->size() >= 64 && std::ranges::all_of(*found, [&found](char ch) { return ch == found->front(); })};

                if (!is_whole || !is_found_whole || generation < last_generation) {
                    ++torn_count;
                }

                last_generation = generation;
                ++read_count;
            }
        });
    }

    // New names move the entries of the map, new values move the text of an entry
    for (int32_t i {0}; i != CHANGE_COUNT; ++i) {
        settings.SetRuntimeSetting("Race.Value", string(numeric_cast<size_t>(64 + i % 64), numeric_cast<char>('a' + i % 26)));

        if (i < ADDED_COUNT) {
            settings.SetRuntimeSetting(strex("Race.Added{}", i).str(), "1");
        }
    }

    while (read_count < READER_COUNT) {
        std::this_thread::yield();
    }

    stopped = true;

    for (auto& reader : readers) {
        reader.join();
    }

    CHECK(torn_count == 0);
    CHECK(settings.GetCustomSettingsGeneration() == 1 + CHANGE_COUNT + ADDED_COUNT);
    CHECK(settings.CollectSettingTexts().count("Race.Added0") == 1);
}

TEST_CASE("CommandLineSettingsReplay")
{
    SECTION("OwnedOperationsSurviveSourceBuffersAndReplay")
    {
        vector<string> values {"lf_tests", "--Common.SecretSettingTokens", "base", "-Common.SecretSettingTokens", "+tail", "--Probe.Flag", "--Probe.Empty", "", "--Audio.MixRate", "-2", "--Probe.Raw", " C:\\path\\\"quoted\" ", "--ApplySubConfig", "Ignored", "--Common.UserWritablePath", "ignored-root"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyCommandLine(CommandLineArgs {argv});

        CHECK(settings.Common.SecretSettingTokens == vector<string> {"base", "tail"});
        CHECK(settings.Audio.MixRate == -2);
        CHECK(settings.GetCustomSetting("Probe.Flag") == "1");
        CHECK(settings.GetCustomSetting("Probe.Empty").empty());
        CHECK(static_cast<bool>(settings.FindCustomSetting("Probe.Empty")));
        CHECK(settings.GetCustomSetting("Probe.Raw") == "C:\\path\\\"quoted\"");
        CHECK(settings.Common.UserWritablePath.empty());

        values.clear();
        argv.clear();

        auto replay {settings.GetCommandLineArgs()};
        auto replay_settings {replay.GetSettings()};

        REQUIRE(replay_settings.size() == 6);
        CHECK(replay_settings[0].Name == SettingNames::Common_SecretSettingTokens);
        CHECK(replay_settings[0].Value == "base");
        CHECK(replay_settings[1].Name == SettingNames::Common_SecretSettingTokens);
        CHECK(replay_settings[1].Value == "+tail");
        CHECK(replay_settings[2].Name == "Probe.Flag");
        CHECK(replay_settings[2].Value == "1");
        CHECK(replay_settings[3].Name == "Probe.Empty");
        REQUIRE(replay_settings[3].Value.has_value());
        CHECK(replay_settings[3].Value->empty());
        CHECK(replay_settings[4].Name == "Audio.MixRate");
        CHECK(replay_settings[4].Value == "-2");
        CHECK(replay_settings[5].Name == "Probe.Raw");
        CHECK(replay_settings[5].Value == "C:\\path\\\"quoted\"");
        CHECK_FALSE(replay.GetSettingValue(CommandLineSettings::ApplySubConfig).has_value());
        CHECK_FALSE(replay.GetSettingValue(SettingNames::Common_UserWritablePath).has_value());

        GlobalSettings replayed {false};
        replayed.SetupDefaultSettings();
        replayed.ApplyCommandLine(replay);

        CHECK(replayed.Common.SecretSettingTokens == settings.Common.SecretSettingTokens);
        CHECK(replayed.Audio.MixRate == -2);
        CHECK(replayed.GetCustomSetting("Probe.Flag") == "1");
        CHECK(replayed.GetCustomSetting("Probe.Empty").empty());
        CHECK(replayed.GetCustomSetting("Probe.Raw") == "C:\\path\\\"quoted\"");
    }

    SECTION("MultipleCallsKeepOrderRepeatedKeysAndAppend")
    {
        GlobalSettings settings {false};
        settings.SetupDefaultSettings();

        char program[] {"lf_tests"};
        char token_option[] {"--Common.SecretSettingTokens"};
        char token_value[] {"base"};
        char append_option[] {"-Common.SecretSettingTokens"};
        char append_value[] {"+tail"};
        char probe_option[] {"--Probe.Value"};
        char first_value[] {"first"};
        char second_value[] {"second"};
        vector<CommandLineArg> first_argv {program, token_option, token_value};

        settings.ApplyCommandLine(CommandLineArgs {first_argv});

        vector<CommandLineArg> second_argv {program, append_option, append_value, probe_option, first_value, probe_option, second_value};

        settings.ApplyCommandLine(CommandLineArgs {second_argv});

        CHECK(settings.Common.SecretSettingTokens == vector<string> {"base", "tail"});
        CHECK(settings.GetCustomSetting("Probe.Value") == "second");

        auto history_args {settings.GetCommandLineArgs()};
        auto history {history_args.GetSettings()};

        REQUIRE(history.size() == 4);
        CHECK(history[0].Name == SettingNames::Common_SecretSettingTokens);
        CHECK(history[0].Value == "base");
        CHECK(history[1].Name == SettingNames::Common_SecretSettingTokens);
        CHECK(history[1].Value == "+tail");
        CHECK(history[2].Name == "Probe.Value");
        CHECK(history[2].Value == "first");
        CHECK(history[3].Name == "Probe.Value");
        CHECK(history[3].Value == "second");

        GlobalSettings replayed {false};
        replayed.SetupDefaultSettings();
        replayed.ApplyCommandLine(history_args);

        CHECK(replayed.Common.SecretSettingTokens == vector<string> {"base", "tail"});
        CHECK(replayed.GetCustomSetting("Probe.Value") == "second");
    }

    SECTION("SelfReplayKeepsInputViewsValid")
    {
        vector<string> values {"lf_tests", "--Common.SecretSettingTokens", "base", "-Common.SecretSettingTokens", "+tail", "--Probe.Value", "first", "-Probe.Value", "second"};
        vector<CommandLineArg> argv {};

        for (string& value : values) {
            argv.emplace_back(value.data());
        }

        GlobalSettings settings {false};
        settings.SetupDefaultSettings();
        settings.ApplyCommandLine(CommandLineArgs {argv});

        size_t operation_count {settings.GetCommandLineArgs().GetSettings().size()};
        REQUIRE(operation_count == 4);

        values.clear();
        argv.clear();

        settings.ApplyCommandLine(settings.GetCommandLineArgs());

        CHECK(settings.Common.SecretSettingTokens == vector<string> {"base", "tail"});
        CHECK(settings.GetCustomSetting("Probe.Value") == "second");
        CHECK(settings.GetCommandLineArgs().GetSettings().size() == operation_count * 2);
    }

    SECTION("CopyClearAndGameSettingsRetainOrResetOwnedReplay")
    {
        GlobalSettings running {false};
        running.SetupDefaultSettings();

        char program[] {"lf_tests"};
        char cli_mode[] {"--Game.CliMode"};
        char live[] {"live"};
        char* argv[] {program, cli_mode, live};
        running.ApplyCommandLine(CommandLineArgs {3, argv});

        GlobalSettings updated {false};
        updated.SetupResourceConfig("Game.Profile=new\nGame.CliMode=live\n");

        char updated_option[] {"--Game.UpdatedCli"};
        char updated_value[] {"other"};
        char* updated_argv[] {program, updated_option, updated_value};
        updated.ApplyCommandLine(CommandLineArgs {3, updated_argv});

        size_t history_size {running.GetCommandLineArgs().GetSettings().size()};
        running.ApplyGameSettings(updated);

        CHECK(running.GetCustomSetting("Game.Profile") == "new");
        CHECK(running.GetCustomSetting("Game.CliMode") == "live");
        CHECK(running.GetCustomSetting("Game.UpdatedCli") == "other");
        CHECK(running.GetCommandLineArgs().GetSettings().size() == history_size);
        CHECK(running.GetCommandLineArgs().GetSettingValue("Game.CliMode") == "live");
        CHECK_FALSE(running.GetCommandLineArgs().GetSettingValue("Game.UpdatedCli").has_value());

        GlobalSettings candidate {false};
        candidate.SetupResourceConfig("Game.Profile=new\nGame.CliMode=live\n");
        candidate.ApplyCommandLine(running.GetCommandLineArgs());

        CHECK(candidate.GetCustomSetting("Game.Profile") == "new");
        CHECK(candidate.GetCustomSetting("Game.CliMode") == "live");

        GlobalSettings copied {false};
        copied.CopyFrom(running);

        CHECK(copied.GetCustomSetting("Game.Profile") == "new");
        CHECK(copied.GetCommandLineArgs().GetSettings().size() == history_size);
        CHECK(copied.GetCommandLineArgs().GetSettingValue("Game.CliMode") == "live");

        uint64_t generation {copied.GetCustomSettingsGeneration()};
        copied.CopyFrom(GlobalSettings {false});

        CHECK(copied.GetCommandLineArgs().empty());
        CHECK_FALSE(static_cast<bool>(copied.FindCustomSetting("Game.Profile")));
        CHECK_FALSE(copied.GetResourceConfigContent());
        CHECK(copied.GetCustomSettingsGeneration() > generation);
    }
}

TEST_CASE("CommandLineReplayPreservesOptionLikeValues")
{
    char program[] {"lf_tests"};
    char option[] {"--Game.Caption"};
    char value[] {" --Audio.MixRate "};
    vector<CommandLineArg> args {program, option, value};
    GlobalSettings running {false};
    running.ApplyCommandLine(CommandLineArgs {args});
    REQUIRE(running.GetCustomSetting("Game.Caption") == "--Audio.MixRate");
    REQUIRE(running.Audio.MixRate == 0);

    GlobalSettings replayed {false};
    replayed.ApplyCommandLine(running.GetCommandLineArgs());
    CHECK(replayed.GetCustomSetting("Game.Caption") == "--Audio.MixRate");
    CHECK(replayed.Audio.MixRate == 0);
}

TEST_CASE("GameSettingsApplyPreservesNativeSaveMembership")
{
    GlobalSettings running {true};
    running.SetupResourceConfig("Audio.MixRate=7\nGame.Removed=old\n");
    GlobalSettings updated {true};
    updated.SetupResourceConfig("Client.Language=ru18\nGame.New=new\n");
    running.ApplyGameSettings(updated);
    auto values {running.Save()};
    CHECK(values.contains("Audio.MixRate"));
    if (values.contains("Audio.MixRate")) {
        CHECK(values.at("Audio.MixRate") == "7");
    }
    CHECK_FALSE(values.contains("Client.Language"));
    CHECK_FALSE(values.contains("Game.Removed"));
    CHECK(values.at("Game.New") == "new");
    CHECK(running.Audio.MixRate == 7);
    CHECK(running.Client.Language.empty());
}

TEST_CASE("SavedLanguageNotBakedFallsBackToFirstBakeLanguage")
{
    string directory {MakeTempSettingsDir("settings_saved_language")};
    auto cleanup {scope_exit([&directory]() noexcept { (void)fs::remove_dir_tree(directory); })};
    string cache_dir {fs::make_writable_path(directory, "language-cache")};
    CacheStorage cache {cache_dir};

    auto load_language {[&](string_view local_config, vector<string> extra_args = {}) {
        cache.SetString(LOCAL_CONFIG_NAME, local_config);

        GlobalSettings settings {false};
        settings.SetupResourceConfig("Client.Language=en\nCommon.Languages=ru ru18:ru en\n");
        settings.ApplyWritableRoot(directory);

        vector<string> values {"lf_tests", "--Common.CachePath", "language-cache"};
        values.insert(values.end(), extra_args.begin(), extra_args.end());
        vector<CommandLineArg> args {};

        for (string& value : values) {
            args.emplace_back(value.data());
        }

        ApplyAppSettingsOverrides(settings, CommandLineArgs {args});
        return string(settings.Client.Language);
    }};

    CHECK(load_language("Client.Language=en\n") == "en");
    CHECK(load_language("Client.Language=ru18\n") == "ru18");
    CHECK(load_language("Audio.MixRate=3\n") == "en");
    CHECK(load_language("Client.Language=engl\n") == "ru");
    CHECK(load_language("Client.Language=russ\nAudio.MixRate=3\n") == "ru");
    CHECK(load_language("Client.Language=engl\n", {"--Client.Language", "en"}) == "en");
}

TEST_CASE("AppSettingsRefreshRetainsPreferencesCliAndStartupState")
{
    string directory {MakeTempSettingsDir("settings_refresh_overrides")};
    auto cleanup {scope_exit([&directory]() noexcept { (void)fs::remove_dir_tree(directory); })};
    string cache_dir {fs::make_writable_path(directory, "selected-cache")};
    CacheStorage cache {cache_dir};
    cache.SetString(LOCAL_CONFIG_NAME, "Client.Language=engl\nGame.Local=preference\nGame.CliMode=preference\n");

    GlobalSettings running {false};
    running.SetupResourceConfig("Common.GameName=StableGame\nCommon.CachePath=profile-cache\n"
                                "Common.SecretSettingTokens=base\nClient.Language=russ\nAudio.MixRate=7\n"
                                "Game.Value=before\nGame.Removed=stale\nGame.Explicit=profile\n");
    running.ApplyWritableRoot(directory);
    vector<string> values {"lf_tests", "--Common.CachePath", "selected-cache", "--Client.Language", "ru18", "--Audio.MixRate", "-2", "--Game.CliMode", "live"};
    vector<CommandLineArg> args {};

    for (string& value : values) {
        args.emplace_back(value.data());
    }

    ApplyAppSettingsOverrides(running, CommandLineArgs {args});
    running.SetSettingValue("Common.NonInteractive", "True");
    running.SetSettingValue("Common.SecretSettingTokens", "+tail");
    running.SetSettingValue("Game.Explicit", "  keep + exact  ");
    BakerTests::OverrideSetting(running.Common.Packaged, true);

    values.clear();
    args.clear();

    string next_profile {"Common.GameName=StableGame\nCommon.CachePath=profile-cache\n"
                         "Common.SecretSettingTokens=base\nClient.Language=russ\nAudio.MixRate=9\n"
                         "Game.Value=after\nGame.Explicit=profile\n"};
    GlobalSettings candidate {false};
    candidate.SetupResourceConfig(next_profile);
    candidate.ApplyWritableRoot(directory);
    ApplyAppSettingsOverrides(candidate, running.GetCommandLineArgs());
    CHECK(running.HasEngineSettingsChanges(candidate));
    candidate.ApplyStartupOverrides(running);
    CHECK_FALSE(running.HasEngineSettingsChanges(candidate));
    CHECK(candidate.Common.NonInteractive);
    CHECK(candidate.Common.Packaged);
    CHECK(candidate.Common.SecretSettingTokens == vector<string> {"base", "tail"});
    CHECK(candidate.Client.Language == "ru18");
    CHECK(candidate.Audio.MixRate == -2);
    CHECK(candidate.GetCustomSetting("Game.Explicit") == "  keep + exact  ");

    string_view game_name_view {running.Common.GameName};
    uint64_t generation {running.GetCustomSettingsGeneration()};
    running.ApplyGameSettings(candidate);
    CHECK(running.Common.GameName.data() == game_name_view.data());
    CHECK(running.GetCustomSettingsGeneration() == generation + 1);
    CHECK(running.GetResourceConfigContent() == next_profile);
    CHECK(running.GetCustomSetting("Game.Value") == "after");
    CHECK(running.GetCustomSetting("Game.Local") == "preference");
    CHECK(running.GetCustomSetting("Game.CliMode") == "live");
    CHECK(running.GetCustomSetting("Game.Explicit") == "  keep + exact  ");
    CHECK_FALSE(running.FindCustomSetting("Game.Removed"));

    GlobalSettings copied {false};
    copied.CopyFrom(running);
    GlobalSettings copied_candidate {false};
    copied_candidate.SetupResourceConfig(next_profile);
    copied_candidate.ApplyStartupOverrides(copied);
    CHECK(copied_candidate.Common.NonInteractive);
    CHECK(copied_candidate.GetCustomSetting("Game.Explicit") == "  keep + exact  ");
    copied.CopyFrom(GlobalSettings {false});
    GlobalSettings cleared_candidate {false};
    cleared_candidate.SetupResourceConfig(next_profile);
    cleared_candidate.ApplyStartupOverrides(copied);
    CHECK_FALSE(cleared_candidate.Common.NonInteractive);
    CHECK(cleared_candidate.GetCustomSetting("Game.Explicit") == "profile");
}

TEST_CASE("ResourceConfigurationRequiresFreshSettings", "[settings]")
{
    GlobalSettings settings {false};

    SECTION("ResourceProfileCannotBeAppliedTwice")
    {
        settings.SetupResourceConfig("Audio.MixRate=7\n");
    }

    SECTION("EarlierConfigCannotBeReplaced")
    {
        ConfigFile config {"Audio.MixRate=7\n"};
        settings.ApplyConfigFile(config, "");
    }

    SECTION("EarlierRuntimeGameValuesCannotBeReplaced")
    {
        settings.SetRuntimeSetting("Game.Keep", "value");
    }

    SECTION("EarlierWritableRootCannotBeReplaced")
    {
        settings.ApplyWritableRoot("keep-root");
    }

    SECTION("EarlierResourceDeclarationsCannotBeReplaced")
    {
        ConfigFile config {"[ResourcePack]\nName=KeepPack\n"};
        settings.ApplyConfigFile(config, "");
    }

    SECTION("PackagedIdentityCannotPrecedeResourceProfile")
    {
        settings.ApplyAutoSettings("Prior_Runtime");
    }

    SECTION("ReferenceDefaultsCannotPrecedeResourceProfile")
    {
        settings.SetupDefaultSettings();
    }

    SECTION("AutoSettingsCannotPrecedeResourceProfile")
    {
        settings.ApplyAutoSettings({});
    }

    auto raw_before {settings.GetResourceConfigContent()};
    int32_t mix_rate_before {settings.Audio.MixRate};
    CHECK_THROWS_AS(settings.SetupResourceConfig("Game.New=next\n"), VerificationException);
    CHECK(settings.GetResourceConfigContent() == raw_before);
    CHECK(settings.Audio.MixRate == mix_rate_before);
    CHECK_FALSE(settings.FindCustomSetting("Game.New"));
}

TEST_CASE("PackagedRuntimeIdentityFollowsSettingsSnapshot")
{
    GlobalSettings settings {false};
    string runtime_name {"Published_Headless_Variant"};
    settings.ApplyAutoSettings(runtime_name);
    runtime_name = "changed-source";

    CHECK(settings.Common.Packaged);
    CHECK(settings.GetPackagedRuntimeName() == "Published_Headless_Variant");
    settings.ApplyAutoSettings(settings.GetPackagedRuntimeName());
    CHECK(settings.GetPackagedRuntimeName() == "Published_Headless_Variant");

    GlobalSettings copied {false};
    copied.CopyFrom(settings);
    CHECK(copied.GetPackagedRuntimeName() == "Published_Headless_Variant");
    CHECK_FALSE(copied.HasEngineSettingsChanges(settings));

    GlobalSettings candidate {false};
    candidate.ApplyAutoSettings("Another_Runtime");
    CHECK(candidate.Common.Packaged);
    CHECK(settings.HasEngineSettingsChanges(candidate));
    candidate.ApplyStartupOverrides(settings);
    CHECK(candidate.GetPackagedRuntimeName() == "Published_Headless_Variant");
    CHECK_FALSE(settings.HasEngineSettingsChanges(candidate));

    GlobalSettings empty_game_settings {false};
    string_view name_before {settings.GetPackagedRuntimeName()};
    settings.ApplyGameSettings(empty_game_settings);
    CHECK(settings.Common.Packaged);
    CHECK(settings.GetPackagedRuntimeName() == "Published_Headless_Variant");
    CHECK(settings.GetPackagedRuntimeName().data() == name_before.data());

    copied.CopyFrom(GlobalSettings {false});
    CHECK_FALSE(copied.Common.Packaged);
    CHECK(copied.GetPackagedRuntimeName().empty());
}

TEST_CASE("ResourceConfigReaderLeavesCompatibilityToBootstrap")
{
    string directory {MakeTempSettingsDir("metadata_reader_policy")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(directory); })};
    REQUIRE(fs::create_directories(directory));
    string content {"#different-runtime\nCommon.GameVersion=reader-content\n"};
    REQUIRE(fs::write_file(strex(directory).combine_path("Selected.fomain-client").str(), content));
    FileSystem metadata_source {};
    metadata_source.AddDirSource(directory, true);

    CHECK(ReadResourceConfig(metadata_source, false) == content);
    CHECK(ReadResourceConfig(metadata_source, true) == content);
}

TEST_CASE("InvalidLocalSettingKeepsRuntimeAndSavedValuesConsistent", "[settings]")
{
    string directory {MakeTempSettingsDir("invalid_local_setting")};
    auto cleanup {scope_exit([&directory]() noexcept { (void)fs::remove_dir_tree(directory); })};
    CacheStorage cache {fs::make_writable_path(directory, "Cache")};
    cache.SetString(LOCAL_CONFIG_NAME, "Audio.MixRate = abc\n");
    REQUIRE(cache.GetString(LOCAL_CONFIG_NAME) == "Audio.MixRate = abc\n");

    char program[] {"lf_tests"};
    vector<CommandLineArg> args {program};

    for (bool baking_mode : {false, true}) {
        CAPTURE(baking_mode);
        GlobalSettings settings {baking_mode};
        settings.SetupResourceConfig("Common.CachePath = Cache\nAudio.MixRate = 7\n");
        settings.ApplyWritableRoot(directory);
        REQUIRE(settings.Audio.MixRate == 7);
        auto before {settings.FindSettingValue("Audio.MixRate")};
        REQUIRE(before);
        REQUIRE(*before == "7");

        auto warnings {CollectLog([&] { ApplyAppSettingsOverrides(settings, CommandLineArgs {args}); }, true)};
        REQUIRE(warnings.size() == 1);
        CHECK(warnings.front().find("Saved option is skipped: Audio.MixRate does not accept its value") != string::npos);
        CHECK(settings.Audio.MixRate == 7);

        auto after {settings.FindSettingValue("Audio.MixRate")};
        REQUIRE(after);
        CHECK(*after == strex("{}", settings.Audio.MixRate).str());

        if (baking_mode) {
            auto saved {settings.Save()};
            REQUIRE(saved.contains("Audio.MixRate"));
            CHECK(saved.at("Audio.MixRate") == *after);
        }
    }
}

TEST_CASE("SettingValueParsingPreservesValidOperationsAndRejectedValues", "[settings]")
{
    GlobalSettings settings {true};
    settings.SetupDefaultSettings();
    CHECK(settings.Common.SecretSettingTokens == vector<string> {"secret", "token", "password", "apikey"});
    settings.SetSettingValue("Audio.MixRate", "7");
    settings.SetSettingValue("Audio.MixRate", "+3");
    CHECK(settings.Audio.MixRate == 10);
    CHECK_THROWS(settings.SetSettingValue("Audio.MixRate", "abc"));
    CHECK(settings.Audio.MixRate == 10);
    REQUIRE(settings.FindSettingValue("Audio.MixRate"));
    CHECK(*settings.FindSettingValue("Audio.MixRate") == "10");

    settings.SetSettingValue("Common.NonInteractive", "True");
    CHECK_THROWS(settings.SetSettingValue("Common.NonInteractive", "invalid"));
    CHECK(settings.Common.NonInteractive);
    settings.SetSettingValue("Common.NonInteractive", "False");
    CHECK_FALSE(settings.Common.NonInteractive);

    auto flags {AnyData::ParseValue("True False", false, true, AnyData::ValueType::Bool)};
    REQUIRE(flags.AsArray().Size() == 2);
    CHECK(flags.AsArray()[0].AsBool());
    CHECK_FALSE(flags.AsArray()[1].AsBool());
    CHECK_THROWS(AnyData::ParseValue("True invalid", false, true, AnyData::ValueType::Bool));

    settings.SetSettingValue("Common.SecretSettingTokens", "first second");
    CHECK(settings.Common.SecretSettingTokens == vector<string> {"first", "second"});
    settings.SetSettingValue("Common.SecretSettingTokens", "+third");
    CHECK(settings.Common.SecretSettingTokens == vector<string> {"first", "second", "third"});
}

TEST_CASE("BuiltinSettingTypesPreserveStagedValues", "[settings]")
{
    GlobalSettings settings {true};
    settings.SetupDefaultSettings();

    SECTION("Float")
    {
        CHECK(settings.View.MapRenderTargetScale == 1.0f);
        CHECK_FALSE(settings.FindSettingValue("View.MapRenderTargetScale"));
        CHECK_THROWS(settings.SetSettingValue("View.MapRenderTargetScale", "invalid"));
        CHECK(settings.View.MapRenderTargetScale == 1.0f);
        CHECK_FALSE(settings.FindSettingValue("View.MapRenderTargetScale"));
        CHECK_FALSE(settings.Save().contains("View.MapRenderTargetScale"));

        settings.SetSettingValue("View.MapRenderTargetScale", "1.5");
        settings.SetSettingValue("View.MapRenderTargetScale", "+0.25");
        CHECK(settings.View.MapRenderTargetScale == 1.75f);
        CHECK_THROWS(settings.SetSettingValue("View.MapRenderTargetScale", "invalid"));
        CHECK(settings.View.MapRenderTargetScale == 1.75f);
        auto stored {settings.FindSettingValue("View.MapRenderTargetScale")};
        REQUIRE(stored);
        CHECK(*stored == strex("{}", settings.View.MapRenderTargetScale).str());
        CHECK(settings.Save().at("View.MapRenderTargetScale") == *stored);
    }

    SECTION("Int64")
    {
        CHECK(settings.Server.EntityStartId == 10000000001LL);
        CHECK_FALSE(settings.FindSettingValue("Server.EntityStartId"));
        CHECK_THROWS(settings.SetSettingValue("Server.EntityStartId", "invalid"));
        CHECK(settings.Server.EntityStartId == 10000000001LL);
        CHECK_FALSE(settings.FindSettingValue("Server.EntityStartId"));
        CHECK_FALSE(settings.Save().contains("Server.EntityStartId"));

        settings.SetSettingValue("Server.EntityStartId", "10000000001");
        settings.SetSettingValue("Server.EntityStartId", "+8");
        CHECK(settings.Server.EntityStartId == 10000000009LL);
        CHECK_THROWS(settings.SetSettingValue("Server.EntityStartId", "invalid"));
        CHECK(settings.Server.EntityStartId == 10000000009LL);
        auto stored {settings.FindSettingValue("Server.EntityStartId")};
        REQUIRE(stored);
        CHECK(*stored == "10000000009");
        CHECK(settings.Save().at("Server.EntityStartId") == *stored);
    }
}

FO_END_NAMESPACE
