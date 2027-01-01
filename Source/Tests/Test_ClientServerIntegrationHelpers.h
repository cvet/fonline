// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "AngelScriptScripting.h"
#include "Application.h"
#include "Baker.h"
#include "Client.h"
#include "CritterView.h"
#include "DataSerialization.h"
#include "ImGuiStuff.h"
#include "ItemView.h"
#include "ResourcePack.h"
#include "Server.h"
#include "Test_BakerHelpers.h"
#include "Updater.h"

FO_BEGIN_NAMESPACE

namespace TestClientServerIntegration
{
    // Every test port lies below 32768: from there up Linux hands ports to outgoing connections, Windows and macOS
    // from 49152, and such a connection keeps a listener from starting
    inline std::atomic_uint16_t IntegrationTestPort {26000};

    // The baked static item shared by the server map and the client map, addressed by both sides
    static constexpr ident_t STATIC_ITEM_ID {5003};
    static constexpr mpos STATIC_ITEM_HEX {20, 20};

#if FO_ANGELSCRIPT_SCRIPTING
    inline auto MakeServerScriptBinary(const FileSystem& metadata_resources) -> vector<uint8_t>
    {
        BakerServerEngine compiler_engine {metadata_resources};

        return BakerTests::CompileInlineScripts(&compiler_engine, "ClientServerServerScripts",
            {
                {"Scripts/ClientServerIntegrationServer.fos", R"(
#include "ClientServerIntegrationServerShared.fos"

namespace ClientServerIntegrationServer
{
    int LoginCalls = 0;

    void UnitTestEntry()
    {
        UnitTestNoop();
    }

    // Inbound remote call: the engine dispatches it as void <namespace>::<CallName>(Player player, args...)
    [[ServerRemoteCall]]
    void UnitTestLogin(Player player)
    {
        LoginCalls++;

        // The login insert refuses an empty document, so the fresh session carries at least one stored value
        player.UnitTestLoginMark = 7;

        Player loggedPlayer = Game.LoginPlayerToNewRecord(player);

        // Handing the session a controlled critter drives the client through the whole world-entry protocol:
        // load map, add critter, initial property sync
        Critter cr = Game.CreateCritter("UnitTestSharedCritter".hstr(), true);
        // Keep the ground-item probes visible after movement, including in projects with distance-based visibility hooks
        cr.LookDistance = 20;
        loggedPlayer.SwitchCritter(cr);
        SwitchedCritters++;

        // Entering a real map is what runs the load-map protocol, and each session gets its own location because
        // reusing one would need cover the login context does not carry
        hstring[] mapPids = {"UnitTestSharedMap".hstr()};
        Location loc = Game.CreateLocation("UnitTestSharedLocation".hstr(), mapPids);
        Map map = loc.GetMapByIndex(0);
        cr.TransferToMap(map, mpos(10, 10));

        // Inventory and map items each take their own send path to the owning client
        Item carried = cr.AddItem("UnitTestSharedItem".hstr());
        carried.InventoryMark = -17;
        Item groundItem = map.AddItem(mpos(10, 10), "UnitTestSharedItem".hstr());
        // A draw sub-layer of the item's own, which only its synced data can carry to the client
        groundItem.DrawOrderSubLayer = 3;

        // A second critter on the same map arrives at the client as a foreign critter, which is a different
        // send path from the controlled one, and moving it drives the position updates
        Critter npc = Game.CreateCritter("UnitTestSharedCritter".hstr(), false);
        // The map already contains a baked NPC, so mark the one whose inventory we change
        npc.UnitTestClientMark = 23;
        Item npcItem = npc.AddItem("UnitTestSharedItem".hstr());
        npcItem.InventoryMark = 257;
        npc.AddItem("UnitTestSharedItem".hstr());
        WatchedNpcId = npc.Id;
        WatchedItemId = npcItem.Id;
        npc.TransferToMap(map, mpos(10, 11));
        NpcCritters++;

        // Attach and detach both push a message; leaving the attachment live would trip a client-side
        // verification when the session tears down with attached critters still linked
        npc.AttachToCritter(cr);
        npc.DetachFromCritter();

        cr.SendItems(cr.GetItems(), true, false);
    }

    int NpcCritters = 0;

    int UnitTestGetNpcCritters()
    {
        return NpcCritters;
    }

    int WorldSteps = 0;

    // A second inbound call is how the test runs server-side world changes inside a proper sync context:
    // the handler is entered with the calling player covered, the same way the login handler is
    [[ServerRemoteCall]]
    [[Async]]
    void UnitTestWorldStep(Player player, int step)
    {
        WorldSteps++;

        // A script fault driven by the caller's own payload: the peer picks the divisor
        if (step == 31337) {
            int divisor = step - 31337;
            WorldSteps += 1 / divisor;
        }

        Critter? controlled = player.GetControlledCritter();

        if (controlled is null) {
            return;
        }

        Critter cr = controlled;

        // The handler is entered with the calling player covered; everything else it reaches - the
        // controlled critter's map and its contents - has to be acquired explicitly
        Map? crMapCover = cr.GetMap();

        if (crMapCover !is null) {
            Game.Sync(cr, crMapCover);
        }
        else {
            Game.Sync(cr);
        }

        if (step == 0) {
            // Adding an item and pushing it out onto the map both send item messages to the owning client
            Item added = cr.AddItem("UnitTestSharedItem".hstr());

            if (crMapCover !is null) {
                Game.MoveItem(added, crMapCover, mpos(10, 10));
                // Written once the item is already drawn, so the client has to sort its sprite again
                added.DrawOrderSubLayer = 5;
            }
        }
        else if (step == 2) {
            // Moving the controlled critter sends a position update down to its own client
            cr.TransferToHex(mpos(11, 11));
            cr.TransferToHex(mpos(10, 10));
        }
        else if (step == 1) {
            // The reverse direction: the server calls into the logged-in client
            player.ClientCall.UnitTestClientPing(42);

            // Property writes on the controlled critter fan out as synchronized property messages
            cr.UnitTestClientMark = 11;
        }
        else if (step == 3) {
            // A second critter appearing on the map is what makes the client build a view for someone
            // other than its own character, which is a different message family from everything above
            if (crMapCover !is null) {
                Map crMap = crMapCover;
                Critter npc = crMap.AddCritter("UnitTestSharedCritter".hstr(), mpos(12, 12), mdir(0));
                Game.Sync(npc);
                SpawnedNpcId = npc.Id;

                npc.SetDir(mdir(1));
                npc.UnitTestClientMark = 7;
            }
        }
        else if (step == 4) {
            // Property writes keep the synchronized-property path busy; moving the critter is unreachable here,
            // because transferring one the caller does not control exceeds an inbound call's cover
            if (crMapCover !is null && SpawnedNpcId.value != 0) {
                Map crMap = crMapCover;
                Critter? npcHandle = crMap.GetCritter(SpawnedNpcId);

                if (npcHandle !is null) {
                    Critter npc = npcHandle;
                    Game.Sync(npc);
                    npc.UnitTestClientMark = 8;
                }
            }
        }
        else if (step == 7) {
            Item first = cr.AddItem("UnitTestSharedItem".hstr());
            Item second = cr.AddItem("UnitTestSharedItem".hstr());
            first.UnitTestItemMark = 71;
            second.UnitTestItemMark = 72;
            FirstInventoryId = first.Id;
            SecondInventoryId = second.Id;
            second.InventoryMark = 65539;
            player.ClientCall.UnitTestClientPing(1);
        }
        else if (step == 8 || step == 9) {
            Item? first = cr.GetItem(FirstInventoryId);
            Item? second = cr.GetItem(SecondInventoryId);
            if (first is null || second is null) return;

            first.InventoryMark = step == 8 ? 65539 : 0;
            second.InventoryMark = step == 9 ? 65539 : 0;
            player.ClientCall.UnitTestClientPing(1);
        }
        else if (step == 6) {
            // Dropping the map's one baked static item; the client watching the map must lose it too
            if (crMapCover !is null) {
                Map crMap = crMapCover;
                StaticItem[] statics = crMap.GetStaticItems();

                if (!statics.isEmpty()) {
                    crMap.RemoveStaticItem(statics[0]);
                }
            }
        }
        else if (step == 5) {
            // A property write on a critter the client only observes is a different fan-out from a write
            // on its own character, which step 1 already covers
            if (crMapCover !is null && SpawnedNpcId.value != 0) {
                Map crMap = crMapCover;
                Critter? npcHandle = crMap.GetCritter(SpawnedNpcId);

                if (npcHandle !is null) {
                    Critter npc = npcHandle;
                    Game.Sync(npc);
                    npc.UnitTestClientMark = 9;

                    for (uint8 dir = 0; dir < 6; dir++) {
                        npc.SetDir(mdir(dir));
                    }
                }
            }
        }
        else if (step == 10) {
            // Observers are written first, so a copy misrouted to the critter's own player would reach it ahead of
            // the call meant for that player
            cr.ObserversClientCall.UnitTestClientPing(100);
            cr.PlayerClientCall.UnitTestClientPing(1);
        }
        else if (step == 11) {
            Item changed = cr.AddItem("UnitTestSharedItem".hstr());
            changed.UnitTestItemMark = 111;
            changed.InventoryMark = 513;
            changed.RefreshVisibility();
            changed.Hidden = true;
            changed.Hidden = false;
            player.ClientCall.UnitTestClientPing(1);
        }
        else if (step >= 12 && step <= 17 && crMapCover !is null) {
            Critter? npc = crMapCover.GetCritter(WatchedNpcId);
            if (npc is null) return;

            Game.Sync(npc);
            Item? watched = npc.GetItem(WatchedItemId);
            if (watched is null) return;

            if (step == 13 || step == 14) {
                watched.Hidden = step == 13;
            }
            else if (step == 17) {
                Game.DestroyItem(watched);
            }
            else if (step == 12) {
                // The item stays visible, so both values reach the observer without a refresh
                watched.UnitTestItemMark = 27;
                watched.InventoryMark = 513;
            }
            else {
                watched.InventoryMark = step == 15 ? -1 : 513;
                watched.RefreshVisibility();
            }

            player.ClientCall.UnitTestClientPing(1);
        }
    }

    ident SpawnedNpcId;
    ident WatchedNpcId;
    ident WatchedItemId;
    ident FirstInventoryId;
    ident SecondInventoryId;

    int UnitTestGetWorldSteps()
    {
        return WorldSteps;
    }

    int ClientPropertyMismatch = -1;

    [[ServerRemoteCall]]
    [[Async]]
    void UnitTestCheckClientPropertyWrites(Player player)
    {
        int mismatch = 0;

        Critter? controlled = player.GetControlledCritter();

        if (controlled is null) {
            ClientPropertyMismatch = 31;
            return;
        }

        Critter cr = controlled;

        if (player.UnitTestPlayerMark != 7) mismatch |= 1;
        if (cr.UnitTestClientMark != 5) mismatch |= 2;

        Item[] items = cr.GetItems();
        bool itemFound = false;

        for (uint i = 0; i < items.length(); i++) {
            if (items[i].UnitTestItemMark == 6) itemFound = true;
        }

        if (!itemFound) mismatch |= 4;

        Map? mapHandle = cr.GetMap();

        if (mapHandle is null) {
            ClientPropertyMismatch = mismatch | 24;
            return;
        }

        Map map = mapHandle;
        Game.Sync(cr, map);

        if (map.UnitTestMapMark != 8) mismatch |= 8;

        Location? locationHandle = map.GetLocation();

        if (locationHandle is null) {
            ClientPropertyMismatch = mismatch | 16;
            return;
        }

        Location location = locationHandle;
        Game.Sync(map, location);

        if (location.UnitTestLocationMark != 9) mismatch |= 16;

        ClientPropertyMismatch = mismatch;
    }

    int UnitTestGetClientPropertyMismatch()
    {
        return ClientPropertyMismatch;
    }

    int EveryArgCalls = 0;
    int EveryArgMismatch = 0;

    // Every wire-representable argument shape in one inbound call, so each type's marshalling branch runs
    [[ServerRemoteCall]]
    void UnitTestEveryArgToServer(Player player, int8 i8, int16 i16, int i32, int64 i64, uint8 u8, uint16 u16, uint32 u32, uint64 u64, float f32, double f64, bool flag, string text, hstring hash, ident id, timespan span, ucolor color, mpos hex, ipos offset, int[] ints, string[] texts, hstring[] hashes)
    {
        EveryArgCalls++;

        if (i8 != 1 || i16 != 2 || i32 != 3 || i64 != 4) EveryArgMismatch |= 1;
        if (u8 != 5 || u16 != 6 || u32 != 7 || u64 != 8) EveryArgMismatch |= 2;
        if (f32 != 1.5f || f64 != 2.5) EveryArgMismatch |= 4;
        if (!flag || text != "wire" || hash != "UnitTestSharedItem".hstr()) EveryArgMismatch |= 8;
        if (span != timespan(9, 3)) EveryArgMismatch |= 16;
        if (color != ucolor(1, 2, 3, 4)) EveryArgMismatch |= 32;
        if (hex != mpos(4, 5) || offset != ipos(-6, 7)) EveryArgMismatch |= 64;
        if (ints.length() != 2 || ints[1] != 20) EveryArgMismatch |= 128;
        if (texts.length() != 2 || texts[1] != "b") EveryArgMismatch |= 256;
        if (hashes.length() != 2 || hashes[1] != "UnitTestSharedCritter".hstr()) EveryArgMismatch |= 512;

        // Send the same shapes back the other way
        player.ClientCall.UnitTestEveryArgToClient(i8, i16, i32, i64, u8, u16, u32, u64, f32, f64, flag, text, hash, id, span, color, hex, offset, ints, texts, hashes);
    }

    int UnitTestGetEveryArgCalls()
    {
        return EveryArgCalls;
    }

    int UnitTestGetEveryArgMismatch()
    {
        return EveryArgMismatch;
    }

    int SwitchedCritters = 0;

    int UnitTestGetSwitchedCritters()
    {
        return SwitchedCritters;
    }

    int UnitTestGetLoginCalls()
    {
        return LoginCalls;
    }
}
)"},
                {"Scripts/ClientServerIntegrationServerShared.fos", R"(
namespace ClientServerIntegrationServer
{
    void UnitTestNoop() {}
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
#endif

#if FO_ANGELSCRIPT_SCRIPTING
    inline auto MakeClientScriptBinary(const FileSystem& metadata_resources) -> vector<uint8_t>
    {
        BakerClientEngine compiler_engine {metadata_resources};

        return BakerTests::CompileInlineScripts(&compiler_engine, "ClientServerClientScripts",
            {
                {"Scripts/ClientServerIntegrationClient.fos", R"(
#include "ClientServerIntegrationClientShared.fos"

namespace ClientServerIntegrationClient
{
    int ConnectingCalls = 0;
    int ConnectedCalls = 0;
    int LoginSuccessCalls = 0;
    int DisconnectedCalls = 0;
    int ReceivedItemCount = 0;
    int ReceivedMapOwnedItemCount = 0;

    [[ModuleInit]]
    void InitClientServerIntegrationClient()
    {
        Game.OnConnecting.Subscribe(OnConnecting);
        Game.OnConnected.Subscribe(OnConnected);
        Game.OnLoginSuccess.Subscribe(OnLoginSuccess);
        Game.OnDisconnected.Subscribe(OnDisconnected);
        Game.OnReceiveItems.Subscribe(OnReceiveItems);
    }

    // Items sent through Critter.SendItems arrive as detached views: ownership is not a synchronized
    // property, so without an explicit mode they would keep the zero default and read as map items
    [[Event]]
    void OnReceiveItems(Item[] items, any contextParam)
    {
        ReceivedItemCount += items.length();

        for (int i = 0; i < int(items.length()); i++) {
            if (items[i].Ownership == ItemOwnership::MapHex) {
                ReceivedMapOwnedItemCount++;
            }
        }
    }

    [[Event]]
    void OnConnecting()
    {
        ConnectingCalls++;
    }

    [[Event]]
    void OnConnected()
    {
        ConnectedCalls++;
    }

    [[Event]]
    void OnLoginSuccess()
    {
        LoginSuccessCalls++;
    }

    [[Event]]
    void OnDisconnected()
    {
        DisconnectedCalls++;
    }

    void UnitTestEntry()
    {
        UnitTestNoop();
    }

    int UnitTestGetConnectingCalls()
    {
        return ConnectingCalls;
    }

    int UnitTestGetConnectedCalls()
    {
        return ConnectedCalls;
    }

    int UnitTestGetLoginSuccessCalls()
    {
        return LoginSuccessCalls;
    }

    int UnitTestGetDisconnectedCalls()
    {
        return DisconnectedCalls;
    }

    int UnitTestGetReceivedItemCount()
    {
        return ReceivedItemCount;
    }

    int UnitTestGetReceivedMapOwnedItemCount()
    {
        return ReceivedMapOwnedItemCount;
    }

    int UnitTestReadObservedInventory()
    {
        if (!HasCurMap) return -1;

        Critter[] others = CurMap.GetCritters(CritterFindType::NonPlayers);
        uint watched = others.length();
        for (uint i = 0; i < others.length(); i++) {
            if (others[i].UnitTestClientMark == 23) {
                if (watched != others.length()) return -7;
                watched = i;
            }
        }

        if (watched == others.length()) return -2;
        Item[] items = others[watched].GetItems();
        if (items.isEmpty()) return 0;
        if (items.length() != 1) return -3;
        if (items[0].Ownership != ItemOwnership::CritterInventory || items[0].CritterId != others[watched].Id) return -4;
        if (items[0].InventoryMark == 513 && items[0].UnitTestItemMark != 27) return -5;
        if (items[0].InventoryMark <= 0) return -6;
        return items[0].InventoryMark;
    }

    string UnitTestReadCritterModelName(Critter cr)
    {
        return cr.ModelName.str;
    }

    void UnitTestSendLogin()
    {
        CurPlayer.ServerCall.UnitTestLogin();
    }

    void UnitTestSendWorldStep(int step)
    {
        CurPlayer.ServerCall.UnitTestWorldStep(step);
    }

    int EveryArgEchoes = 0;
    int EveryArgEchoMismatch = 0;

    int UnitTestSendEveryArg()
    {
        int[] ints = {10, 20};
        string[] texts = {"a", "b"};
        hstring[] hashes = {"UnitTestSharedItem".hstr(), "UnitTestSharedCritter".hstr()};

        CurPlayer.ServerCall.UnitTestEveryArgToServer(1, 2, 3, 4, 5, 6, 7, 8, 1.5f, 2.5, true, "wire", "UnitTestSharedItem".hstr(), CurPlayer.Id, timespan(9, 3), ucolor(1, 2, 3, 4), mpos(4, 5), ipos(-6, 7), ints, texts, hashes);
        return 0;
    }

    [[ClientRemoteCall]]
    void UnitTestEveryArgToClient(int8 i8, int16 i16, int i32, int64 i64, uint8 u8, uint16 u16, uint32 u32, uint64 u64, float f32, double f64, bool flag, string text, hstring hash, ident id, timespan span, ucolor color, mpos hex, ipos offset, int[] ints, string[] texts, hstring[] hashes)
    {
        EveryArgEchoes++;

        if (i8 != 1 || i16 != 2 || i32 != 3 || i64 != 4) EveryArgEchoMismatch |= 1;
        if (u8 != 5 || u16 != 6 || u32 != 7 || u64 != 8) EveryArgEchoMismatch |= 2;
        if (f32 != 1.5f || f64 != 2.5) EveryArgEchoMismatch |= 4;
        if (!flag || text != "wire" || hash != "UnitTestSharedItem".hstr()) EveryArgEchoMismatch |= 8;
        if (span != timespan(9, 3)) EveryArgEchoMismatch |= 16;
        if (color != ucolor(1, 2, 3, 4)) EveryArgEchoMismatch |= 32;
        if (hex != mpos(4, 5) || offset != ipos(-6, 7)) EveryArgEchoMismatch |= 64;
        if (ints.length() != 2 || ints[1] != 20) EveryArgEchoMismatch |= 128;
        if (texts.length() != 2 || texts[1] != "b") EveryArgEchoMismatch |= 256;
        if (hashes.length() != 2 || hashes[1] != "UnitTestSharedCritter".hstr()) EveryArgEchoMismatch |= 512;
    }

    int UnitTestGetEveryArgEchoes()
    {
        return EveryArgEchoes;
    }

    int UnitTestGetEveryArgEchoMismatch()
    {
        return EveryArgEchoMismatch;
    }

    int ClientPings = 0;

    // Inbound on the client side: the engine dispatches it as void <namespace>::<CallName>(args...) with no
    // player argument, which is the only shape difference from the server-side handler
    [[ClientRemoteCall]]
    void UnitTestClientPing(int value)
    {
        ClientPings += value;
    }

    int UnitTestGetClientPings()
    {
        return ClientPings;
    }

    int UnitTestCheckPrivateInventory()
    {
        if (!HasChosen) return -1;

        Item[] ownItems = Chosen.GetItems("UnitTestSharedItem".hstr());
        if (ownItems.length() != 2) return -2;
        Item? original = Chosen.GetItem(ItemProperty::InventoryMark, -17);
        if (original is null) return -3;
        Item? refreshed = Chosen.GetItem(ItemProperty::UnitTestItemMark, 111);
        if (refreshed is null || refreshed.InventoryMark != 513) return -4;
        if (refreshed.CritterId != Chosen.Id || refreshed.Ownership != ItemOwnership::CritterInventory) return -5;
        return 0;
    }

    int UnitTestDriveChosen()
    {
        if (!HasChosen) return -1;
        if (!HasCurMap) return -2;

        // Both of these travel to the server as player commands and come back as authoritative state
        Chosen.MoveToHex(mpos(12, 12), ipos(0, 0), 10);
        Chosen.ChangeDir(mdir(2));

        return 0;
    }

    int UnitTestWriteChosenProperty()
    {
        if (!HasChosen) return -1;
        if (!HasCurMap) return -2;
        if (!HasCurLocation) return -3;
        if (!HasCurPlayer) return -4;

        // A ModifiableByClient property is the one thing a client may write straight into the world state,
        // and each entity kind takes its own send-value path on the way out
        Chosen.UnitTestClientMark = 5;

        Item[] ownItems = Chosen.GetItems();

        if (!ownItems.isEmpty()) {
            ownItems[0].UnitTestItemMark = 6;
        }

        CurPlayer.UnitTestPlayerMark = 7;

        CurMap.UnitTestMapMark = 8;
        CurLocation.UnitTestLocationMark = 9;
        CurPlayer.ServerCall.UnitTestCheckClientPropertyWrites();

        return 0;
    }

    // Driving the chosen critter from the client is what makes it send movement messages, which is the
    // only way the server-side move handlers are entered
    int UnitTestDriveChosenMovement()
    {
        if (!HasChosen) return -1;
        if (!HasCurMap) return -2;

        Critter chosen = Chosen;
        mpos start = chosen.Hex;

        // A path request, a direction step and a stop each send their own message
        chosen.MoveToHex(mpos(start.x + 2, start.y + 1), ipos(0, 0), 1000);
        chosen.StopMove();

        for (uint8 dir = 0; dir < 6; dir++) {
            chosen.MoveToDir(mdir(dir), 1000);
        }

        chosen.StopMove();

        // A cut path and a zero-speed request are the remaining argument shapes
        chosen.MoveToHex(mpos(start.x + 1, start.y), 1, ipos(4, 4), 500);
        chosen.StopMove();

        // Writing a client-modifiable property is what drives the server property handler
        chosen.UnitTestClientMark = 21;

        // A client-local item lives only on this side and carries no server id; it is created here rather
        // than in the polled inspection so the map does not grow one per poll
        CurMap.CreateLocalItem("UnitTestSharedItem".hstr(), mpos(start.x + 2, start.y));

        // Each entity kind has its own client-writable property, and each one takes its own arm of the
        // send-value handler on the client and of the property handler on the server
        CurPlayer.UnitTestPlayerMark = 31;

        Item[] ownItems = chosen.GetItems();

        if (!ownItems.isEmpty()) {
            ownItems[0].UnitTestItemMark = 41;
        }

        return 0;
    }

    int UnitTestInspectChosenWorld()
    {
        if (!HasChosen) return -1;
        if (!HasCurMap) return -2;

        // The inventory and the map contents arrived over the wire, so the client can enumerate both
        if (Chosen.GetItems().isEmpty()) return -3;

        // Map contents are not asserted on: the world steps move items between the inventory and the map,
        // so the count here depends on which step last landed
        Item[] landedItems = CurMap.GetItems();

        // The login's ground item carries a draw sub-layer of its own, and the inspection waits until the client
        // holds that value as well
        bool layeredItemArrived = false;

        for (uint i = 0; i < landedItems.length(); i++) {
            if (landedItems[i].Id.value != 0 && landedItems[i].DrawOrderSubLayer == 3) {
                layeredItemArrived = true;
            }
        }

        if (!layeredItemArrived) return -20;

        if (CurMap.GetCritters(CritterFindType::Any).isEmpty()) return -5;
        if (CurMap.GetCritter(Chosen.Id) is null) return -6;

        CurMap.GetHexScreenPos(Chosen.Hex);
        CurMap.IsHexVisible(Chosen.Hex);
        CurMap.GetVisibleHexes();
        CurMap.RebuildFog();
        CurMap.RedrawMap();

        // Fog shapes build only outside mapper mode, so a real session is the only place they are reachable; the
        // three layers cover the follow, pinned and traced shape inputs
        FogLayer following = CurMap.AddFog(Chosen, DrawOrderType::Last);
        following.Radius = 5;
        following.Distance = 7;
        following.ExtraLength = 2;
        following.Traced = false;

        FogLayer pinned = CurMap.AddFog(mpos(Chosen.Hex.x + 2, Chosen.Hex.y + 2), DrawOrderType::Last);
        pinned.Radius = 3;
        pinned.OvalRoundness = 0.5f;
        pinned.EdgeNoise = 0.0f;

        FogLayer traced = CurMap.AddFog(Chosen, DrawOrderType::Last);
        traced.Traced = true;
        traced.Radius = 4;
        traced.Distance = 6;
        traced.CheckShootBlocks = false;
        traced.OverlayColor = ucolor(200, 40, 40, 128);
        traced.CenterColor = ucolor(255, 200, 200, 200);

        // The shapes morph over time, so several frames are drawn before the layers are taken down
        for (int i = 0; i < 4; i++) {
            CurMap.RebuildFog();
            CurMap.RedrawMap();
        }

        pinned.Enabled = false;
        CurMap.RebuildFog();

        following.Dispose();
        pinned.Dispose();
        traced.Dispose();
        CurMap.RebuildFog();

        // The map query surface only answers against a real session world, so it is walked here rather
        // than from the mapper, which has no chosen critter and no critter list to search
        mpos here = Chosen.Hex;
        mpos there = mpos(here.x + 3, here.y + 2);

        CurMap.GetPath(here, there, 0);
        CurMap.GetPath(Chosen, there, 1);
        if (CurMap.GetPathLength(here, there, 0) < 0) return -7;
        if (CurMap.GetPathLength(Chosen, there, 1) < 0) return -8;

        CurMap.GetCritterOnHex(here, CritterFindType::Any);
        CurMap.GetCritterInRadius(here, 5, CritterFindType::Any);
        CurMap.GetCrittersOnHex(here, CritterFindType::Any);
        CurMap.GetCrittersInRadius(here, 5, CritterFindType::Players);
        CurMap.GetCrittersInPath(here, there, 0.0f, 6, CritterFindType::Any);

        mpos preBlockHex;
        mpos blockHex;
        CurMap.GetCrittersWithBlockInPath(here, there, 0.0f, 6, CritterFindType::Any, preBlockHex, blockHex);

        mpos walked = here;
        CurMap.MoveHexByDir(walked, mdir(0));
        CurMap.MoveHexByDir(walked, mdir(3), 2);

        CurMap.MoveScreenToHex(there, ipos16(0, 0), 20, true);
        CurMap.SetTransparentEgg(TransparentEggSlot::Primary, Chosen);
        CurMap.SetTransparentEgg(TransparentEggSlot::Secondary, here, ipos(0, 0), isize(8, 8), TransparentEggTarget::Structure);

        // The global lookups resolve against the current map, so they only answer in a session
        if (Game.GetCritter(Chosen.Id) is null) return -9;
        // A zero id is rejected rather than answered - the two lookups disagree on which, so both are probed
        int zeroIdRejections = 0;
        try { if (Game.GetCritter(ident()) !is null) return -10; } catch { zeroIdRejections++; }
        if (Game.GetCritters("UnitTestSharedCritter".hstr(), CritterFindType::Any).isEmpty()) return -11;
        if (!Game.GetCritters("UnitTestSharedItem".hstr(), CritterFindType::Any).isEmpty()) return -12;

        Game.GetCritters(Game.GetProtoCritter("UnitTestSharedCritter".hstr()), CritterFindType::Any);
        Game.GetCritters(CritterFindType::NonPlayers);
        Game.SortCrittersByDeep(Game.GetCritters(CritterFindType::Any));

        // Distance is defined only for placed entities, so map items are used, and the lookup targets a
        // server-owned item because a client-local one carries no id
        Item[] mapItems = CurMap.GetItems();

        for (uint i = 0; i < mapItems.length(); i++) {
            Item mapItem = mapItems[i];

            if (mapItem.Id.value == 0) {
                continue;
            }

            if (Game.GetItem(mapItem.Id) is null) return -13;
            if (Game.GetDistance(Chosen, mapItem) < 0) return -14;
            if (Game.GetDistance(mapItem, Chosen) < 0) return -15;
            if (Game.GetDistance(mapItem, mapItem) != 0) return -16;
            Game.GetDistance(mapItem, Chosen.Hex);
            Game.GetDistance(Chosen.Hex, mapItem);
            break;
        }

        try { if (Game.GetItem(ident()) !is null) return -17; } catch { zeroIdRejections++; }
        if (zeroIdRejections == 0) return -19;
        if (Game.GetDistance(Chosen, Chosen) != 0) return -18;
        Game.GetDistance(Chosen, Chosen.Hex);
        Game.GetDistance(Chosen.Hex, Chosen);

        // The inventory side of the same surface
        if (Chosen.GetItems("UnitTestSharedItem".hstr()).length() != Chosen.GetItems().length()) return -20;
        Chosen.GetBodyAngle();

        ipos bonePos;
        Chosen.GetBonePos("Root".hstr(), bonePos);

        return 0;
    }
}
)"},
                {"Scripts/ClientServerIntegrationClientShared.fos", R"(
namespace ClientServerIntegrationClient
{
    void UnitTestNoop() {}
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
#endif

    inline auto MakeServerTestSettings(uint16_t port) -> GlobalSettings
    {
        auto settings {GlobalSettings(false)};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedServerSettings(settings);
        BakerTests::OverrideSetting(settings.Network.ServerPort, port);

        return settings;
    }

    inline auto MakeClientTestSettings(uint16_t port) -> GlobalSettings
    {
        auto settings {GlobalSettings(false)};

        settings.SetupDefaultSettings();
        settings.ApplyAutoSettings({});

        BakerTests::ApplySelfContainedClientSettings(settings);
        BakerTests::OverrideSetting(settings.Network.ServerPort, port);
        BakerTests::OverrideSetting(settings.Client.DefaultSplashPack, string {"TestUpdaterUi"});

        return settings;
    }

    inline auto MakeTempClientUpdaterBakeDir(string_view name) -> string
    {
        std::chrono::steady_clock::rep suffix {std::chrono::steady_clock::now().time_since_epoch().count()};
        string dir_name {strex("lf_client_updater_{}_{}", name, suffix).str()};
        std::filesystem::path base {std::filesystem::temp_directory_path() / std::filesystem::path {fs::make_path(dir_name)}};
        return fs::path_to_string(base);
    }

    inline auto PrepareClientUpdaterBakeOutput() -> string
    {
        string bake_dir {MakeTempClientUpdaterBakeDir("resources")};
        string fonts_dir {strex(bake_dir).combine_path("Embedded/Fonts").str()};

        REQUIRE(fs::create_directories(fonts_dir));

        vector<uint8_t> default_font {BakerTests::MakeDefaultTestFont()};
        REQUIRE(fs::write_file(strex(fonts_dir).combine_path("FOnline-Regular.ttf").str(), default_font));

        string effects_dir {strex(bake_dir).combine_path("Embedded/Effects").str()};
        REQUIRE(fs::create_directories(effects_dir));

        for (string_view name : {"ImGui_Default", "2D_Default", "Flush_RenderTarget"}) {
            REQUIRE(fs::write_file(strex(effects_dir).combine_path(strex("{}.fofx", name).str()).str(), "[Effect]\nPasses = 1\n"));
            REQUIRE(fs::write_file(strex(effects_dir).combine_path(strex("{}.fofx-1-info", name).str()).str(), "[EffectInfo]\n"));
        }

        FileSystem ui_resources {};
        ui_resources.AddDirSource(strex(bake_dir).combine_path("Embedded").str(), true);
        auto ui_files {ui_resources.GetAllFiles()};
        ResourcePackWriter ui_pack {strex(bake_dir).combine_path("TestUpdaterUi.fores").str()};

        for (size_t i {0}; i < ui_files.GetFilesCount(); i++) {
            auto file {ui_resources.ReadFile(ui_files.GetFileByIndex(i).GetPath())};
            REQUIRE(file);
            ui_pack.AddFile(file.GetPath(), file.GetDataSpan());
        }

        ui_pack.Finish();

        return bake_dir;
    }

    // An install and the server's published packs that differ by one incompressible pack, so the link and not the
    // compressor decides how long its transfer takes
    class UpdaterTransferFixture final
    {
    public:
        UpdaterTransferFixture(size_t payload_size, uint64_t seed)
        {
            REQUIRE(fs::create_directories(_published));
            REQUIRE(fs::create_directories(_writable));

            vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

            for (const string& directory : {_install, _published}) {
                ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
                writer.AddFile("Metadata.fometa-client", metadata);
                writer.Finish();
            }

            vector<uint8_t> payload {vector<uint8_t>(payload_size)};
            random_generator generator {seed};

            for (uint8_t& value : payload) {
                value = numeric_cast<uint8_t>(generator.next_between(0, 255));
            }

            string published_pack {strex(_published).combine_path("Art.fores").str()};
            ResourcePackWriter writer {published_pack, {0, 100}};
            writer.AddFile("Payload.bin", payload);
            writer.Finish();

            auto published_bytes {fs::read_file(published_pack)};
            REQUIRE(published_bytes);
            _publishedBytes = std::move(*published_bytes);
        }
        UpdaterTransferFixture(const UpdaterTransferFixture&) = delete;
        UpdaterTransferFixture(UpdaterTransferFixture&&) noexcept = delete;
        auto operator=(const UpdaterTransferFixture&) = delete;
        auto operator=(UpdaterTransferFixture&&) noexcept = delete;
        ~UpdaterTransferFixture()
        {
            (void)fs::remove_dir_tree(_install);
            (void)fs::remove_dir_tree(_publishedRoot);
            (void)fs::remove_dir_tree(_writable);
        }

        [[nodiscard]] auto GetPublishedBytes() const -> const string& { return _publishedBytes; }
        [[nodiscard]] auto GetTempPackPath() const -> string { return strex(_writable).combine_path("Resources").combine_path("~Art.fores").str(); }
        [[nodiscard]] auto GetFinalPackPath() const -> string { return strex(_writable).combine_path("Resources").combine_path("Art.fores").str(); }

        auto MakeServerSettings(uint16_t port) const -> GlobalSettings
        {
            GlobalSettings settings {MakeServerTestSettings(port)};
            BakerTests::OverrideSetting(settings.Common.Packaged, true);
            BakerTests::OverrideSetting(settings.Common.ResourcesPath, _publishedRoot);
            auto pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
            settings.ApplyConfigFile(pack_config, "");
            BakerTests::OverrideSetting(settings.Common.PlatformBinariesPath, strex(_published).combine_path("NoBinaries").str());
            BakerTests::OverrideSetting(settings.Network.DisableInterthreadCommunication, true);
            BakerTests::OverrideSetting(settings.ServerNetwork.DisableNetworking, false);
            BakerTests::OverrideSetting(settings.ServerNetwork.EnableUdp, true);
            return settings;
        }

        auto MakeClientSettings(uint16_t port) const -> GlobalSettings
        {
            GlobalSettings settings {MakeClientTestSettings(port)};
            BakerTests::OverrideSetting(settings.Common.Packaged, true);
            BakerTests::OverrideSetting(settings.Common.ResourcesPath, _install);
            BakerTests::OverrideSetting(settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
            BakerTests::OverrideSetting(settings.ClientNetwork.ProxyType, 0);
            BakerTests::OverrideSetting(settings.ClientNetwork.UseUdp, true);
            auto pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
            settings.ApplyConfigFile(pack_config, "");
            settings.ApplyWritableRoot(_writable);
            FileSystem metadata_source {};
            AddClientPackSource(metadata_source, settings, METADATA_PACK_NAME, true);
            REQUIRE_FALSE(ReadResourceConfig(metadata_source, false));
            return settings;
        }

    private:
        string _install {PrepareClientUpdaterBakeOutput()};
        string _publishedRoot {MakeTempClientUpdaterBakeDir("published")};
        string _published {strex(_publishedRoot).combine_path("Client").str()};
        string _writable {MakeTempClientUpdaterBakeDir("writable")};
        string _publishedBytes {};
    };

    // Collects the log of one test under its own callback name
    class UpdaterLogProbe final
    {
    public:
        explicit UpdaterLogProbe(string_view name) :
            _name {name}
        {
            logging::set_callback(_name, [this](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
                std::scoped_lock locker {_locker};
                _lines.emplace_back(message);
            });
        }
        UpdaterLogProbe(const UpdaterLogProbe&) = delete;
        UpdaterLogProbe(UpdaterLogProbe&&) noexcept = delete;
        auto operator=(const UpdaterLogProbe&) = delete;
        auto operator=(UpdaterLogProbe&&) noexcept = delete;
        ~UpdaterLogProbe() { logging::set_callback(_name, {}); }

        auto CountLines(string_view part) -> ptrdiff_t
        {
            std::scoped_lock locker {_locker};
            return std::ranges::count_if(_lines, [part](const string& line) { return line.find(part) != string::npos; });
        }

        // Called before each client frame until the pack is promoted, so the frame that finishes the pack is left out.
        // That frame checks and installs the pack without answering pings, and a slow disk outlasts a short timeout
        void MarkClientFrame()
        {
            std::scoped_lock locker {_locker};
            bool promoted {std::ranges::any_of(_lines, [](const string& line) { return line.find("promoted downloaded file") != string::npos; })};

            if (!promoted) {
                _downloadLines = _lines.size();
            }
        }

        auto CountLinesDuringDownload(string_view part) -> size_t
        {
            std::scoped_lock locker {_locker};
            size_t count {};

            for (size_t i {0}; i < _downloadLines; i++) {
                if (_lines[i].find(part) != string::npos) {
                    count++;
                }
            }

            return count;
        }

    private:
        string _name;
        std::mutex _locker {};
        vector<string> _lines {};
        size_t _downloadLines {};
    };

    // Properties of the one baked static item both map blobs carry, so a server-side removal of it is
    // observable in the client's map view
    template<typename TEngine>
    inline auto MakeStaticItemPropsBlob(TEngine& engine) -> vector<uint8_t>
    {
        auto registrar {engine.GetPropertyRegistrar(engine.Hashes.to_hashed_string("Item"))};
        REQUIRE(static_cast<bool>(registrar));

        auto static_prop {registrar->FindProperty("Static")};
        auto ownership_prop {registrar->FindProperty("Ownership")};
        auto hex_prop {registrar->FindProperty("Hex")};
        REQUIRE(static_cast<bool>(static_prop));
        REQUIRE(static_cast<bool>(ownership_prop));
        REQUIRE(static_cast<bool>(hex_prop));

        Properties props {registrar};
        props.SetValue<bool>(static_prop, true);
        props.SetValue<ItemOwnership>(ownership_prop, ItemOwnership::MapHex);
        props.SetValue<mpos>(hex_prop, STATIC_ITEM_HEX);

        vector<uint8_t> props_data {};
        set<hstring> str_hashes {};
        props.StoreAllData(props_data, str_hashes);
        return props_data;
    }

    // Authored content, so map creation runs the content generator instead of skipping it. Layout is the hash
    // table, then critter records, then item records; each record is an id, a proto hash and a props blob
    template<typename TEngine>
    inline auto MakeStaticServerMapBlob(TEngine& engine) -> vector<uint8_t>
    {
        hstring critter_pid {engine.Hashes.to_hashed_string("UnitTestSharedCritter")};
        hstring item_pid {engine.Hashes.to_hashed_string("UnitTestSharedItem")};

        // A default-constructed property set still serializes to a non-empty blob, so it is produced here
        // rather than writing a zero size the reader cannot restore from
        auto make_default_props_blob {[&engine](string_view type_name) {
            auto registrar {engine.GetPropertyRegistrar(engine.Hashes.to_hashed_string(type_name))};
            REQUIRE(static_cast<bool>(registrar));

            Properties props {registrar};
            vector<uint8_t> props_data {};
            set<hstring> str_hashes {};
            props.StoreAllData(props_data, str_hashes);
            return props_data;
        }};

        vector<uint8_t> critter_props {make_default_props_blob("Critter")};
        vector<uint8_t> item_props {make_default_props_blob("Item")};

        vector<uint8_t> map_data {};
        data_writer writer {data_writer(map_data)};

        writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
        writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);

        vector<string> hashed_strings {string {critter_pid.as_str()}, string {item_pid.as_str()}};
        writer.write<uint32_t>(numeric_cast<uint32_t>(hashed_strings.size()));

        for (const string& hashed_string : hashed_strings) {
            writer.write<uint32_t>(numeric_cast<uint32_t>(hashed_string.length()));
            writer.write_string_bytes(hashed_string);
        }

        writer.write<uint32_t>(uint32_t {1});
        writer.write<ident_t::underlying_type>(ident_t::underlying_type {5001});
        writer.write<hstring::hash_t>(critter_pid.as_hash());
        writer.write<uint32_t>(numeric_cast<uint32_t>(critter_props.size()));

        if (!critter_props.empty()) {
            writer.write_bytes({critter_props.data(), critter_props.size()});
        }

        vector<uint8_t> static_item_props {MakeStaticItemPropsBlob(engine)};

        writer.write<uint32_t>(uint32_t {2});
        writer.write<ident_t::underlying_type>(ident_t::underlying_type {5002});
        writer.write<hstring::hash_t>(item_pid.as_hash());
        writer.write<uint32_t>(numeric_cast<uint32_t>(item_props.size()));

        if (!item_props.empty()) {
            writer.write_bytes({item_props.data(), item_props.size()});
        }

        writer.write<ident_t::underlying_type>(STATIC_ITEM_ID.underlying_value());
        writer.write<hstring::hash_t>(item_pid.as_hash());
        writer.write<uint32_t>(numeric_cast<uint32_t>(static_item_props.size()));
        writer.write_bytes({static_item_props.data(), static_item_props.size()});

        return map_data;
    }

    template<typename TEngine>
    inline auto MakeStaticClientMapBlob(TEngine& engine) -> vector<uint8_t>
    {
        hstring item_pid {engine.Hashes.to_hashed_string("UnitTestSharedItem")};
        vector<uint8_t> static_item_props {MakeStaticItemPropsBlob(engine)};

        vector<uint8_t> map_data {};
        data_writer writer {data_writer(map_data)};
        writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
        writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);

        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(numeric_cast<uint32_t>(item_pid.as_str().length()));
        writer.write_string_bytes(item_pid.as_str());

        writer.write<uint32_t>(uint32_t {1});
        writer.write<ident_t::underlying_type>(STATIC_ITEM_ID.underlying_value());
        writer.write<hstring::hash_t>(item_pid.as_hash());
        writer.write<uint32_t>(numeric_cast<uint32_t>(static_item_props.size()));
        writer.write_bytes({static_item_props.data(), static_item_props.size()});

        return map_data;
    }

    template<typename TEngine>
    inline auto MakeMapProtoBlob(TEngine& proto_engine, hstring type_name, string_view proto_name, msize map_size) -> vector<uint8_t>
    {
        vector<uint8_t> props_data {};
        set<hstring> str_hashes {};

        auto registrar {proto_engine.GetPropertyRegistrar(type_name)};
        REQUIRE(static_cast<bool>(registrar));

        ProtoMap proto {proto_engine.Hashes.to_hashed_string(proto_name), registrar};
        proto.SetSize(map_size);
        proto.GetProperties()->StoreAllData(props_data, str_hashes);

        vector<uint8_t> protos_data {};
        data_writer writer {data_writer(protos_data)};

        writer.write<uint32_t>(uint32_t {0});
        ignore_unused(str_hashes);
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint16_t>(numeric_cast<uint16_t>(type_name.as_str().length()));
        writer.write_string_bytes(type_name.as_str());
        writer.write<uint16_t>(numeric_cast<uint16_t>(proto_name.length()));
        writer.write_string_bytes(proto_name);
        writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));

        if (!props_data.empty()) {
            writer.write_bytes({props_data.data(), props_data.size()});
        }

        return protos_data;
    }

    inline auto MakeServerTestResources() -> FileSystem
    {
        // The login handshake is a remote call, so both sides declare it: inbound on the server, outbound on
        // the client. The subsystem hint is the owning script file, whose stem becomes the handler namespace
        auto metadata_blob {BakerTests::MakeMetadataBlob({
            {"Property",
                {
                    {"Player", "Server", "int32", "UnitTestLoginMark", "Mutable", "Persistent"},
                    {"Critter", "Common", "int32", "UnitTestClientMark", "Mutable", "PublicSync", "ModifiableByClient"},
                    // One client-writable property per entity kind, so each send-value handler has a path
                    {"Item", "Common", "int32", "UnitTestItemMark", "Mutable", "PublicSync", "ModifiableByClient"},
                    {"Item", "Common", "int32", "InventoryMark", "Mutable", "PublicSync", "Persistent"},
                    {"Player", "Common", "int32", "UnitTestPlayerMark", "Mutable", "PublicSync", "ModifiableByClient"},
                    {"Map", "Common", "int32", "UnitTestMapMark", "Mutable", "PublicSync", "ModifiableByAnyClient"},
                    {"Location", "Common", "int32", "UnitTestLocationMark", "Mutable", "PublicSync", "ModifiableByAnyClient"},
                }},
            {"RemoteCall",
                {
                    {"UnitTestLogin", "ClientServerIntegrationServer.fos", "In"},
                    {"UnitTestWorldStep", "ClientServerIntegrationServer.fos", "In", "int32", "", "step", "0"},
                    {"UnitTestCheckClientPropertyWrites", "ClientServerIntegrationServer.fos", "In"},
                    {"UnitTestClientPing", "ClientServerIntegrationServer.fos", "Out", "int32", "", "value", "0"},
                    // One call per direction carrying every wire-representable argument shape, so the
                    // marshalling walks each type's own branch on both sides
                    {"UnitTestEveryArgToServer", "ClientServerIntegrationServer.fos", "In", "int8", "", "i8", "0", "int16", "", "i16", "0", "int32", "", "i32", "0", "int64", "", "i64", "0", "uint8", "", "u8", "0", "uint16", "", "u16", "0", "uint32", "", "u32", "0", "uint64", "", "u64", "0", "float32", "", "f32", "0", "float64", "", "f64", "0", "bool", "", "flag", "0", "string", "", "text", "0", "hstring", "", "hash", "0", "ident", "", "id", "0", "timespan", "", "span", "0", "ucolor", "", "color", "0", "mpos", "", "hex", "0", "ipos", "", "offset", "0", "int32 [ ]", "", "ints", "0", "string [ ]", "", "texts", "0", "hstring [ ]", "", "hashes", "0"},
                    {"UnitTestEveryArgToClient", "ClientServerIntegrationServer.fos", "Out", "int8", "", "i8", "0", "int16", "", "i16", "0", "int32", "", "i32", "0", "int64", "", "i64", "0", "uint8", "", "u8", "0", "uint16", "", "u16", "0", "uint32", "", "u32", "0", "uint64", "", "u64", "0", "float32", "", "f32", "0", "float64", "", "f64", "0", "bool", "", "flag", "0", "string", "", "text", "0", "hstring", "", "hash", "0", "ident", "", "id", "0", "timespan", "", "span", "0", "ucolor", "", "color", "0", "mpos", "", "hex", "0", "ipos", "", "offset", "0", "int32 [ ]", "", "ints", "0", "string [ ]", "", "texts", "0", "hstring [ ]", "", "hashes", "0"},
                }},
        })};

        auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientServerServerCompilerResources")};
        compiler_source->AddFile("Metadata.fometa-server", metadata_blob);

        FileSystem compiler_resources {};
        compiler_resources.AddCustomSource(std::move(compiler_source));

        BakerServerEngine proto_engine {compiler_resources};
        hstring critter_type {proto_engine.Hashes.to_hashed_string("Critter")};
        auto proto_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoCritter>(proto_engine, critter_type, "UnitTestSharedCritter")};

        // A location plus its map lets the logged-in critter enter the world, which is what drives the
        // client through the load-map / add-critter / property-sync protocol
        hstring location_type {proto_engine.Hashes.to_hashed_string("Location")};
        hstring map_type {proto_engine.Hashes.to_hashed_string("Map")};
        hstring item_type {proto_engine.Hashes.to_hashed_string("Item")};
        auto location_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoLocation>(proto_engine, location_type, "UnitTestSharedLocation")};
        auto item_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoItem>(proto_engine, item_type, "UnitTestSharedItem")};
        auto map_blob {MakeMapProtoBlob(proto_engine, map_type, "UnitTestSharedMap", msize {50, 50})};
        auto fomap_blob {MakeStaticServerMapBlob(proto_engine)};

#if FO_ANGELSCRIPT_SCRIPTING
        auto script_blob {MakeServerScriptBinary(compiler_resources)};
#endif

        auto runtime_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientServerServerRuntimeResources")};
        runtime_source->AddFile("Metadata.fometa-server", metadata_blob);
        runtime_source->AddFile("ClientServerIntegration.fopro-bin-server", proto_blob);
        runtime_source->AddFile("ClientServerIntegrationLocation.fopro-bin-server", location_blob);
        runtime_source->AddFile("ClientServerIntegrationItem.fopro-bin-server", item_blob);
        runtime_source->AddFile("UnitTestSharedMap.fopro-bin-server", map_blob);
        runtime_source->AddFile("UnitTestSharedMap.fomap-bin-server", fomap_blob);
#if FO_ANGELSCRIPT_SCRIPTING
        runtime_source->AddFile("ClientServerIntegration.fos-bin-server", script_blob);
#endif

        FileSystem resources {};
        resources.AddCustomSource(std::move(runtime_source));
        return resources;
    }

    inline auto MakeClientTestResources() -> FileSystem
    {
        auto metadata_blob {BakerTests::MakeMetadataBlob({
            {"Property",
                {
                    {"Player", "Server", "int32", "UnitTestLoginMark", "Mutable", "Persistent"},
                    {"Critter", "Common", "int32", "UnitTestClientMark", "Mutable", "PublicSync", "ModifiableByClient"},
                    // One client-writable property per entity kind, so each send-value handler has a path
                    {"Item", "Common", "int32", "UnitTestItemMark", "Mutable", "PublicSync", "ModifiableByClient"},
                    {"Item", "Common", "int32", "InventoryMark", "Mutable", "PublicSync", "Persistent"},
                    {"Player", "Common", "int32", "UnitTestPlayerMark", "Mutable", "PublicSync", "ModifiableByClient"},
                    {"Map", "Common", "int32", "UnitTestMapMark", "Mutable", "PublicSync", "ModifiableByAnyClient"},
                    {"Location", "Common", "int32", "UnitTestLocationMark", "Mutable", "PublicSync", "ModifiableByAnyClient"},
                }},
            {"RemoteCall",
                {
                    {"UnitTestLogin", "ClientServerIntegrationClient.fos", "Out"},
                    {"UnitTestWorldStep", "ClientServerIntegrationClient.fos", "Out", "int32", "", "step", "0"},
                    {"UnitTestCheckClientPropertyWrites", "ClientServerIntegrationClient.fos", "Out"},
                    {"UnitTestClientPing", "ClientServerIntegrationClient.fos", "In", "int32", "", "value", "0"},
                    {"UnitTestEveryArgToServer", "ClientServerIntegrationClient.fos", "Out", "int8", "", "i8", "0", "int16", "", "i16", "0", "int32", "", "i32", "0", "int64", "", "i64", "0", "uint8", "", "u8", "0", "uint16", "", "u16", "0", "uint32", "", "u32", "0", "uint64", "", "u64", "0", "float32", "", "f32", "0", "float64", "", "f64", "0", "bool", "", "flag", "0", "string", "", "text", "0", "hstring", "", "hash", "0", "ident", "", "id", "0", "timespan", "", "span", "0", "ucolor", "", "color", "0", "mpos", "", "hex", "0", "ipos", "", "offset", "0", "int32 [ ]", "", "ints", "0", "string [ ]", "", "texts", "0", "hstring [ ]", "", "hashes", "0"},
                    {"UnitTestEveryArgToClient", "ClientServerIntegrationClient.fos", "In", "int8", "", "i8", "0", "int16", "", "i16", "0", "int32", "", "i32", "0", "int64", "", "i64", "0", "uint8", "", "u8", "0", "uint16", "", "u16", "0", "uint32", "", "u32", "0", "uint64", "", "u64", "0", "float32", "", "f32", "0", "float64", "", "f64", "0", "bool", "", "flag", "0", "string", "", "text", "0", "hstring", "", "hash", "0", "ident", "", "id", "0", "timespan", "", "span", "0", "ucolor", "", "color", "0", "mpos", "", "hex", "0", "ipos", "", "offset", "0", "int32 [ ]", "", "ints", "0", "string [ ]", "", "texts", "0", "hstring [ ]", "", "hashes", "0"},
                }},
        })};

        auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientServerClientCompilerResources")};
        compiler_source->AddFile("Metadata.fometa-client", metadata_blob);

        FileSystem compiler_resources {};
        compiler_resources.AddCustomSource(std::move(compiler_source));

        BakerClientEngine proto_engine {compiler_resources};
        hstring critter_type {proto_engine.Hashes.to_hashed_string("Critter")};
        auto proto_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoCritter>(proto_engine, critter_type, "UnitTestSharedCritter")};

        hstring location_type {proto_engine.Hashes.to_hashed_string("Location")};
        hstring map_type {proto_engine.Hashes.to_hashed_string("Map")};
        hstring item_type {proto_engine.Hashes.to_hashed_string("Item")};
        auto location_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoLocation>(proto_engine, location_type, "UnitTestSharedLocation")};
        auto item_blob {BakerTests::MakeSingleProtoResourceBlob<ProtoItem>(proto_engine, item_type, "UnitTestSharedItem")};
        auto map_blob {MakeMapProtoBlob(proto_engine, map_type, "UnitTestSharedMap", msize {50, 50})};
        auto fomap_blob {MakeStaticClientMapBlob(proto_engine)};

#if FO_ANGELSCRIPT_SCRIPTING
        auto script_blob {MakeClientScriptBinary(compiler_resources)};
#endif

        auto runtime_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientServerClientRuntimeResources")};
        runtime_source->AddFile("Metadata.fometa-client", metadata_blob);
        runtime_source->AddFile("ClientServerIntegration.fopro-bin-client", proto_blob);
        runtime_source->AddFile("ClientServerIntegrationLocation.fopro-bin-client", location_blob);
        runtime_source->AddFile("ClientServerIntegrationItem.fopro-bin-client", item_blob);
        runtime_source->AddFile("UnitTestSharedMap.fopro-bin-client", map_blob);
        runtime_source->AddFile("UnitTestSharedMap.fomap-bin-client", fomap_blob);
        runtime_source->AddDefaultFont();
#if FO_ANGELSCRIPT_SCRIPTING
        runtime_source->AddFile("ClientServerIntegration.fos-bin-client", script_blob);
#endif

        for (string_view name : {"ImGui_Default", "2D_Default", "2D_NoDepth", "Primitive_Default", "Primitive_Light", "Primitive_Fog", "Flush_RenderTarget", "Flush_Primitive", "Flush_Map", "Flush_Light", "Flush_Fog", "3D_Skinned", "ModelShadow_Blur", "Particles_ColorMulAtlas", "Particles_ColorAddAtlas", "Particles_ColorSubAtlas", "Particles_DistortionAtlas", "Particles_DistortionAddAtlas"}) {
            runtime_source->AddFile(strex("Effects/{}.fofx", name).str(), "[Effect]\nPasses = 1\n");
            runtime_source->AddFile(strex("Effects/{}.fofx-1-info", name).str(), "[EffectInfo]\n");
        }

        FileSystem resources {};
        resources.AddCustomSource(std::move(runtime_source));
        return resources;
    }

    // The test may add hooks of its own next to the common ones
    inline auto MakeServerEngine(GlobalSettings& settings, function<void(ServerHooks& hooks)> set_test_hooks = {}) -> refcount_ptr<ServerEngine>
    {
        return safe_alloc::make_refcounted<ServerEngine>(&settings, MakeServerTestResources(), std::nullopt, [set_test_hooks = std::move(set_test_hooks)](ServerHooks& hooks) {
            hooks.SetInventoryItemVisibility("IntegrationTest", [](ptr<const Item> item) {
                auto mark {item->GetProperties()->GetRegistrar()->FindProperty("InventoryMark")};
                FO_VERIFY_AND_THROW(mark, "Inventory mark is missing");
                return item->GetProperties()->GetValue<int32_t>(mark) > 0;
            });

            if (set_test_hooks) {
                set_test_hooks(hooks);
            }
        });
    }

    inline auto MakeClientEngine(GlobalSettings& settings) -> refcount_ptr<ClientEngine>
    {
        return safe_alloc::make_refcounted<ClientEngine>(&settings, MakeClientTestResources(), &GetApp()->MainWindow);
    }

    inline auto WaitForServerStart(ptr<ServerEngine> server) -> string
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

    inline auto GetServerConnectionCount(ptr<ServerEngine> server) -> size_t
    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([server]() noexcept { safe_call([server] { server.get_no_const()->Unlock(); }); })};

        string health_info {server->GetHealthInfo()};
        constexpr string_view prefix {"Connections: "};
        auto pos {health_info.find(prefix)};
        REQUIRE(pos != string::npos);

        size_t begin {pos + prefix.length()};
        auto end {health_info.find('\n', begin)};
        auto value_sv {string_view {health_info}.substr(begin, end == string::npos ? string::npos : end - begin)};

        size_t value {0};
        const auto [ptr, ec] {std::from_chars(value_sv.data(), value_sv.data() + value_sv.size(), value)};
        REQUIRE(ec == std::errc {});
        REQUIRE(ptr == value_sv.data() + value_sv.size());

        return value;
    }

