// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "catch_amalgamated.hpp"

#include "AngelScriptBackend.h"
#include "AngelScriptContext.h"
#include "AngelScriptHelpers.h"
#include "AngelScriptScripting.h"
#include "Baker.h"
#include "DataSerialization.h"
#include "Server.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

namespace
{
    static auto AngelScriptEntityOpsMakeSettings() -> GlobalSettings
    {
        auto settings {GlobalSettings(false)};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedServerSettings(settings);
        BakerTests::OverrideSetting(settings.DataBase.CustomCollections, vector<string> {"test_collection:Int"});

        return settings;
    }

    static auto MakeEntityOpsMetadataBlob() -> vector<uint8_t>
    {
        return BakerTests::MakeMetadataBlob({
            {"Entity", {{"CoverageTarget"}, {"CoverageLeaf"}, {"CoverageProtoTarget", "HasAbstract", "HasProtos", "HasStatics"}}},
            {"EntityHolder",
                {
                    {"Server", "Critter", "CoverageTarget", "CoverageItem", "Persistent"},
                    {"Server", "Critter", "CoverageProtoTarget", "CoverageProto", "Persistent"},
                    {"Server", "CoverageTarget", "CoverageLeaf", "CoverageLeaf", "Persistent"},
                }},
            {"FixedType", {{"CoverageFixed"}}},
            {"Property",
                {
                    {"CoverageTarget", "Common", "int32", "MutableScore", "Mutable", "PublicSync"},
                    {"CoverageTarget", "Common", "int32", "ReadOnlyScore"},
                    {"CoverageTarget", "Common", "int32[]", "ScoreHistory", "Mutable", "NoSync"},
                    {"CoverageTarget", "Client", "int32", "ClientScore"},
                    {"CoverageTarget", "Common", "int32", "VirtualScore", "Mutable", "Virtual"},
                    {"CoverageTarget", "Common", "bool", "Marker", "Mutable", "PublicSync", "Component"},
                    {"CoverageTarget", "Common", "int32", "Marker.Step", "Mutable", "PublicSync"},
                    {"CoverageProtoTarget", "Common", "bool", "ProtoMarker", "Mutable", "PublicSync", "Component"},
                    {"CoverageProtoTarget", "Common", "int32", "ProtoMarker.Step", "Mutable", "PublicSync"},
                    {"CoverageFixed", "Common", "int32", "Marker", "Mutable", "Persistent", "PublicSync"},
                    {"CoverageFixed", "Common", "int32[]", "History", "Mutable", "Persistent", "NoSync"},
                    {"CoverageFixed", "Common", "bool", "FixedMarker", "Mutable", "Persistent", "PublicSync", "Component"},
                    {"CoverageFixed", "Common", "int32", "FixedMarker.Step", "Mutable", "Persistent", "PublicSync"},
                    {"Game", "Server", "bool", "CoverageClock", "Mutable", "Component"},
                    {"Game", "Server", "int32", "CoverageClock.Step", "Mutable"},
                }},
            {"Event",
                {
                    {"CoverageTarget", "OnCoveragePulse", "int32", "0", "value"},
                    {"CoverageTarget", "OnCoverageRefPulse", "int32&", "0", "value", "string&", "0", "text"},
                    {"Game", "OnCoverageTick", "int32", "0", "value"},
                }},
        });
    }

