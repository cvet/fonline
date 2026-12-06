// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "SettingsStorage.h"

FO_BEGIN_NAMESPACE

TEST_CASE("SettingsStorage")
{
    // Uses the real platform backend (registry on Windows, file store elsewhere) under a dedicated application
    // name so it never touches a tool's real settings. Every key is removed after use to leave no residue
    SettingsStorage store {"Test_SettingsStorage"};

    for (string_view key : {"str", "multiline", "int", "bool_true", "bool_false", "float"}) {
        store.Remove(key);
    }

    SECTION("StringRoundtrip")
    {
        store.SetString("str", "hello settings");

        CHECK(store.HasKey("str"));
        CHECK(store.GetString("str") == "hello settings");

        store.Remove("str");
    }

    SECTION("MultilineBlobRoundtrip")
    {
        // The ImGui layout blob is multi-line text and must survive the round-trip verbatim
        string blob {"[Window][Preview]\nPos=10,20\nSize=300,400\n\n[Window][List]\nPos=0,0\n"};
        store.SetString("multiline", blob);

        CHECK(store.GetString("multiline") == blob);

        store.Remove("multiline");
    }

    SECTION("TypedRoundtrip")
    {
        store.SetInt("int", -12345);
        store.SetBool("bool_true", true);
        store.SetBool("bool_false", false);
        store.SetFloat("float", 2.5);

        CHECK(store.GetInt("int") == -12345);
        CHECK(store.GetBool("bool_true"));
        CHECK_FALSE(store.GetBool("bool_false"));
        CHECK(store.GetFloat("float") == 2.5);

        store.Remove("int");
        store.Remove("bool_true");
        store.Remove("bool_false");
        store.Remove("float");
    }

    SECTION("MissingKeysReturnDefaults")
    {
        CHECK_FALSE(store.HasKey("missing"));
        CHECK(store.GetString("missing", "fallback") == "fallback");
        CHECK(store.GetInt("missing", 77) == 77);
        CHECK(store.GetBool("missing", true));
        CHECK(store.GetFloat("missing", 1.5) == 1.5);
    }

#if FO_WINDOWS
    SECTION("ATestRunKeepsItsOwnStore")
    {
        REQUIRE(IsTestingInProgress);

        string tool_key {strex("Software\\{}\\Test_SettingsStorage", FO_NICE_NAME).str()};
        string test_key {tool_key + ".Tests"};

        store.SetString("str", "scoped");

        // The value lands in the store of the test run, not in the store a tool of the same name would read
        CHECK(winapi::registry_read_value(test_key, "str") == optional<string> {"scoped"});
        CHECK_FALSE(winapi::registry_read_value(tool_key, "str").has_value());

        store.Remove("str");
    }
#endif

    SECTION("RemoveClearsKey")
    {
        store.SetString("str", "temp");
        REQUIRE(store.HasKey("str"));

        store.Remove("str");

        CHECK_FALSE(store.HasKey("str"));
        CHECK(store.GetString("str", "def") == "def");
    }
}

FO_END_NAMESPACE