    inline auto WaitForServerConnectionCount(ptr<ServerEngine> server, size_t expected_connections) -> bool
    {
        for (int32_t i {0}; i < 2000; i++) {
            if (GetServerConnectionCount(server) == expected_connections) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }

    // Talks to the server's interthread listener by hand, so a test can write raw messages; the secure channel runs
    // underneath as on every connection. The listener callback shares the state, so it may outlive this object
    class RawChannelClient final
    {
    public:
        explicit RawChannelClient(uint16_t port) :
            _state {safe_alloc::make_shared<State>()}
        {
            vector<crypto::key_bytes> server_keys {ParseSecureChannelKey(BakerTests::TEST_CHANNEL_PUBLIC_KEY, "Test")};
            _channel.emplace(server_keys);

            _send = FindInterthreadListener(port).value()({.Receive = [state = _state](const_span<uint8_t> data) mutable {
                scoped_lock locker {state->Locker};

                if (data.empty()) {
                    state->Disconnected = true;
                }
                else {
                    state->Received.insert(state->Received.end(), data.begin(), data.end());
                }
            }});

            vector<uint8_t> offer {};
            _channel->TakeHandshakeOutput(offer);
            _send(offer);
        }

        [[nodiscard]] auto IsDisconnected() -> bool
        {
            scoped_lock locker {_state->Locker};

            return _state->Disconnected;
        }

        // Everything the server has sent so far, decrypted
        [[nodiscard]] auto GetPlaintext() -> vector<uint8_t>
        {
            vector<uint8_t> received {};

            {
                scoped_lock locker {_state->Locker};

                received = std::move(_state->Received);
                _state->Received.clear();
            }

            _channel->Receive(received, _plaintext);
            return _plaintext;
        }

        void Send(const_span<uint8_t> plaintext)
        {
            (void)GetPlaintext();
            REQUIRE(_channel->IsEstablished());

            vector<uint8_t> sealed {};
            _channel->Seal(plaintext, sealed);
            _send(sealed);
        }

        void Close() { _send({}); }

    private:
        struct State
        {
            mutex Locker {};
            vector<uint8_t> Received {};
            bool Disconnected {};
        };

        shared_ptr<State> _state;
        optional<SecureChannel> _channel {};
        vector<uint8_t> _plaintext {};
        InterthreadDataCallback _send {};
    };

    // The handshake a compatible client opens with, so the raw connection stays on the server as a not logged in session
    inline void SendCompatibleHandshake(RawChannelClient& client, ptr<ServerEngine> server)
    {
        auto handshake {NetOutBuffer(128)};
        handshake.StartMsg(NetMessage::Handshake);
        handshake.Write(server->Settings->Network.CompatibilityVersion);
        handshake.Write(server->GetMetadataVersion());
        handshake.Write<uint32_t>(FO_UPDATER_VERSION);
        handshake.Write<string_view>("Linux-x64");
        handshake.EndMsg();
        client.Send(handshake.GetData());
    }

    // Counts what the server has written so far; the stream is unpacked only when compression is off
    inline auto CountServerMessages(RawChannelClient& client, NetMessage message) -> size_t
    {
        vector<uint8_t> stream {client.GetPlaintext()};
        constexpr size_t header_size {sizeof(uint32_t) + sizeof(uint32_t) + sizeof(NetMessage)};
        size_t count {0};
        size_t offset {0};

        while (stream.size() - offset >= header_size) {
            uint32_t message_size {};
            NetMessage current {};
            memory::copy(&message_size, stream.data() + offset + sizeof(uint32_t), sizeof(message_size));
            memory::copy(&current, stream.data() + offset + sizeof(uint32_t) + sizeof(message_size), sizeof(current));

            if (message_size < header_size || message_size > stream.size() - offset) {
                break;
            }

            if (current == message) {
                count++;
            }

            offset += message_size;
        }

        return count;
    }

    inline auto WaitForServerMessageCount(RawChannelClient& client, NetMessage message, size_t expected_count) -> bool
    {
        for (int32_t i {0}; i < 2000; i++) {
            if (CountServerMessages(client, message) >= expected_count) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }

    inline auto WaitForConnected(ptr<ClientEngine> client, ptr<ServerEngine> server, size_t expected_connections = 1) -> bool
    {
        for (int32_t i {0}; i < 2000; i++) {
            client->MainLoop();

            if (client->IsConnected() && client->GetCurPlayer() && GetServerConnectionCount(server) == expected_connections) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }

    inline auto WaitForDisconnected(ptr<ClientEngine> client, ptr<ServerEngine> server) -> bool
    {
        for (int32_t i {0}; i < 2000; i++) {
            client->MainLoop();

            if (!client->IsConnecting() && !client->IsConnected() && !client->GetCurPlayer() && GetServerConnectionCount(server) == 0) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }

    // Services both sessions until the condition holds, so neither one starves while the test waits on the other
    template<typename Predicate>
    inline auto PumpClientsUntil(ptr<ClientEngine> first, ptr<ClientEngine> second, Predicate&& predicate) -> bool
    {
        // A pass count alone ends before a walk that takes seconds on a fast machine, a deadline alone starves a slow one
        nanotime deadline {nanotime::now() + std::chrono::seconds {20}};

        for (int32_t i {0}; i < 2000 || nanotime::now() < deadline; i++) {
            first->MainLoop();
            second->MainLoop();

            if (predicate()) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }

    // Replaces the login with a native one that puts every session on one map in sight of the others; a login while
    // the first critter has no player takes that critter back
    inline void SetSharedMapLoginHandler(ptr<ServerEngine> server)
    {
        // Only the single logic worker reaches a map outside the logging-in player's cover
        REQUIRE(server->Settings->Server.SingleThreadedLogic);
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([server]() noexcept { safe_call([server] { server.get_no_const()->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [server, map_id = ident_t {}, first_cr_id = ident_t {}, sessions = int32_t {}](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) mutable {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto logged {server->LoginPlayerToTempSession(player)};

                if (first_cr_id) {
                    auto first_cr {server->EntityMngr.GetCritter(first_cr_id)};

                    if (first_cr && !first_cr->HasPlayer()) {
                        server->SwitchPlayerCritter(logged, first_cr);
                        return;
                    }
                }

                auto cr {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), true)};
                // Keeps the sessions in sight of each other under a distance-based visibility hook
                cr->SetLookDistance(20);

                if (!map_id) {
                    auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                    map_id = loc->GetMapByIndex(0)->GetId();
                    first_cr_id = cr->GetId();
                }

                auto map {server->EntityMngr.GetMap(map_id)};
                mcoord_t offset {numeric_cast<mcoord_t>(10 + sessions * 2)};
                server->MapMngr.TransferToMap(cr, map, mpos {offset, offset}, mdir {}, std::nullopt);
                server->SwitchPlayerCritter(logged, cr);
                sessions++;
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    // Connects a session and logs it in through the login call while the other session keeps being serviced
    inline auto LogInSharedMapSession(ptr<ClientEngine> client, ptr<ClientEngine> other, ptr<ServerEngine> server, size_t expected_connections) -> bool
    {
        client->Connect();

        if (!WaitForConnected(client, server, expected_connections)) {
            return false;
        }

        client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestLogin"), client->GetCurPlayer(), {}, RemoteCallAudience::Owner);

        return PumpClientsUntil(client, other, [&client]() { return static_cast<bool>(client->GetChosen()); });
    }

    // A client's current view of a map critter, looked up anew because a frame may rebuild the view
    inline auto FindMapCritter(ptr<ClientEngine> client, ident_t cr_id) -> nptr<CritterHexView>
    {
        auto map {client->GetCurMap()};

        if (!map) {
            return nullptr;
        }

        return map->GetCritter(cr_id);
    }

    inline auto WaitForUpdaterResult(Updater& updater) -> bool
    {
        for (int32_t i {0}; i < 2000; i++) {
            if (updater.Process()) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }
}

FO_END_NAMESPACE