    static auto AngelScriptEntityOpsMakeScriptBinary(const FileSystem& metadata_resources) -> vector<uint8_t>
    {
        BakerServerEngine compiler_engine {metadata_resources};

        auto script_source {string(R"(

namespace EntityOps
{
    class ConstAssignedObject
    {
        int Value = 0;
    }

    const int[] ConstAssignedInts;
    const ConstAssignedObject ConstAssignedObjectHandle;

    [[ModuleInit]]
    void InitConstGlobalCoverage()
    {
        array<int> flags = {42};

        Game.SetConstGlobalVar(ConstAssignedInts, flags);

        ConstAssignedObject holder = ConstAssignedObject();
        holder.Value = 78;
        Game.SetConstGlobalVar(ConstAssignedObjectHandle, holder);
    }

    // ========== Entity Base Operations ==========

    int TestSetConstGlobalVarAssignedValues()
    {
        if (ConstAssignedInts.length() != 1) return -3;
        if (ConstAssignedInts[0] != 42) return -4;
        if (ConstAssignedObjectHandle is null) return -5;
        if (ConstAssignedObjectHandle.Value != 78) return -6;

        return 0;
    }

    void TestSetConstGlobalVarFrozenThrows()
    {
        array<int> values = {77};
        Game.SetConstGlobalVar(ConstAssignedInts, values);
    }

    void TestGlobalGetterImGuiUnavailableThrows()
    {
        ImGui.Text("headless context probe");
    }

    int TestEntityEquality()
    {
        Critter cr1 = Game.CreateCritter("TestCritter".hstr(), false);
        Critter cr2 = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr1 is null || cr2 is null) return -1;

        // Same entity reference should be equal
        Critter? cr1ref = cr1;
        if (cr1 !is cr1ref) return -2;

        // Different entities should not be equal
        if (cr1 is cr2) return -3;

        // Null checks
        Critter? nullCr = null;
        if (cr1 is nullCr) return -4;

        Game.DestroyCritter(cr1);
        Game.DestroyCritter(cr2);
        return 0;
    }

    int TestEntityDestroyState()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        if (cr.IsDestroyed) return -2;
        if (cr.IsDestroying) return -3;

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestEntityName()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        // Entity should have a name
        string name = cr.Name;
        if (name.isEmpty()) return -2;

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestEntityProtoAccess()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        Item item = cr.AddItem("TestItem".hstr());
        if (item is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        if (cr.ProtoId != "TestCritter".hstr()) return -3;
        if (item.ProtoId != "TestItem".hstr()) return -4;

        ProtoCritter crProto = cr.Proto;
        if (crProto is null) return -5;
        if (crProto.ProtoId != cr.ProtoId) return -6;

        ProtoItem itemProto = item.Proto;
        if (itemProto is null) return -7;
        if (itemProto.ProtoId != item.ProtoId) return -8;

        if (!Game.CheckProtoCritter("TestCritter".hstr())) return -9;
        if (Game.CheckProtoCritter("MissingCritter".hstr())) return -10;

        ProtoCritter gameCrProto = Game.GetProtoCritter("TestCritter".hstr());
        if (gameCrProto is null) return -11;
        if (gameCrProto.ProtoId != "TestCritter".hstr()) return -12;

        if (!Game.CheckProtoItem("TestItem".hstr())) return -13;
        if (Game.CheckProtoItem("MissingItem".hstr())) return -14;

        ProtoItem gameItemProto = Game.GetProtoItem("TestItem".hstr());
        if (gameItemProto is null) return -15;
        if (gameItemProto.ProtoId != "TestItem".hstr()) return -16;

        array<ProtoCritter> critterProtos = Game.GetProtoCritters();
        if (critterProtos.length() == 0) return -17;

        array<ProtoItem> itemProtos = Game.GetProtoItems();
        if (itemProtos.length() < 2) return -18;

        bool foundItem2 = false;
        for (uint i = 0; i < itemProtos.length(); i++)
        {
            if (itemProtos[i].ProtoId == "TestItem2".hstr())
            {
                foundItem2 = true;
                break;
            }
        }
        if (!foundItem2) return -19;

        Game.DestroyCritter(cr);
        return 0;
    }

    void TestMissingCritterProtoThrows()
    {
        Game.GetProtoCritter("MissingCritter".hstr());
    }

    void TestMissingItemProtoThrows()
    {
        Game.GetProtoItem("MissingItem".hstr());
    }

    int TestItemContainerOps()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        Item item1 = cr.AddItem("TestItem".hstr());
        Item item2 = cr.AddItem("TestItem2".hstr());
        if (item1 is null || item2 is null) return -2;

        // Both items should be in critter's inventory
        array<Item> items = cr.GetItems();
        if (items.length() < 2) return -3;

        // Item should know its owner
        Critter? owner1 = item1.GetCritter();
        if (owner1 is null) return -4;
        if (owner1.Id != cr.Id) return -5;

        Critter? owner2 = item2.GetCritter();
        if (owner2 is null) return -6;
        if (owner2.Id != cr.Id) return -7;

        // Item ids should be different
        if (item1.Id == item2.Id) return -8;

        Game.DestroyCritter(cr);
        return 0;
    }

    // ========== Reflection Operations ==========

    int TestReflectionBasicTypes()
    {
        // Check module info
        array<string> modules = reflection::getLoadedModules();
        if (modules.isEmpty()) return -1;

        string currentMod = reflection::getCurrentModule();
        if (currentMod.isEmpty()) return -2;

        return 0;
    }

    int TestReflectionEnums()
    {
        // Get global enums
        array<reflection::type> globalEnums = reflection::getGlobalEnums();
        if (globalEnums.isEmpty()) return -1;

        // Verify at least one enum exists
        reflection::type firstEnum = globalEnums[0];
        if (firstEnum is null) return -2;

        string enumName = firstEnum.name;
        if (enumName.isEmpty()) return -3;

        return 0;
    }





    // ========== Enum Parsing ==========

    int TestEnumParsing()
    {
        // Parse a generic enum value via Game method
        int val = Game.ParseGenericEnum("CritterFindType", "Players");
        if (val != 1) return -1;

        // Enum to string via Game method
        string s = Game.EnumToString(CritterFindType::Players);
        if (s.isEmpty()) return -2;

        string sFull = Game.EnumToString(CritterFindType::Players, true);
        if (sFull.isEmpty()) return -3;

        // Different find types should have different string representations
        string sNonPlayers = Game.EnumToString(CritterFindType::NonPlayers);
        if (s == sNonPlayers) return -4;

        return 0;
    }

    // ========== Assert and Exception Operations ==========

    int TestExceptionCount()
    {
        int globalBefore = GetGlobalExceptionCount();
        int contextBefore = GetContextExceptionCount();

        // These should be non-negative
        if (globalBefore < 0) return -1;
        if (contextBefore < 0) return -2;

        return 0;
    }

 )") + R"(
    // ========== Database Operations ==========

    int TestDatabaseHasRecord()
    {
        // Create a critter to get a valid ident
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        // Check for record - critter should be in DB since it's persistent
        bool exists = Game.DbHasEntity(cr);
        // Just verify it doesn't crash

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestDatabaseGetAllRecordIds()
    {
        // Get all record ids from a collection (may be empty)
        array<ident> ids = Game.DbGetAllRecordIds("test_collection".hstr());
        // Just verify no crash, collection likely empty

        return 0;
    }

    // ========== Time Event Operations ==========

    bool timeEventFired = false;

    [[TimeEvent]]
    void OnTimeEvent(Critter cr)
    {
        timeEventFired = true;
    }

    int TestTimeEventCreation()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        // Start a time event (60 seconds delay, place=3 means seconds)
        uint32 eventId = cr.StartTimeEvent(timespan(60, 3), OnTimeEvent);
        if (eventId == 0) return -2;

        // Count should be 1
        int count = cr.CountTimeEvent(eventId);
        if (count != 1) return -3;

        // Stop it
        cr.StopTimeEvent(eventId);

        // Count should be 0
        int countAfter = cr.CountTimeEvent(eventId);
        if (countAfter != 0) return -4;

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestTimeEventByFunction()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        // Start by function ref
        uint32 eventId = cr.StartTimeEvent(timespan(30, 3), OnTimeEvent);
        if (eventId == 0) return -2;

        // Count by function
        int count = cr.CountTimeEvent(OnTimeEvent);
        if (count < 1) return -3;

        // Stop by function
        cr.StopTimeEvent(OnTimeEvent);

        int countAfter = cr.CountTimeEvent(OnTimeEvent);
        if (countAfter != 0) return -4;

        Game.DestroyCritter(cr);
        return 0;
    }

    // ========== Advanced Array Operations ==========

    int TestStringArrayOps()
    {
        string[] arr = {"banana", "apple", "cherry", "date"};

        if (arr.length() != 4) return -1;

        // Sort ascending
        arr.sortAsc();
        if (arr[0] != "apple") return -2;
        if (arr[1] != "banana") return -3;
        if (arr[2] != "cherry") return -4;
        if (arr[3] != "date") return -5;

        // Sort descending
        arr.sortDesc();
        if (arr[0] != "date") return -6;

        // Find
        int idx = arr.find("cherry");
        if (idx < 0) return -7;

        // Reverse
        arr.reverse();
        if (arr[0] != "apple") return -8;

        return 0;
    }

    int TestArrayOfArrays()
    {
        array<array<int>> matrix = {};

        for (int i = 0; i < 3; i++)
        {
            int[] row = {};
            for (int j = 0; j < 3; j++)
            {
                row.insertLast(i * 3 + j);
            }
            matrix.insertLast(row);
        }

        if (matrix.length() != 3) return -1;
        if (matrix[0].length() != 3) return -2;
        if (matrix[1][1] != 4) return -3;
        if (matrix[2][2] != 8) return -4;

        return 0;
    }

    int TestArrayResize()
    {
        int[] arr = {1, 2, 3};

        arr.resize(6);
        if (arr.length() != 6) return -1;
        if (arr[0] != 1) return -2;
        if (arr[3] != 0) return -3;

        arr.resize(1);
        if (arr.length() != 1) return -4;
        if (arr[0] != 1) return -5;

        arr.resize(0);
        if (!arr.isEmpty()) return -6;

        return 0;
    }

    int TestArrayInsertRemove()
    {
        int[] arr = {};

        // Build up
        for (int i = 0; i < 10; i++)
        {
            arr.insertLast(i * 10);
        }
        if (arr.length() != 10) return -1;

        // Insert in middle
        arr.insertAt(5, 999);
        if (arr.length() != 11) return -2;
        if (arr[5] != 999) return -3;

        // Remove from middle
        arr.removeAt(5);
        if (arr.length() != 10) return -4;
        if (arr[5] != 50) return -5;

        // Remove last repeatedly
        while (!arr.isEmpty())
        {
            arr.removeLast();
        }
        if (!arr.isEmpty()) return -6;

        return 0;
    }

 )" + R"(

    // ========== Advanced Dict Operations ==========

    int TestDictClone()
    {
        dict<string, int> original = {};
        original.set("a", 1);
        original.set("b", 2);
        original.set("c", 3);

        dict<string, int> copy = original.clone();

        if (copy.length() != 3) return -1;
        if (copy.get("a") != 1) return -2;
        if (copy.get("b") != 2) return -3;

        // Modify original, copy should be unchanged
        original.set("a", 100);
        if (copy.get("a") != 1) return -4;

        return 0;
    }

    int TestDictGetDefault()
    {
        dict<string, int> d = {};
        d.set("exists", 42);

        // Get existing key with default overload
        int val = d.get("exists", 0);
        if (val != 42) return -1;

        // Get missing key with default
        int def = d.get("missing", -999);
        if (def != -999) return -2;

        return 0;
    }

    int TestDictGetKeysValues()
    {
        dict<string, int> d = {};
        d.set("x", 10);
        d.set("y", 20);
        d.set("z", 30);

        array<string> keys = d.getKeys();
        if (keys.length() != 3) return -1;

        // Verify keys contain expected values
        bool foundX = false, foundY = false, foundZ = false;
        for (int i = 0; i < keys.length(); i++)
        {
            if (keys[i] == "x") foundX = true;
            if (keys[i] == "y") foundY = true;
            if (keys[i] == "z") foundZ = true;
        }
        if (!foundX || !foundY || !foundZ) return -2;

        return 0;
    }

    int TestDictWithHstring()
    {
        dict<hstring, int> d = {};
        hstring key1 = "TestKey1".hstr();
        hstring key2 = "TestKey2".hstr();

        d.set(key1, 100);
        d.set(key2, 200);

        if (d.length() != 2) return -1;
        if (!d.exists(key1)) return -2;
        if (d.get(key1) != 100) return -3;
        if (d.get(key2) != 200) return -4;

        d.remove(key1);
        if (d.exists(key1)) return -5;
        if (d.length() != 1) return -6;

        return 0;
    }

    // ========== Advanced String Operations ==========

    int TestStringSplit()
    {
        string s = "one,two,three,four";
        array<string> parts = s.split(",");

        if (parts.length() != 4) return -1;
        if (parts[0] != "one") return -2;
        if (parts[1] != "two") return -3;
        if (parts[3] != "four") return -4;

        return 0;
    }

    int TestStringJoin()
    {
        string[] parts = {"hello", "world", "test"};
        string joined = " ".join(parts);

        if (joined != "hello world test") return -1;

        string[] empty = {};
        string joinedEmpty = ",".join(empty);
        if (!joinedEmpty.isEmpty()) return -2;

        return 0;
    }

    int TestStringFindOperations()
    {
        string s = "abcdefabcdef";

        // findFirstOf
        int pos1 = s.findFirstOf("de");
        if (pos1 != 3) return -1;

        // findLastOf - the default start scans back from the end of the string
        int pos2 = s.findLastOf("de");
        if (pos2 != 10) return -2;

        // findFirstNotOf
        int pos3 = s.findFirstNotOf("abc");
        if (pos3 != 3) return -3;

        // findLastNotOf - the default start scans back from the end of the string
        int pos4 = s.findLastNotOf("def");
        if (pos4 < 0) return -4;

        return 0;
    }

    int TestStringConversions()
    {
        // int to string
        string s1 = "" + 42;
        if (s1 != "42") return -1;

        // float to string
        string s2 = "" + 3.14f;
        if (s2.isEmpty()) return -2;

        // Parse back
        if ("123".toInt() != 123) return -3;
        if ("-456".toInt() != -456) return -4;

        // Float parse
        float f = "2.5".toFloat();
        if (f < 2.4f || f > 2.6f) return -5;

        return 0;
    }

    int TestStringReplaceAll()
    {
        string s = "aaa bbb aaa bbb aaa";
        string result = s.replace("aaa", "x");
        if (result != "x bbb x bbb x") return -1;

        // Replace with empty
        string result2 = s.replace("bbb", "");
        if (result2 != "aaa  aaa  aaa") return -2;

        return 0;
    }

    // ========== Multiple Critter Operations ==========

    int TestMultipleCritterLifecycle()
    {
        array<Critter> critters = {};

        // Create 10 critters
        for (int i = 0; i < 10; i++)
        {
            Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
            if (cr is null) return -(i + 1);
            critters.insertLast(cr);
        }

        // All should have unique ids
        for (int i = 0; i < critters.length(); i++)
        {
            for (int j = i + 1; j < critters.length(); j++)
            {
                if (critters[i].Id == critters[j].Id) return -20;
            }
        }

        // The non-player registry query should include them
        array<Critter> allNpc = Game.GetCritters(CritterFindType::NonPlayers);
        if (allNpc.length() < 10) return -30;

        // Destroy all
        Game.DestroyCritters(critters);

        return 0;
    }

    // ========== Critter Properties Access ==========

    int TestCritterPropertyAccess()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        // Access Id
        ident id = cr.Id;
        if (id.value == 0) return -2;

        // A plain critter is not player-controlled
        if (cr.ControlledByPlayer) return -3;

        // Check direction
        hdir dir = cr.Dir.hex;
        // Default direction should be valid (0-5 for hex)

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestGeneratedPropertyAccessors()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        cr.ScaleFactor = 14;
        if (cr.ScaleFactor != 14) {
            Game.DestroyCritter(cr);
            return -2;
        }

        ProtoCritter crProto = cr.Proto;
        if (crProto is null) {
            Game.DestroyCritter(cr);
            return -3;
        }
        if (crProto.ScaleFactor < 0) {
            Game.DestroyCritter(cr);
            return -4;
        }

        Item item = cr.AddItem("TestItem".hstr());
        if (item is null) {
            Game.DestroyCritter(cr);
            return -5;
        }

        item.Hidden = true;
        if (!item.Hidden) {
            Game.DestroyCritter(cr);
            return -6;
        }

        hstring pic = "GeneratedPic".hstr();
        item.PicMap = pic;
        if (item.PicMap != pic) {
            Game.DestroyCritter(cr);
            return -7;
        }

        ProtoItem itemProto = item.Proto;
        if (itemProto is null) {
            Game.DestroyCritter(cr);
            return -8;
        }
        hstring protoPic = itemProto.PicMap;
        if (protoPic == pic) {
            Game.DestroyCritter(cr);
            return -9;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    void TestGeneratedPropertyAccessDestroyedThrows()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        Game.DestroyCritter(cr);

        int scaleFactor = cr.ScaleFactor;
        if (scaleFactor < 0) return;
    }

    int TestEntityCastHelpers()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        Item item = cr.AddItem("TestItem".hstr());
        if (item is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        Entity? crEntity = cr;
        if (crEntity is null) {
            Game.DestroyCritter(cr);
            return -3;
        }

        Critter? crFromEntity = cast<Critter>(crEntity);
        if (crFromEntity is null || crFromEntity.Id != cr.Id) {
            Game.DestroyCritter(cr);
            return -4;
        }

        Item? itemFromCritterEntity = cast<Item>(crEntity);
        if (itemFromCritterEntity !is null) {
            Game.DestroyCritter(cr);
            return -5;
        }

        Entity? itemEntity = item;
        if (itemEntity is null) {
            Game.DestroyCritter(cr);
            return -6;
        }

        Item? itemFromEntity = cast<Item>(itemEntity);
        if (itemFromEntity is null || itemFromEntity.Id != item.Id) {
            Game.DestroyCritter(cr);
            return -7;
        }

        Critter? crFromItemEntity = cast<Critter>(itemEntity);
        if (crFromItemEntity !is null) {
            Game.DestroyCritter(cr);
            return -8;
        }

        AbstractItem? abstractItem = item;
        if (abstractItem is null) {
            Game.DestroyCritter(cr);
            return -9;
        }

        Item? itemFromAbstract = cast<Item>(abstractItem);
        if (itemFromAbstract is null || itemFromAbstract.Id != item.Id) {
            Game.DestroyCritter(cr);
            return -10;
        }

        StaticItem? staticFromRuntimeItem = cast<StaticItem>(itemEntity);
        if (staticFromRuntimeItem !is null) {
            Game.DestroyCritter(cr);
            return -11;
        }

        ProtoItem itemProto = item.Proto;
        if (itemProto is null) {
            Game.DestroyCritter(cr);
            return -12;
        }

        Entity? protoEntity = itemProto;
        if (protoEntity is null) {
            Game.DestroyCritter(cr);
            return -13;
        }

        ProtoItem? protoFromEntity = cast<ProtoItem>(protoEntity);
        if (protoFromEntity is null || protoFromEntity.ProtoId != item.ProtoId) {
            Game.DestroyCritter(cr);
            return -14;
        }

        Item? runtimeFromProto = cast<Item>(protoEntity);
        if (runtimeFromProto !is null) {
            Game.DestroyCritter(cr);
            return -15;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    // A prototype is an Entity to a script but a sibling of ServerEntity natively, so every argument slot that
    // promotes a script Entity has to reject one instead of handing the callee a foreign object

    void TestPrototypeAsScalarEntityArgThrows()
    {
        ProtoItem itemProto = Game.GetProtoItem("TestItem".hstr());

        Game.DbHasEntity(itemProto);
    }

    void TestPrototypeInEntityArrayThrows()
    {
        ProtoItem itemProto = Game.GetProtoItem("TestItem".hstr());
        array<Entity> entities = {itemProto};

        Game.DestroyEntities(entities);
    }

    void TestPrototypeMixedIntoEntityArrayThrows()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        ProtoItem itemProto = Game.GetProtoItem("TestItem".hstr());
        array<Entity> entities = {cr, itemProto};

        Game.DestroyEntities(entities);
    }

    int TestEntityArrayAcceptsRealEntities()
    {
        Critter cr1 = Game.CreateCritter("TestCritter".hstr(), false);
        Critter cr2 = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr1 is null || cr2 is null) return -1;

        array<Entity> entities = {cr1, cr2};
        Game.DestroyEntities(entities);

        if (!cr1.IsDestroyed) return -2;
        if (!cr2.IsDestroyed) return -3;

        return 0;
    }

    int TestEmptyEntityArrayIsAccepted()
    {
        array<Entity> entities;
        Game.DestroyEntities(entities);

        return 0;
    }

 )" + R"(
    // ========== Global Game Queries ==========

    int TestGameGetCrittersVariants()
    {
        Critter cr1 = Game.CreateCritter("TestCritter".hstr(), false);
        Critter cr2 = Game.CreateCritter("TestCritter".hstr(), false);
        Critter cr3 = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr1 is null || cr2 is null || cr3 is null) return -1;

        // Get NPCs
        array<Critter> npcs = Game.GetCritters(CritterFindType::NonPlayers);
        if (npcs.length() < 3) return -2;

        // Get by Any
        array<Critter> all = Game.GetCritters(CritterFindType::Any);
        if (all.length() < 3) return -3;

        // Player control moves one critter from the NPC query to the player query
        cr1.MakeControllable(true);

        array<Critter> players = Game.GetCritters(CritterFindType::Players);
        bool playerFound = false;

        for (uint i = 0; i < players.length(); i++) {
            if (!players[i].ControlledByPlayer) return -4;
            if (players[i].Id == cr1.Id) playerFound = true;
        }

        if (!playerFound) return -5;

        array<Critter> npcs2 = Game.GetCritters(CritterFindType::NonPlayers);
        if (npcs2.length() + 1 != npcs.length()) return -6;

        array<Critter> all2 = Game.GetCritters(CritterFindType::Any);
        if (all2.length() != all.length()) return -7;

        // Only NPCs can be destroyed
        cr1.MakeControllable(false);

        array<Critter> toDestroy = {cr1, cr2, cr3};
        Game.DestroyCritters(toDestroy);
        return 0;
    }

    // ========== Item Multi-operations ==========

    int TestItemMultipleTypes()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        // Add items of different types
        Item item1 = cr.AddItem("TestItem".hstr());
        Item item2 = cr.AddItem("TestItem2".hstr());
        if (item1 is null || item2 is null) return -2;

        // Items should have different proto ids
        if (item1.ProtoId == item2.ProtoId) return -3;

        // Get all items on critter
        array<Item> allItems = cr.GetItems();
        if (allItems.length() < 2) return -4;

        // Destroy one type
        array<Item> destroyedItems = cr.GetItems("TestItem".hstr());

        for (uint i = 0; i < destroyedItems.length(); i++) {
            Game.DestroyItem(destroyedItems[i]);
        }

        // Check remaining
        array<Item> remaining = cr.GetItems();
        // Should still have TestItem2
        bool hasItem2 = false;
        for (int i = 0; i < remaining.length(); i++)
        {
            if (remaining[i].ProtoId == "TestItem2".hstr())
            {
                hasItem2 = true;
                break;
            }
        }
        if (!hasItem2) return -5;

        Game.DestroyCritter(cr);
        return 0;
    }

 )" + R"(
    // ========== Comprehensive Game Log/Misc ==========

    int TestGameLogging()
    {
        // Test various log calls
        Game.Log("Entity ops test: basic log");
        Game.Log("Entity ops test: number " + 42);
        Game.Log("Entity ops test: float " + 3.14f);
        Game.Log("Entity ops test: bool " + true);

        return 0;
    }

    int TestHstringOperations()
    {
        hstring h1 = "TestString1".hstr();
        hstring h2 = "TestString2".hstr();
        hstring h3 = "TestString1".hstr();

        // Equal hstrings
        if (h1 != h3) return -1;

        // Different hstrings
        if (h1 == h2) return -2;

        // Convert to string
        string s = string(h1);
        if (s != "TestString1") return -3;

        // Empty hstring
        hstring empty;
        string emptyStr = string(empty);
        if (!emptyStr.isEmpty()) return -4;

        return 0;
    }

    int TestMathAdvanced()
    {
        // More math operations
        if (math::abs(-5.0f) != 5.0f) return -1;
        if (math::abs(5.0f) != 5.0f) return -2;

        // Floor/ceil at boundaries
        if (math::floor(3.0f) != 3.0f) return -3;
        if (math::ceil(3.0f) != 3.0f) return -4;
        if (math::floor(3.5f) != 3.0f) return -5;
        if (math::ceil(3.5f) != 4.0f) return -6;

        // Pow
        if (math::pow(2.0f, 10.0f) != 1024.0f) return -7;
        if (math::pow(3.0f, 0.0f) != 1.0f) return -8;

        // Sqrt
        if (math::sqrt(16.0f) != 4.0f) return -9;
        if (math::sqrt(1.0f) != 1.0f) return -10;

        // Trig identity: sin^2 + cos^2 = 1
        float s = math::sin(1.0f);
        float c = math::cos(1.0f);
        float sum = s * s + c * c;
        if (sum < 0.999f || sum > 1.001f) return -11;

        return 0;
    }
    int CoverageTargetVirtualScoreCalls = 0;

    [[PropertyGetter]]
    int OnCoverageTargetVirtualScore(CoverageTarget target, CoverageTargetProperty prop)
    {
        CoverageTargetVirtualScoreCalls++;

        if (target is null || prop != CoverageTargetProperty::VirtualScore) return -1;

        return 44;
    }

    int TestCustomVirtualPropertyGetter()
    {
        CoverageTargetVirtualScoreCalls = 0;
        Game.SetPropertyGetter(CoverageTargetProperty::VirtualScore, OnCoverageTargetVirtualScore);

        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        if (target.VirtualScore != 44) {
            Game.DestroyCritter(cr);
            return -3;
        }
        if (CoverageTargetVirtualScoreCalls != 1) {
            Game.DestroyCritter(cr);
            return -4;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    void TestCustomVirtualGetterNotSetThrows()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return;
        }

        int value = target.VirtualScore;
        if (value == 0) {
            Game.DestroyCritter(cr);
        }
    }

    int CoverageTargetSetterCalls = 0;
    int CoverageTargetSetterWithPropCalls = 0;
    int CoverageTargetTransformSetterCalls = 0;

    [[PropertySetter]]
    void OnCoverageTargetScoreSet(CoverageTarget target)
    {
        if (target is null) return;

        CoverageTargetSetterCalls++;
    }

    [[PropertySetter]]
    void OnCoverageTargetScoreSetWithProp(CoverageTarget target, CoverageTargetProperty prop)
    {
        if (target is null || prop != CoverageTargetProperty::MutableScore) return;

        CoverageTargetSetterWithPropCalls++;
    }

    [[PropertySetter]]
    void OnCoverageTargetScoreTransform(CoverageTarget target, CoverageTargetProperty prop, int& value)
    {
        if (target is null || prop != CoverageTargetProperty::MutableScore) return;

        CoverageTargetTransformSetterCalls++;
        value += 5;
    }

    [[PropertySetter]]
    void OnCoverageTargetInvalidScoreTransform(CoverageTarget target, int& value, CoverageTargetProperty prop)
    {
        if (target !is null || prop == CoverageTargetProperty::MutableScore) {
            value++;
        }
    }

    int TestCustomPropertySetterAndInfo()
    {
        bool isDisabled;
        bool isVirtual;
        bool isDict;
        bool isArray;
        bool isStringLike;
        string enumName;
        bool isInt;
        bool isFloat;
        bool isBool;
        int baseSize;
        bool isSynced;

        Game.GetPropertyInfo(CoverageTargetProperty::VirtualScore, isDisabled, isVirtual, isDict, isArray, isStringLike, enumName, isInt, isFloat, isBool, baseSize, isSynced);
        if (isDisabled || !isVirtual || isDict || isArray || isStringLike || !enumName.isEmpty() || !isInt || isFloat || isBool || baseSize != 4 || isSynced) return -1;

        Game.GetPropertyInfo(CoverageTargetProperty::MutableScore, isDisabled, isVirtual, isDict, isArray, isStringLike, enumName, isInt, isFloat, isBool, baseSize, isSynced);
        if (isDisabled || isVirtual || isDict || isArray || isStringLike || !enumName.isEmpty() || !isInt || isFloat || isBool || baseSize != 4 || !isSynced) return -2;

        CoverageTargetSetterCalls = 0;
        CoverageTargetSetterWithPropCalls = 0;
        CoverageTargetTransformSetterCalls = 0;
        Game.AddPropertySetter(CoverageTargetProperty::MutableScore, OnCoverageTargetScoreSet);
        Game.AddPropertySetter(CoverageTargetProperty::MutableScore, OnCoverageTargetScoreSetWithProp);
        Game.AddPropertySetter(CoverageTargetProperty::MutableScore, OnCoverageTargetScoreTransform);

        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -3;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -4;
        }

        target.MutableScore = 10;
        if (target.MutableScore != 15) {
            Game.DestroyCritter(cr);
            return -5;
        }
        if (CoverageTargetSetterCalls != 1 || CoverageTargetTransformSetterCalls != 1) {
            Game.DestroyCritter(cr);
            return -6;
        }
        if (CoverageTargetSetterWithPropCalls != 1) {
            Game.DestroyCritter(cr);
            return -7;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    void TestCustomPropertyInfoNoneThrows()
    {
        bool isDisabled;
        bool isVirtual;
        bool isDict;
        bool isArray;
        bool isStringLike;
        string enumName;
        bool isInt;
        bool isFloat;
        bool isBool;
        int baseSize;
        bool isSynced;

        Game.GetPropertyInfo(CoverageTargetProperty::None, isDisabled, isVirtual, isDict, isArray, isStringLike, enumName, isInt, isFloat, isBool, baseSize, isSynced);
    }

    void TestCustomPropertyGetterNoneThrows()
    {
        Game.SetPropertyGetter(CoverageTargetProperty::None, OnCoverageTargetVirtualScore);
    }

    void TestCustomPropertySetterNoneThrows()
    {
        Game.AddPropertySetter(CoverageTargetProperty::None, OnCoverageTargetScoreSet);
    }

    void TestCustomPropertySetterValueRefWithExtraParamThrows()
    {
        Game.AddPropertySetter(CoverageTargetProperty::MutableScore, OnCoverageTargetInvalidScoreTransform);
    }

    void TestFixedTypePropertyQueryNoneThrows()
    {
        any value = 0;
        Game.GetCoverageFixeds(CoverageFixedProperty::None, value);
    }

    void TestFixedTypePropertyQueryNonPlainThrows()
    {
        any value = 0;
        Game.GetCoverageFixeds(CoverageFixedProperty::History, value);
    }

 )" + R"(
    CoverageTarget MakeCoverageGuardTarget()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        hstring noPid;

        return cr.AddCoverageItem(noPid);
    }

    void TestCustomGetAsIntInvalidPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.GetAsInt(CoverageTargetProperty::None);
    }

    void TestCustomSetAsIntInvalidPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.SetAsInt(CoverageTargetProperty::None, 1);
    }

    void TestCustomGetAsAnyInvalidPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.GetAsAny(CoverageTargetProperty::None);
    }

    void TestCustomSetAsAnyInvalidPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        any value = 1;
        target.SetAsAny(CoverageTargetProperty::None, value);
    }

    void TestCustomGetAsIntNonPlainPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.GetAsInt(CoverageTargetProperty::ScoreHistory);
    }
 )" + R"(

    void TestCustomSetAsIntNonPlainPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.SetAsInt(CoverageTargetProperty::ScoreHistory, 1);
    }

    void TestCustomGetAsAnyNonPlainPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.GetAsAny(CoverageTargetProperty::ScoreHistory);
    }

    void TestCustomSetAsAnyNonPlainPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        any value = 1;
        target.SetAsAny(CoverageTargetProperty::ScoreHistory, value);
    }

    void TestCustomGetAsIntDisabledPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.GetAsInt(CoverageTargetProperty::ClientScore);
    }

    void TestCustomSetAsIntDisabledPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.SetAsInt(CoverageTargetProperty::ClientScore, 1);
    }

    void TestCustomGetAsAnyDisabledPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.GetAsAny(CoverageTargetProperty::ClientScore);
    }

    void TestCustomSetAsAnyDisabledPropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        any value = 1;
        target.SetAsAny(CoverageTargetProperty::ClientScore, value);
    }

    void TestCustomSetAsIntImmutablePropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        target.SetAsInt(CoverageTargetProperty::ReadOnlyScore, 1);
    }

    void TestCustomSetAsAnyImmutablePropertyThrows()
    {
        CoverageTarget target = MakeCoverageGuardTarget();
        any value = 1;
        target.SetAsAny(CoverageTargetProperty::ReadOnlyScore, value);
    }

 )" + R"(

    int TestCustomComponentAccessors()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        if (target.HasMarker) {
            Game.DestroyCritter(cr);
            return -3;
        }

        target.SetAsInt(CoverageTargetProperty::Marker, 1);
        if (!target.HasMarker) {
            Game.DestroyCritter(cr);
            return -4;
        }

        CoverageTargetMarkerComponent marker = target.Marker;
        if (marker is null) {
            Game.DestroyCritter(cr);
            return -5;
        }

        marker.Step = 77;
        if (marker.Step != 77) {
            Game.DestroyCritter(cr);
            return -6;
        }
        if (target.Marker.Step != 77) {
            Game.DestroyCritter(cr);
            return -7;
        }
        if (target.GetAsInt(CoverageTargetProperty::Marker_Step) != 77) {
            Game.DestroyCritter(cr);
            return -8;
        }

        any stepAny = "91";
        target.SetAsAny(CoverageTargetProperty::Marker_Step, stepAny);
        any readStepAny = target.GetAsAny(CoverageTargetProperty::Marker_Step);
        int stepFromAny = readStepAny;
        if (stepFromAny != 91) {
            Game.DestroyCritter(cr);
            return -9;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    void TestCustomMissingComponentThrows()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return;
        }

        CoverageTargetMarkerComponent marker = target.Marker;
        if (marker is null) return;
    }

    int CoverageTargetEventTrace = 0;

    [[Event]]
    void ClearStartSubscriptions()
    {
        Game.OnStart.UnsubscribeAll();
    }

    [[Event]]
    EventResult StopStartChain()
    {
        return EventResult::StopChain;
    }

    void SubscribeStartHandlers()
    {
        Game.OnStart.Subscribe(ClearStartSubscriptions, EventPriority::High);
        Game.OnStart.Subscribe(StopStartChain);
    }

    [[Event]]
    void OnCoveragePulseVoid(CoverageTarget target, int value)
    {
        CoverageTargetEventTrace = CoverageTargetEventTrace * 10 + 1;

        if (target !is null) {
            target.MutableScore = value + 1;
        }
    }

    [[Event]]
    EventResult OnCoveragePulseStop(CoverageTarget target, int value)
    {
        CoverageTargetEventTrace = CoverageTargetEventTrace * 10 + 2;

        if (target !is null) {
            target.MutableScore = value + 2;
        }

        return EventResult::StopChain;
    }

    int TestCustomEntityEventCallbacks()
    {
        CoverageTargetEventTrace = 0;

        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        if (target.OnCoveragePulse.Fire(1) != EventResult::ContinueChain) {
            Game.DestroyCritter(cr);
            return -3;
        }
        if (CoverageTargetEventTrace != 0) {
            Game.DestroyCritter(cr);
            return -4;
        }

        target.OnCoveragePulse.Subscribe(OnCoveragePulseVoid, EventPriority::Normal);
        target.OnCoveragePulse.Subscribe(OnCoveragePulseStop, EventPriority::High);

        if (target.OnCoveragePulse.Fire(7) != EventResult::StopChain) {
            Game.DestroyCritter(cr);
            return -5;
        }
        if (CoverageTargetEventTrace != 2 || target.MutableScore != 9) {
            Game.DestroyCritter(cr);
            return -6;
        }

        target.OnCoveragePulse.Unsubscribe(OnCoveragePulseStop);
        if (target.OnCoveragePulse.Fire(5) != EventResult::ContinueChain) {
            Game.DestroyCritter(cr);
            return -7;
        }
        if (CoverageTargetEventTrace != 21 || target.MutableScore != 6) {
            Game.DestroyCritter(cr);
            return -8;
        }

        target.OnCoveragePulse.Subscribe(OnCoveragePulseStop, EventPriority::High);
        target.OnCoveragePulse.UnsubscribeAll();
        if (target.OnCoveragePulse.Fire(3) != EventResult::ContinueChain) {
            Game.DestroyCritter(cr);
            return -9;
        }
        if (CoverageTargetEventTrace != 21) {
            Game.DestroyCritter(cr);
            return -10;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    void SubscribePulseOf(ident targetId)
    {
        CoverageTarget target = Game.GetCoverageTarget(targetId);
        target.OnCoveragePulse.Subscribe(OnCoveragePulseVoid);
    }

    void FirePulseOf(ident targetId)
    {
        CoverageTarget target = Game.GetCoverageTarget(targetId);
        target.OnCoveragePulse.Fire(5);
    }

    void DestroyTarget(ident targetId)
    {
        CoverageTarget target = Game.GetCoverageTarget(targetId);
        Game.Destroy(target);
    }

    int WorldChangingKeySteps = 0;

    class WorldChangingKey
    {
        ident CritterId;

        int opCmp(const WorldChangingKey? other) const
        {
            WorldChangingKeySteps++;
            Critter? cr = Game.GetCritter(CritterId);

            if (cr !is null) {
                Game.DestroyCritter(cr);
                WorldChangingKeySteps += 10;
            }

            return 0;
        }
    }

    int TestScriptComparisonLeavesTheWorldAlone()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        WorldChangingKey first = WorldChangingKey();
        first.CritterId = cr.Id;
        WorldChangingKey second = WorldChangingKey();
        second.CritterId = cr.Id;

        WorldChangingKeySteps = 0;
        WorldChangingKey?[] keys = {first, second};
        keys.sortAsc();
        if (WorldChangingKeySteps != 1) return -2;
        if (cr.IsDestroyed || cr.IsDestroying) return -3;

        WorldChangingKeySteps = 0;
        dict<WorldChangingKey?, int> values = {};
        values.set(first, 1);
        values.set(second, 2);
        if (WorldChangingKeySteps == 0 || WorldChangingKeySteps >= 10) return -4;
        if (cr.IsDestroyed || cr.IsDestroying) return -5;

        Game.DestroyCritter(cr);
        if (!cr.IsDestroyed) return -6;

        return 0;
    }

    int TestFailedComparisonKeepsTheCaughtException()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        WorldChangingKey first = WorldChangingKey();
        first.CritterId = cr.Id;
        WorldChangingKey second = WorldChangingKey();
        second.CritterId = cr.Id;
        WorldChangingKey?[] keys = {first, second};
        string caught = "";

        try {
            throw("Caught before the comparison");
        }
        catch {
            keys.sortAsc();
            caught = GetExceptionInfo();
        }

        Game.DestroyCritter(cr);
        if (caught.find("Caught before the comparison") == -1) return -2;

        return 0;
    }

    int WorldChangingOwnerSteps = 0;

    class WorldChangingOwner
    {
        ident CritterId;

        ~WorldChangingOwner()
        {
            WorldChangingOwnerSteps++;
            Critter? cr = Game.GetCritter(CritterId);

            if (cr !is null) {
                Game.DestroyCritter(cr);
                WorldChangingOwnerSteps += 10;
            }
        }
    }

    void LeaveWorldChangingOwner(ident critterId)
    {
        WorldChangingOwner owner = WorldChangingOwner();
        owner.CritterId = critterId;
    }

    int EndedCyclicOwners = 0;

    class CyclicOwner
    {
        CyclicOwner? Other;

        ~CyclicOwner()
        {
            EndedCyclicOwners++;
        }
    }

    // Two objects that only name each other are left to the search for cyclic garbage
    int LeaveCyclicOwners()
    {
        CyclicOwner first = CyclicOwner();
        CyclicOwner second = CyclicOwner();
        first.Other = second;
        second.Other = first;
        RunScriptGC();

        return EndedCyclicOwners;
    }

    int CountEndedCyclicOwners()
    {
        return EndedCyclicOwners;
    }

    int TestScriptDestructorLeavesTheWorldAlone()
    {
        WorldChangingOwnerSteps = 0;

        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        LeaveWorldChangingOwner(cr.Id);
        if (WorldChangingOwnerSteps != 1) return -2;
        if (cr.IsDestroyed || cr.IsDestroying) return -3;

        Game.DestroyCritter(cr);
        if (!cr.IsDestroyed) return -4;

        return 0;
    }

    [[Event]]
    void OnCoverageRefPulseHandler(CoverageTarget target, int& value, string& text)
    {
        value = value * 2 + 1;
        text += "-handled";
    }

    int TestCustomEntityEventRefArgs()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        target.OnCoverageRefPulse.Subscribe(OnCoverageRefPulseHandler, EventPriority::Normal);

        int value = 5;
        string text = "ping";
        if (target.OnCoverageRefPulse.Fire(value, text) != EventResult::ContinueChain) {
            Game.DestroyCritter(cr);
            return -3;
        }

        if (value != 11) {
            Game.DestroyCritter(cr);
            return -4;
        }
        if (text != "ping-handled") {
            Game.DestroyCritter(cr);
            return -5;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestCustomEntityEventDestroyedNoOps()
    {
        CoverageTargetEventTrace = 0;

        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        if (target.Name.isEmpty() || target.IsDestroyed || target.IsDestroying) {
            Game.DestroyCritter(cr);
            return -3;
        }

        target.OnCoveragePulse.Subscribe(OnCoveragePulseVoid);
        Game.Destroy(target);

        if (!target.IsDestroyed) {
            Game.DestroyCritter(cr);
            return -4;
        }
        if (target.OnCoveragePulse.Fire(4) != EventResult::ContinueChain) {
            Game.DestroyCritter(cr);
            return -5;
        }
        if (CoverageTargetEventTrace != 0) {
            Game.DestroyCritter(cr);
            return -6;
        }

        target.OnCoveragePulse.Unsubscribe(OnCoveragePulseVoid);
        target.OnCoveragePulse.UnsubscribeAll();

        Game.DestroyCritter(cr);
        return 0;
    }
 )" + R"(

    int TestComponentMarkerDiffersFromProto()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        CoverageProtoTarget plain = cr.AddCoverageProto("CoverageProtoOne".hstr());
        CoverageProtoTarget marked = cr.AddCoverageProto("CoverageProtoMarked".hstr());
        if (plain is null || marked is null) {
            Game.DestroyCritter(cr);
            return -2;
        }
        if (plain.HasProtoMarker || plain.Proto.HasProtoMarker) {
            Game.DestroyCritter(cr);
            return -3;
        }
        if (!marked.HasProtoMarker || !marked.Proto.HasProtoMarker) {
            Game.DestroyCritter(cr);
            return -4;
        }

        // The entity gains a component that its prototype does not have
        plain.SetAsInt(CoverageProtoTargetProperty::ProtoMarker, 1);
        if (!plain.HasProtoMarker || plain.Proto.HasProtoMarker) {
            Game.DestroyCritter(cr);
            return -5;
        }

        AbstractCoverageProtoTarget? abstractPlain = cast<AbstractCoverageProtoTarget>(plain);
        if (abstractPlain is null || !abstractPlain.HasProtoMarker) {
            Game.DestroyCritter(cr);
            return -6;
        }

        CoverageProtoTargetProtoMarkerComponent marker = plain.ProtoMarker;
        marker.Step = 9;
        if (plain.ProtoMarker.Step != 9) {
            Game.DestroyCritter(cr);
            return -7;
        }

        // The entity loses a component that its prototype has
        marked.SetAsInt(CoverageProtoTargetProperty::ProtoMarker, 0);
        if (marked.HasProtoMarker || !marked.Proto.HasProtoMarker) {
            Game.DestroyCritter(cr);
            return -8;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestGameComponentAccessors()
    {
        if (Game.HasCoverageClock) return -1;

        Game.SetAsInt(GameProperty::CoverageClock, 1);
        if (!Game.HasCoverageClock) return -2;

        GameCoverageClockComponent clock = Game.CoverageClock;
        clock.Step = 8;
        if (Game.CoverageClock.Step != 8) return -3;

        GameOnCoverageTickEvent tick = Game.OnCoverageTick;
        if (tick.Fire(2) != EventResult::ContinueChain) return -4;

        Game.Lock();
        bool hasUnderLock = Game.HasCoverageClock;
        Game.Unlock();
        if (!hasUnderLock) return -5;

        return 0;
    }

    CoverageTargetMarkerComponent MarkerOf(ident targetId)
    {
        CoverageTarget target = Game.GetCoverageTarget(targetId);
        return target.Marker;
    }

    CoverageTargetOnCoveragePulseEvent PulseOf(ident targetId)
    {
        CoverageTarget target = Game.GetCoverageTarget(targetId);
        return target.OnCoveragePulse;
    }

    void SetMarkerStep(CoverageTargetMarkerComponent marker, int step)
    {
        marker.Step = step;
    }

    void SubscribePulse(CoverageTargetOnCoveragePulseEvent pulse)
    {
        pulse.Subscribe(OnCoveragePulseVoid);
    }

    // Leaves no reference behind: a copy, a cleared handle, an argument and the elements of an array
    void UseMarker(CoverageTargetMarkerComponent marker)
    {
        CoverageTargetMarkerComponent same = marker;
        CoverageTargetMarkerComponent? spare = same;
        spare = null;

        array<CoverageTargetMarkerComponent> markers = {};
        markers.insertLast(marker);
        markers.insertLast(same);
        SetMarkerStep(markers[0], 2);

        if (markers[1].Step != 2) {
            throw("Component handles point at different entities");
        }
    }

    void UsePulse(CoverageTargetOnCoveragePulseEvent pulse)
    {
        CoverageTargetOnCoveragePulseEvent same = pulse;
        CoverageTargetOnCoveragePulseEvent? spare = same;
        spare = null;

        array<CoverageTargetOnCoveragePulseEvent> pulses = {};
        pulses.insertLast(pulse);
        pulses.insertLast(same);
        SubscribePulse(pulses[0]);
    }

    [[Async]]
    void HoldMarker(ident targetId)
    {
        CoverageTargetMarkerComponent marker = MarkerOf(targetId);
        UseMarker(marker);
        Yield(1);
        marker.Step = marker.Step + 4;
    }

    [[Async]]
    void HoldPulse(ident targetId)
    {
        CoverageTargetOnCoveragePulseEvent pulse = PulseOf(targetId);
        UsePulse(pulse);
        Yield(1);
        pulse.Fire(5);
    }

 )" + R"(
    int TestCustomEntityHolderAccessors()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget first = cr.AddCoverageItem(noPid);
        if (first is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        ident firstId = first.Id;
        if (firstId.value == 0) {
            Game.DestroyCritter(cr);
            return -3;
        }

        if (!cr.HasCoverageItems()) {
            Game.DestroyCritter(cr);
            return -4;
        }

        array<CoverageTarget> held = cr.GetCoverageItems();
        if (held.length() != 1 || held[0].Id != firstId) {
            Game.DestroyCritter(cr);
            return -5;
        }

        CoverageTarget? byHolder = cr.GetCoverageItem(firstId);
        if (byHolder is null || byHolder.Id != firstId) {
            Game.DestroyCritter(cr);
            return -6;
        }

        CoverageTarget? byGame = Game.GetCoverageTarget(firstId);
        if (byGame is null || byGame.Id != firstId) {
            Game.DestroyCritter(cr);
            return -7;
        }

        ident missingId;
        missingId.value = 991337;
        if (cr.GetCoverageItem(missingId) !is null) {
            Game.DestroyCritter(cr);
            return -8;
        }

        Entity? asEntity = first;
        AbstractItem? notItem = cast<AbstractItem>(asEntity);
        if (notItem !is null) {
            Game.DestroyCritter(cr);
            return -9;
        }

        Game.Destroy(first);
        if (Game.GetCoverageTarget(firstId) !is null) {
            Game.DestroyCritter(cr);
            return -10;
        }
        if (cr.HasCoverageItems() || !cr.GetCoverageItems().isEmpty()) {
            Game.DestroyCritter(cr);
            return -11;
        }

        CoverageTarget second = cr.AddCoverageItem(noPid);
        CoverageTarget third = cr.AddCoverageItem(noPid);
        if (second is null || third is null) {
            Game.DestroyCritter(cr);
            return -12;
        }

        array<CoverageTarget> toDestroy = {second, third};
        Game.Destroy(toDestroy);
        if (cr.HasCoverageItems() || !cr.GetCoverageItems().isEmpty()) {
            Game.DestroyCritter(cr);
            return -13;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestCustomEntityNestedHolderAccessors()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        ident missingLeafId;
        missingLeafId.value = 991338;
        if (target.GetCoverageLeaf(missingLeafId) !is null) {
            Game.DestroyCritter(cr);
            return -3;
        }

        if (target.HasCoverageLeafs()) {
            Game.DestroyCritter(cr);
            return -4;
        }

        CoverageLeaf leaf = target.AddCoverageLeaf();
        if (leaf is null) {
            Game.DestroyCritter(cr);
            return -5;
        }

        ident leafId = leaf.Id;
        if (leafId.value == 0) {
            Game.DestroyCritter(cr);
            return -6;
        }

        if (!target.HasCoverageLeafs()) {
            Game.DestroyCritter(cr);
            return -7;
        }

        array<CoverageLeaf> leafs = target.GetCoverageLeafs();
        if (leafs.length() != 1 || leafs[0].Id != leafId) {
            Game.DestroyCritter(cr);
            return -8;
        }

        CoverageLeaf? byHolder = target.GetCoverageLeaf(leafId);
        if (byHolder is null || byHolder.Id != leafId) {
            Game.DestroyCritter(cr);
            return -9;
        }

        CoverageLeaf? byGame = Game.GetCoverageLeaf(leafId);
        if (byGame is null || byGame.Id != leafId) {
            Game.DestroyCritter(cr);
            return -10;
        }

        Game.Destroy(leaf);
        if (target.HasCoverageLeafs() || !target.GetCoverageLeafs().isEmpty()) {
            Game.DestroyCritter(cr);
            return -11;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestCustomEntityGenericEdges()
    {
        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -1;

        hstring noPid;
        CoverageTarget target = cr.AddCoverageItem(noPid);
        if (target is null) {
            Game.DestroyCritter(cr);
            return -2;
        }

        CoverageTarget? wrongTypeLookup = Game.GetCoverageTarget(cr.Id);
        if (wrongTypeLookup !is null) {
            Game.DestroyCritter(cr);
            return -3;
        }

        Game.DestroyCritter(cr);
        return 0;
    }

    int TestCustomProtoEntityAccessors()
    {
        if (!Game.CheckProtoCoverageProtoTarget("CoverageProtoOne".hstr())) return -1;
        if (Game.CheckProtoCoverageProtoTarget("MissingCoverageProto".hstr())) return -2;

        ProtoCoverageProtoTarget proto = Game.GetProtoCoverageProtoTarget("CoverageProtoOne".hstr());
        if (proto is null) return -3;
        if (proto.ProtoId != "CoverageProtoOne".hstr()) return -4;
        if (proto.HasProtoMarker) return -20;

        AbstractCoverageProtoTarget? abstractProto = cast<AbstractCoverageProtoTarget>(proto);
        if (abstractProto is null || abstractProto.HasProtoMarker) return -21;

        StaticCoverageProtoTarget? staticProto = null;
        if (staticProto !is null) return -22;

        array<ProtoCoverageProtoTarget> protos = Game.GetProtoCoverageProtoTargets();
        bool foundProto = false;
        for (uint i = 0; i < protos.length(); i++)
        {
            if (protos[i].ProtoId == "CoverageProtoOne".hstr())
            {
                foundProto = true;
                break;
            }
        }
        if (!foundProto) return -5;

        Critter cr = Game.CreateCritter("TestCritter".hstr(), false);
        if (cr is null) return -6;

        CoverageProtoTarget held = cr.AddCoverageProto("CoverageProtoOne".hstr());
        if (held is null) {
            Game.DestroyCritter(cr);
            return -7;
        }
        if (held.ProtoId != "CoverageProtoOne".hstr()) {
            Game.DestroyCritter(cr);
            return -8;
        }

        ProtoCoverageProtoTarget heldProto = held.Proto;
        if (heldProto is null || heldProto.ProtoId != proto.ProtoId) {
            Game.DestroyCritter(cr);
            return -9;
        }

        array<CoverageProtoTarget> heldList = cr.GetCoverageProtos();
        if (heldList.length() != 1 || heldList[0].Id != held.Id) {
            Game.DestroyCritter(cr);
            return -10;
        }

        Game.Destroy(held);
        Game.DestroyCritter(cr);
        return 0;
    }

    void TestMissingCustomProtoThrows()
    {
        Game.GetProtoCoverageProtoTarget("MissingCoverageProto".hstr());
    }

    int TestFixedTypeProtoQueries()
    {
        if (!Game.CheckCoverageFixed("CoverageFixedOne".hstr())) return -1;
        if (Game.CheckCoverageFixed("MissingCoverageFixed".hstr())) return -2;

        CoverageFixed fixed = Game.GetCoverageFixed("CoverageFixedOne".hstr());
        if (fixed is null) return -3;
        if (fixed.ProtoId != "CoverageFixedOne".hstr()) return -4;
        if (fixed.Marker != 0) return -5;
        if (fixed.HasFixedMarker) return -10;

        array<CoverageFixed> all = Game.GetCoverageFixeds();
        if (all.length() != 1 || all[0].ProtoId != fixed.ProtoId) return -6;

        any marker = 0;
        array<CoverageFixed> filtered = Game.GetCoverageFixed(CoverageFixedProperty::Marker, marker);
        if (filtered.length() != 1 || filtered[0].ProtoId != fixed.ProtoId) return -7;

        array<CoverageFixed> filteredPlural = Game.GetCoverageFixeds(CoverageFixedProperty::Marker, marker);
        if (filteredPlural.length() != 1 || filteredPlural[0].ProtoId != fixed.ProtoId) return -8;

        any missingMarker = 17;
        if (!Game.GetCoverageFixeds(CoverageFixedProperty::Marker, missingMarker).isEmpty()) return -9;

        return 0;
    }
}
)"};

        return BakerTests::CompileInlineScripts(&compiler_engine, "EntityOpsScripts",
            {
                {"Scripts/EntityOps.fos", script_source},
            },
            [](string_view message) {
                string message_str {string(message)};

                if (message_str.find("error") != string::npos || message_str.find("Error") != string::npos || message_str.find("fatal") != string::npos || message_str.find("Fatal") != string::npos) {
                    throw ScriptSystemException(message_str);
                }
            });
    }

    static auto AngelScriptEntityOpsMakeResources() -> FileSystem
    {
        auto metadata_blob {MakeEntityOpsMetadataBlob()};

        auto compiler_resources_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EntityOpsCompilerResources")};
        compiler_resources_source->AddFile("Metadata.fometa-server", metadata_blob);

        FileSystem compiler_resources {};
        compiler_resources.AddCustomSource(std::move(compiler_resources_source));

        BakerServerEngine proto_engine {compiler_resources};
        hstring critter_type {proto_engine.Hashes.to_hashed_string("Critter")};
        hstring item_type {proto_engine.Hashes.to_hashed_string("Item")};
        hstring coverage_proto_type {proto_engine.Hashes.to_hashed_string("CoverageProtoTarget")};
        hstring coverage_fixed_type {proto_engine.Hashes.to_hashed_string("CoverageFixed")};
        auto critter_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoCritter>(proto_engine, critter_type, "TestCritter")};
        auto item_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoItem>(proto_engine, item_type, "TestItem")};
        auto item2_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoItem>(proto_engine, item_type, "TestItem2")};
        vector<pair<string, function<void(ProtoCustomEntity&)>>> coverage_protos {};
        coverage_protos.emplace_back("CoverageProtoOne", function<void(ProtoCustomEntity&)> {});
        coverage_protos.emplace_back("CoverageProtoMarked", [](ProtoCustomEntity& proto) {
            auto marker_prop {proto.GetProperties()->GetRegistrar()->FindProperty("ProtoMarker")};
            proto.GetPropertiesForEdit()->SetValue<bool>(marker_prop.as_ptr(), true);
        });
        auto coverage_proto_blob {BakerTests::MakeMultiProtoResourceBlob<ProtoCustomEntity>(proto_engine, coverage_proto_type, coverage_protos)};
        auto coverage_fixed_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoCustomEntity>(proto_engine, coverage_fixed_type, "CoverageFixedOne")};
        auto script_blob {AngelScriptEntityOpsMakeScriptBinary(compiler_resources)};

        auto runtime_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EntityOpsRuntimeResources")};
        runtime_source->AddFile("Metadata.fometa-server", metadata_blob);
        runtime_source->AddFile("EntityOpsCritter.fopro-bin-server", critter_blob);
        runtime_source->AddFile("EntityOpsItem.fopro-bin-server", item_blob);
        runtime_source->AddFile("EntityOpsItem2.fopro-bin-server", item2_blob);
        runtime_source->AddFile("EntityOpsCoverageProto.fopro-bin-server", coverage_proto_blob);
        runtime_source->AddFile("EntityOpsCoverageFixed.fopro-bin-server", coverage_fixed_blob);
        runtime_source->AddFile("EntityOps.fos-bin-server", script_blob);

        FileSystem resources {};
        resources.AddCustomSource(std::move(runtime_source));

        return resources;
    }

    static auto MakeConstGlobalMismatchScriptBinary(const FileSystem& metadata_resources) -> vector<uint8_t>
    {
        BakerServerEngine compiler_engine {metadata_resources};

        return BakerTests::CompileInlineScripts(&compiler_engine, "EntityOpsConstGlobalMismatchScripts",
            {
                {"Scripts/EntityOpsConstGlobalMismatch.fos", R"(
namespace EntityOps
{
    const int[] ConstAssignedInts;

    [[ModuleInit]]
    void InitConstGlobalMismatch()
    {
        string wrongValue = "wrong";
        Game.SetConstGlobalVar(ConstAssignedInts, wrongValue);
    }
}
)"},
            },
            [](string_view message) {
                string message_str {string(message)};

                if (message_str.find("error") != string::npos || message_str.find("Error") != string::npos || message_str.find("fatal") != string::npos || message_str.find("Fatal") != string::npos) {
                    throw ScriptSystemException(message_str);
                }
            });
    }

    static auto MakeConstGlobalMismatchResources() -> FileSystem
    {
        auto metadata_blob {MakeEntityOpsMetadataBlob()};

        auto compiler_resources_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EntityOpsConstGlobalMismatchCompilerResources")};
        compiler_resources_source->AddFile("Metadata.fometa-server", metadata_blob);

        FileSystem compiler_resources {};
        compiler_resources.AddCustomSource(std::move(compiler_resources_source));

        auto script_blob {MakeConstGlobalMismatchScriptBinary(compiler_resources)};

        auto runtime_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("EntityOpsConstGlobalMismatchRuntimeResources")};
        runtime_source->AddFile("Metadata.fometa-server", metadata_blob);
        runtime_source->AddFile("EntityOpsConstGlobalMismatch.fos-bin-server", script_blob);

        FileSystem resources {};
        resources.AddCustomSource(std::move(runtime_source));

        return resources;
    }

    static auto AngelScriptEntityOpsWaitForStart(ptr<ServerEngine> server) -> string
    {
        for (int32_t i {0}; i < 6000; i++) {
            if (server->IsStarted()) {
                return {};
            }
            if (server->IsStartingError()) {
                return "ServerEngine startup failed";
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {10});
        }

        return "ServerEngine startup timed out";
    }

    static auto AngelScriptEntityOpsMakeServerEngine(GlobalSettings& settings) -> refcount_ptr<ServerEngine>
    {
        return safe_alloc::make_refcounted<ServerEngine>(&settings, AngelScriptEntityOpsMakeResources());
    }
}

#define ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER() \
    auto settings {AngelScriptEntityOpsMakeSettings()}; \
    refcount_ptr<ServerEngine> server {AngelScriptEntityOpsMakeServerEngine(settings)}; \
    auto shutdown {scope_exit([&server]() noexcept { \
        safe_call([&server] { \
            if (server->IsStarted()) { \
                server->Shutdown(); \
            } \
        }); \
    })}; \
    string startup_error {AngelScriptEntityOpsWaitForStart(server)}; \
    INFO(startup_error); \
    REQUIRE(startup_error.empty()); \
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}})); \
    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })}; \
    auto get_func \
    { \
        [&server](string_view name) { return server->Hashes.to_hashed_string(name); } \
    }

#define RUN_SCRIPT_FUNC(func_name) \
    auto func {server->FindFunc<int32_t>(get_func("EntityOps::" func_name))}; \
    REQUIRE(func); \
    REQUIRE(func.Call()); \
    CHECK(func.GetResult() == 0)

// For a failure that does not reach the script function around it
#define RUN_SCRIPT_FUNC_REPORTS(func_name, expected_message) \
    auto prev_callback {exceptions::get_callback()}; \
    string messages {}; \
    exceptions::set_callback([&](string_view msg, const stack_trace::catched_data&, bool) { messages += strex("{}\n", msg).strv(); }); \
    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })}; \
    RUN_SCRIPT_FUNC(func_name); \
    INFO(messages); \
    CHECK(messages.find(expected_message) != string::npos)

#define RUN_SCRIPT_FUNC_THROWS(func_name, expected_message) \
    auto func {server->FindFunc<void>(get_func("EntityOps::" func_name))}; \
    REQUIRE(func); \
    auto prev_callback {exceptions::get_callback()}; \
    string message {}; \
    exceptions::set_callback([&](string_view msg, const stack_trace::catched_data&, bool) { message = string(msg); }); \
    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })}; \
    CHECK_FALSE(func.Call()); \
    INFO(message); \
    CHECK(message.find(expected_message) != string::npos)

TEST_CASE("AngelScriptEntityConstGlobalStartupFailures")
{
    auto settings {AngelScriptEntityOpsMakeSettings()};
    string message {};
    std::mutex message_locker {};

    auto prev_callback {exceptions::get_callback()};
    exceptions::set_callback([&](string_view msg, const stack_trace::catched_data&, bool) {
        std::scoped_lock locker {message_locker};

        message += msg;
        message += '\n';
    });

    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })};

    auto server {safe_alloc::make_refcounted<ServerEngine>(&settings, MakeConstGlobalMismatchResources())};
    bool server_shutdown {false};
    auto shutdown {scope_exit([&server, &server_shutdown]() noexcept {
        safe_call([&server, &server_shutdown] {
            if (server_shutdown) {
                return;
            }
            if (server->IsStarted() || server->IsStartingError()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {AngelScriptEntityOpsWaitForStart(server.get())};
    INFO(startup_error);
    CHECK_FALSE(startup_error.empty());
    CHECK(server->IsStartingError());
    CHECK_FALSE(server->IsStarted());

    server->Shutdown();
    server_shutdown = true;

    string message_snapshot {};
    {
        std::scoped_lock locker {message_locker};
        message_snapshot = message;
    }

    INFO(message_snapshot);
    CHECK(message_snapshot.find("SetConstGlobalVar: type mismatch between target and value") != string::npos);
}

TEST_CASE("EntityBaseOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("Equality")
    {
        RUN_SCRIPT_FUNC("TestEntityEquality");
    }

    SECTION("DestroyState")
    {
        RUN_SCRIPT_FUNC("TestEntityDestroyState");
    }

    SECTION("EntityName")
    {
        RUN_SCRIPT_FUNC("TestEntityName");
    }

    SECTION("ProtoAccess")
    {
        RUN_SCRIPT_FUNC("TestEntityProtoAccess");
    }

    SECTION("MissingCritterProtoThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestMissingCritterProtoThrows", "Critter proto not found");
    }

    SECTION("MissingItemProtoThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestMissingItemProtoThrows", "Item proto not found");
    }

    SECTION("ItemContainerOps")
    {
        RUN_SCRIPT_FUNC("TestItemContainerOps");
    }
}

TEST_CASE("ScriptEntityPromotionRejectsPrototypes")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("ScalarArg")
    {
        RUN_SCRIPT_FUNC_THROWS("TestPrototypeAsScalarEntityArgThrows", "Script entity is not usable as this entity type");
    }

    SECTION("ArrayArg")
    {
        RUN_SCRIPT_FUNC_THROWS("TestPrototypeInEntityArrayThrows", "Script entity is not usable as this entity type");
    }

    SECTION("ArrayArgAfterRealEntity")
    {
        RUN_SCRIPT_FUNC_THROWS("TestPrototypeMixedIntoEntityArrayThrows", "Script entity is not usable as this entity type");
    }

    SECTION("RealEntitiesStillPass")
    {
        RUN_SCRIPT_FUNC("TestEntityArrayAcceptsRealEntities");
    }

    SECTION("EmptyArray")
    {
        RUN_SCRIPT_FUNC("TestEmptyEntityArrayIsAccepted");
    }
}

// The receiver is argument zero and no export takes a dict of entity handles, so both are driven through
// the marshaller directly rather than through a script call
TEST_CASE("ScriptEntityArgumentPromotion")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    nptr<const ProtoItem> item_proto {server->GetProtoItem(get_func("TestItem"))};
    REQUIRE(item_proto);

    // A handle slot is non-const by construction, while the proto lookup only hands out a const view
    ptr<Entity> proto_entity {make_ptr(const_cast<ProtoItem*>(std::addressof(*item_proto)))};

    SECTION("NarrowsAScalarArgumentToTheDeclaredType")
    {
        nptr<Entity> base_entity {proto_entity};
        NativeDataProvider::StorageEntryType slot_storage {};
        ptr<void> slot {NativeDataProvider::NormalizeArg(base_entity, slot_storage)};

        nptr<ProtoItem> temp {};
        auto narrowed {NativeDataCaller::ConvertArg<ptr<ProtoItem>, decltype(temp)>(slot, NativeDataProvider::NATIVE_DATA_ACCESSOR, temp)};

        CHECK(narrowed == proto_entity);
    }

    SECTION("RejectsAScalarArgumentOfAnotherEntityType")
    {
        nptr<Entity> base_entity {proto_entity};
        NativeDataProvider::StorageEntryType slot_storage {};
        ptr<void> slot {NativeDataProvider::NormalizeArg(base_entity, slot_storage)};

        nptr<ProtoCritter> temp {};

        CHECK_THROWS_AS((NativeDataCaller::ConvertArg<ptr<ProtoCritter>, decltype(temp)>(slot, NativeDataProvider::NATIVE_DATA_ACCESSOR, temp)), ScriptException);
    }

    SECTION("NarrowsADictValueToTheDeclaredType")
    {
        map<hstring, nptr<Entity>> source {};
        source.emplace(get_func("entry"), proto_entity);

        NativeDataProvider::StorageEntryType storage {};
        ptr<void> data {NativeDataProvider::NormalizeArg(source, storage)};

        optional<map<hstring, nptr<ProtoItem>>> temp {};
        auto narrowed {NativeDataCaller::ConvertArg<map<hstring, nptr<ProtoItem>>, decltype(temp)>(data, NativeDataProvider::NATIVE_DATA_ACCESSOR, temp)};

        REQUIRE(narrowed.size() == 1);
        CHECK(narrowed.begin()->second == proto_entity);
    }

    SECTION("RejectsADictValueOfAnotherEntityType")
    {
        map<hstring, nptr<Entity>> source {};
        source.emplace(get_func("entry"), proto_entity);

        NativeDataProvider::StorageEntryType storage {};
        ptr<void> data {NativeDataProvider::NormalizeArg(source, storage)};

        optional<map<hstring, nptr<ProtoCritter>>> temp {};

        CHECK_THROWS_AS((NativeDataCaller::ConvertArg<map<hstring, nptr<ProtoCritter>>, decltype(temp)>(data, NativeDataProvider::NATIVE_DATA_ACCESSOR, temp)), ScriptException);
    }

    SECTION("KeepsTheBaseValueTypeAsIs")
    {
        map<hstring, nptr<Entity>> source {};
        source.emplace(get_func("entry"), proto_entity);

        NativeDataProvider::StorageEntryType storage {};
        ptr<void> data {NativeDataProvider::NormalizeArg(source, storage)};

        optional<map<hstring, nptr<Entity>>> temp {};
        auto narrowed {NativeDataCaller::ConvertArg<map<hstring, nptr<Entity>>, decltype(temp)>(data, NativeDataProvider::NATIVE_DATA_ACCESSOR, temp)};

        REQUIRE(narrowed.size() == 1);
        CHECK(narrowed.begin()->second == proto_entity);
    }
}

TEST_CASE("ReflectionOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("BasicTypes")
    {
        RUN_SCRIPT_FUNC("TestReflectionBasicTypes");
    }

    SECTION("Enums")
    {
        RUN_SCRIPT_FUNC("TestReflectionEnums");
    }
}

TEST_CASE("EnumParsingOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("EnumParsing")
    {
        RUN_SCRIPT_FUNC("TestEnumParsing");
    }

    SECTION("ExceptionCount")
    {
        RUN_SCRIPT_FUNC("TestExceptionCount");
    }
}

TEST_CASE("DatabaseScriptOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("DatabaseHasRecord")
    {
        RUN_SCRIPT_FUNC("TestDatabaseHasRecord");
    }

    SECTION("DatabaseGetAllRecordIds")
    {
        RUN_SCRIPT_FUNC("TestDatabaseGetAllRecordIds");
    }
}

TEST_CASE("TimeEventOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("TimeEventCreation")
    {
        RUN_SCRIPT_FUNC("TestTimeEventCreation");
    }

    SECTION("TimeEventByFunction")
    {
        RUN_SCRIPT_FUNC("TestTimeEventByFunction");
    }
}

TEST_CASE("AdvancedCollectionOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("StringArrayOps")
    {
        RUN_SCRIPT_FUNC("TestStringArrayOps");
    }

    SECTION("ArrayOfArrays")
    {
        RUN_SCRIPT_FUNC("TestArrayOfArrays");
    }

    SECTION("ArrayResize")
    {
        RUN_SCRIPT_FUNC("TestArrayResize");
    }

    SECTION("ArrayInsertRemove")
    {
        RUN_SCRIPT_FUNC("TestArrayInsertRemove");
    }

    SECTION("DictClone")
    {
        RUN_SCRIPT_FUNC("TestDictClone");
    }

    SECTION("DictGetDefault")
    {
        RUN_SCRIPT_FUNC("TestDictGetDefault");
    }

    SECTION("DictGetKeysValues")
    {
        RUN_SCRIPT_FUNC("TestDictGetKeysValues");
    }

    SECTION("DictWithHstring")
    {
        RUN_SCRIPT_FUNC("TestDictWithHstring");
    }
}

TEST_CASE("AdvancedStringOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("StringSplit")
    {
        RUN_SCRIPT_FUNC("TestStringSplit");
    }

    SECTION("StringJoin")
    {
        RUN_SCRIPT_FUNC("TestStringJoin");
    }

    SECTION("StringFindOperations")
    {
        RUN_SCRIPT_FUNC("TestStringFindOperations");
    }

    SECTION("StringConversions")
    {
        RUN_SCRIPT_FUNC("TestStringConversions");
    }

    SECTION("StringReplaceAll")
    {
        RUN_SCRIPT_FUNC("TestStringReplaceAll");
    }
}

TEST_CASE("AdvancedServerOperations")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    SECTION("SetConstGlobalVarAssignedValues")
    {
        RUN_SCRIPT_FUNC("TestSetConstGlobalVarAssignedValues");
    }

    SECTION("SetConstGlobalVarFrozenThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestSetConstGlobalVarFrozenThrows", "SetConstGlobalVar is only allowed during module initialization");
    }

    SECTION("GlobalGetterImGuiUnavailableThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestGlobalGetterImGuiUnavailableThrows", "ImGui context is not available");
    }

    SECTION("MultipleCritterLifecycle")
    {
        RUN_SCRIPT_FUNC("TestMultipleCritterLifecycle");
    }

    SECTION("CritterPropertyAccess")
    {
        RUN_SCRIPT_FUNC("TestCritterPropertyAccess");
    }

    SECTION("GeneratedPropertyAccessors")
    {
        RUN_SCRIPT_FUNC("TestGeneratedPropertyAccessors");
    }

    SECTION("GeneratedPropertyAccessDestroyedThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestGeneratedPropertyAccessDestroyedThrows", "Access to destroyed entity");
    }

    SECTION("EntityCastHelpers")
    {
        RUN_SCRIPT_FUNC("TestEntityCastHelpers");
    }

    SECTION("CustomVirtualPropertyGetter")
    {
        RUN_SCRIPT_FUNC("TestCustomVirtualPropertyGetter");
    }

    SECTION("CustomVirtualGetterNotSetThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomVirtualGetterNotSetThrows", "Getter not set");
    }

    SECTION("CustomPropertySetterAndInfo")
    {
        RUN_SCRIPT_FUNC("TestCustomPropertySetterAndInfo");
    }

    SECTION("CustomPropertyInfoNoneThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomPropertyInfoNoneThrows", "'None' is not valid property entry");
    }

    SECTION("CustomPropertyGetterNoneThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomPropertyGetterNoneThrows", "'None' is not valid property entry");
    }

    SECTION("CustomPropertySetterNoneThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomPropertySetterNoneThrows", "'None' is not valid property entry");
    }

    SECTION("CustomPropertySetterValueRefWithExtraParamThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomPropertySetterValueRefWithExtraParamThrows", "Invalid setter function");
    }

    SECTION("FixedTypePropertyQueryNoneThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestFixedTypePropertyQueryNoneThrows", "Property invalid enum");
    }

    SECTION("FixedTypePropertyQueryNonPlainThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestFixedTypePropertyQueryNonPlainThrows", "Property is not a plain-data type");
    }

    SECTION("CustomGetAsIntInvalidPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomGetAsIntInvalidPropertyThrows", "Property invalid enum");
    }

    SECTION("CustomSetAsIntInvalidPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsIntInvalidPropertyThrows", "Property invalid enum");
    }

    SECTION("CustomGetAsAnyInvalidPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomGetAsAnyInvalidPropertyThrows", "Property invalid enum");
    }

    SECTION("CustomSetAsAnyInvalidPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsAnyInvalidPropertyThrows", "Property invalid enum");
    }

    SECTION("CustomGetAsIntNonPlainPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomGetAsIntNonPlainPropertyThrows", "Property in not plain data type");
    }

    SECTION("CustomSetAsIntNonPlainPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsIntNonPlainPropertyThrows", "Property in not plain data type");
    }

    SECTION("CustomGetAsAnyNonPlainPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomGetAsAnyNonPlainPropertyThrows", "Property in not plain data type");
    }

    SECTION("CustomSetAsAnyNonPlainPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsAnyNonPlainPropertyThrows", "Property in not plain data type");
    }

    SECTION("CustomGetAsIntDisabledPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomGetAsIntDisabledPropertyThrows", "Property is disabled");
    }

    SECTION("CustomSetAsIntDisabledPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsIntDisabledPropertyThrows", "Property is disabled");
    }

    SECTION("CustomGetAsAnyDisabledPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomGetAsAnyDisabledPropertyThrows", "Property is disabled");
    }

    SECTION("CustomSetAsAnyDisabledPropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsAnyDisabledPropertyThrows", "Property is disabled");
    }

    SECTION("CustomSetAsIntImmutablePropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsIntImmutablePropertyThrows", "Property is not mutable");
    }

    SECTION("CustomSetAsAnyImmutablePropertyThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomSetAsAnyImmutablePropertyThrows", "Property is not mutable");
    }

    SECTION("CustomComponentAccessors")
    {
        RUN_SCRIPT_FUNC("TestCustomComponentAccessors");
    }

    SECTION("CustomMissingComponentThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestCustomMissingComponentThrows", "Component is not present");
    }

    SECTION("ComponentMarkerDiffersFromProto")
    {
        RUN_SCRIPT_FUNC("TestComponentMarkerDiffersFromProto");
    }

    SECTION("GameComponentAccessors")
    {
        int32_t base_refs {server->GetRefCount()};
        RUN_SCRIPT_FUNC("TestGameComponentAccessors");

        // Component and event handles of the engine are uncounted and must not touch its references
        CHECK(server->GetRefCount() == base_refs);
    }

    SECTION("CustomEntityEventCallbacks")
    {
        RUN_SCRIPT_FUNC("TestCustomEntityEventCallbacks");
    }

    SECTION("UnsubscribeAllKeepsTheCurrentSnapshotAndOtherBackends")
    {
        int32_t calls {};
        Entity::EventCallbackData observer {};
        observer.Priority = Entity::EventPriority::Low;
        observer.SubscriptionPtr = make_ptr(&calls).as_uintptr();
        observer.Callback = [&calls](FuncCallData&) {
            calls++;
            return Entity::EventResult::ContinueChain;
        };
        server->OnStart.Subscribe(std::move(observer));
        auto unsubscribe {scope_exit([&]() noexcept { server->OnStart.Unsubscribe(make_ptr(&calls).as_uintptr()); })};

        auto subscribe {server->FindFunc<void>(get_func("EntityOps::SubscribeStartHandlers"))};
        REQUIRE(subscribe);
        REQUIRE(subscribe.Call());

        // The script removes both handlers in the first dispatch, but its second handler still stops that snapshot
        CHECK(server->OnStart.Fire() == Entity::EventResult::StopChain);
        CHECK(calls == 0);
        CHECK(server->OnStart.Fire() == Entity::EventResult::ContinueChain);
        CHECK(calls == 1);
    }

    SECTION("CustomEntityEventRefArgs")
    {
        RUN_SCRIPT_FUNC("TestCustomEntityEventRefArgs");
    }

    SECTION("CustomEntityEventDestroyedNoOps")
    {
        RUN_SCRIPT_FUNC("TestCustomEntityEventDestroyedNoOps");
    }

    SECTION("ScriptComparisonLeavesTheWorldAlone")
    {
        RUN_SCRIPT_FUNC_REPORTS("TestScriptComparisonLeavesTheWorldAlone", "Entities cannot be added, moved or destroyed");
    }

    SECTION("FailedComparisonKeepsTheCaughtException")
    {
        RUN_SCRIPT_FUNC_REPORTS("TestFailedComparisonKeepsTheCaughtException", "Entities cannot be added, moved or destroyed");
    }

    SECTION("ScriptDestructorLeavesTheWorldAlone")
    {
        RUN_SCRIPT_FUNC_REPORTS("TestScriptDestructorLeavesTheWorldAlone", "Entities cannot be added, moved or destroyed");
    }

    SECTION("CustomEntityHolderAccessors")
    {
        RUN_SCRIPT_FUNC("TestCustomEntityHolderAccessors");
    }

    SECTION("CustomEntityNestedHolderAccessors")
    {
        RUN_SCRIPT_FUNC("TestCustomEntityNestedHolderAccessors");
    }

    SECTION("CustomEntityGenericEdges")
    {
        RUN_SCRIPT_FUNC("TestCustomEntityGenericEdges");
    }

    SECTION("CustomProtoEntityAccessors")
    {
        RUN_SCRIPT_FUNC("TestCustomProtoEntityAccessors");
    }

    SECTION("MissingCustomProtoThrows")
    {
        RUN_SCRIPT_FUNC_THROWS("TestMissingCustomProtoThrows", "Proto entity not found");
    }

    SECTION("FixedTypeProtoQueries")
    {
        RUN_SCRIPT_FUNC("TestFixedTypeProtoQueries");
    }

    SECTION("GameGetCrittersVariants")
    {
        RUN_SCRIPT_FUNC("TestGameGetCrittersVariants");
    }

    SECTION("ItemMultipleTypes")
    {
        RUN_SCRIPT_FUNC("TestItemMultipleTypes");
    }

    SECTION("GameLogging")
    {
        RUN_SCRIPT_FUNC("TestGameLogging");
    }

    SECTION("HstringOperations")
    {
        RUN_SCRIPT_FUNC("TestHstringOperations");
    }

    SECTION("MathAdvanced")
    {
        RUN_SCRIPT_FUNC("TestMathAdvanced");
    }
}

// The search for cyclic garbage reads the objects of all threads, so the server makes it while none of them runs a script
TEST_CASE("CyclicScriptGarbageGoesBetweenScriptCalls")
{
    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    auto leave_owners {server->FindFunc<int32_t>(get_func("EntityOps::LeaveCyclicOwners"))};
    auto count_ended {server->FindFunc<int32_t>(get_func("EntityOps::CountEndedCyclicOwners"))};
    REQUIRE(leave_owners);
    REQUIRE(count_ended);

    // The script asks for the search, and it cannot begin before the script has returned
    REQUIRE(leave_owners.Call());
    CHECK(leave_owners.GetResult() == 0);
    REQUIRE(count_ended.Call());
    CHECK(count_ended.GetResult() == 0);

    nanotime deadline {nanotime::now() + std::chrono::seconds {30}};
    int32_t ended_owners {};

    while (ended_owners != 2 && nanotime::now() < deadline) {
        server->Unlock();
        coarse_sleep(std::chrono::milliseconds {1});
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        REQUIRE(count_ended.Call());
        ended_owners = count_ended.GetResult();
    }

    CHECK(ended_owners == 2);
}

TEST_CASE("ScriptActionsOnACustomEntityNeedItsLock")
{
    bool by_event {GENERATE(false, true)};
    CAPTURE(by_event);

    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    refcount_ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), false).hold_ref()};
    refcount_ptr<CustomEntity> target {server->EntityMngr.CreateCustomInnerEntity(cr, get_func("CoverageItem"), {}).hold_ref()};
    auto score_prop {target->GetProperties()->GetRegistrar()->FindProperty("MutableScore")};
    REQUIRE(score_prop);
    ident_t target_id {target->GetId()};
    auto subscribe {server->FindFunc<void, ident_t>(get_func("EntityOps::SubscribePulseOf"))};
    REQUIRE(subscribe);
    REQUIRE(subscribe.Call(target_id));

    auto act {server->FindFunc<void, ident_t>(get_func(by_event ? "EntityOps::FirePulseOf" : "EntityOps::DestroyTarget"))};
    REQUIRE(act);

    {
        string message {};
        auto prev_callback {exceptions::get_callback()};
        exceptions::set_callback([&message](string_view msg, const stack_trace::catched_data&, bool) { message = string(msg); });
        auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })};

        // Any script finds the entity by its id, whoever holds the lock
        server->RequireCurrentSyncContext()->Release();
        CHECK_FALSE(act.Call(target_id));
        INFO(message);
        CHECK(message.find("Entity access without sync") != string::npos);
    }

    server->RequireCurrentSyncContext()->SyncEntity(cr);
    REQUIRE_FALSE(target->IsDestroyed());
    CHECK(target->GetValueAsInt(score_prop.as_ptr()) == 0);

    REQUIRE(act.Call(target_id));
    CHECK(target->IsDestroyed() == !by_event);

    if (by_event) {
        CHECK(target->GetValueAsInt(score_prop.as_ptr()) == 6);
    }

    server->CrMngr.DestroyCritter(cr);
}

TEST_CASE("ComponentAndEventHandlesKeepTheirEntity")
{
    bool by_event {GENERATE(false, true)};
    bool entity_lives {GENERATE(false, true)};
    CAPTURE(by_event, entity_lives);

    ANGELSCRIPT_ENTITY_OPS_MAKE_SERVER();

    // The test takes the place of the scheduler and decides when the suspended call goes on
    function<void()> resume {};
    auto context_mngr {GetScriptBackend(ptr<BaseEngine>(server.get()))->GetContextMngr()};
    context_mngr->SetDelayedScheduler([&resume](timespan, function<void()> body) { resume = std::move(body); });
    auto clear_scheduler {scope_exit([&context_mngr]() noexcept { context_mngr->SetDelayedScheduler({}); })};

    refcount_ptr<Critter> cr {server->CreateCritter(get_func("TestCritter"), false).hold_ref()};
    refcount_nptr<CustomEntity> target {server->EntityMngr.CreateCustomInnerEntity(cr, get_func("CoverageItem"), {}).hold_ref()};
    auto registrar {target->GetProperties()->GetRegistrar()};
    auto marker_prop {registrar->FindProperty("Marker")};
    auto value_prop {registrar->FindProperty(by_event ? "MutableScore" : "Marker.Step")};
    REQUIRE(marker_prop);
    REQUIRE(value_prop);
    target->SetValueAsInt(marker_prop.as_ptr(), 1);

    int32_t base_refs {target->GetRefCount()};
    int32_t completions {0};
    bool completed_successfully {false};
    auto completion {[&](bool success) {
        completions++;
        completed_successfully = success;
    }};

    auto hold_handle {server->FindFunc<void, ident_t>(get_func(by_event ? "EntityOps::HoldPulse" : "EntityOps::HoldMarker"))};
    REQUIRE(hold_handle);
    REQUIRE(hold_handle.CallWithCompletion(completion, target->GetId()));
    REQUIRE(resume);
    CHECK(completions == 0);

    // The suspended call has no handle of the entity itself, only the one of its component or event
    REQUIRE(target->GetRefCount() == base_refs + 1);

    if (!entity_lives) {
        server->EntityMngr.DestroyEntity(target.as_ptr());
        REQUIRE(target->IsDestroyed());
        REQUIRE(target->GetRefCount() == 2);
        target.reset();
    }

    string message {};
    auto prev_callback {exceptions::get_callback()};
    exceptions::set_callback([&message](string_view msg, const stack_trace::catched_data&, bool) { message = string(msg); });
    auto restore_callback {scope_exit([prev = std::move(prev_callback)]() mutable noexcept { exceptions::set_callback(std::move(prev)); })};

    resume();
    INFO(message);
    CHECK(completions == 1);

    // An event of a destroyed entity has nobody to call, while its data must not be touched
    bool access_refused {!entity_lives && !by_event};
    CHECK(completed_successfully == !access_refused);
    CHECK((message.find("Access to destroyed entity") != string::npos) == access_refused);

    if (entity_lives) {
        CHECK(target->GetValueAsInt(value_prop.as_ptr()) == 6);
        CHECK(target->GetRefCount() == base_refs);
    }

    server->CrMngr.DestroyCritter(cr);
}

FO_END_NAMESPACE

#endif
