// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "MetadataBaker.h"
#include "Test_ServerNetworkHelpers.h"

#include <future>

FO_BEGIN_NAMESPACE

using namespace ServerEngineTests;
using namespace ServerNetworkTests;

namespace
{
    // The rules for scripts are the same without a network, so most tests run on a single server and on a node
    constexpr string_view SINGLE_SERVER {};
    constexpr array<string_view, 2> SERVER_KINDS {SINGLE_SERVER, "Alpha"};

    // Every handler writes its line, then the entity in question does what its habit says
    constexpr string_view EVENT_SCRIPT {R"script(
///@ Setting Server string Ownership.ModuleSteps
///@ Setting Server string Ownership.InitSteps
///@ Setting Server string Ownership.StartSteps
///@ Setting Server string Ownership.StartAnswer
///@ Setting Server string Ownership.LastWords
///@ Property Location Server string Habit Mutable Persistent
///@ Property Critter Server string Habit Mutable Persistent

namespace Ownership
{

void Journal(string text)
{
    Game.Log("Journal of '" + Settings.Server.NodeName + "': " + text);
}

[[ModuleInit]]
void SubscribeToEvents()
{
    Game.OnInit.Subscribe(OnInit, EventPriority::High);
    Game.OnGenerateWorld.Subscribe(OnGenerateWorld);
    Game.OnStart.Subscribe(OnStart);
    Game.OnFinish.Subscribe(OnFinish);
    Game.OnRoleClaim.Subscribe(OnRoleClaim);
    Game.OnRoleRelease.Subscribe(OnRoleRelease);
    Game.OnLocationStartupLoad.Subscribe(OnLocationStartupLoad);
    Game.OnLocationStartupLoad.Subscribe(OnLocationStartupLoadWithoutResult);
    Game.OnLocationInit.Subscribe(OnLocationInit);
    Game.OnLocationLoad.Subscribe(OnLocationLoad);
    Game.OnLocationUnload.Subscribe(OnLocationUnload);
    Game.OnLocationFinish.Subscribe(OnLocationFinish);
    Game.OnMapInit.Subscribe(OnMapInit);
    Game.OnMapFinish.Subscribe(OnMapFinish);
    Game.OnCritterPreLoad.Subscribe(OnCritterPreLoad);
    Game.OnCritterInit.Subscribe(OnCritterInit);
    Game.OnCritterLoad.Subscribe(OnCritterLoad);
    Game.OnCritterUnload.Subscribe(OnCritterUnload);
    Game.OnCritterFinish.Subscribe(OnCritterFinish);
    Game.OnItemInit.Subscribe(OnItemInit);
    Game.OnItemFinish.Subscribe(OnItemFinish);
    Game.OnLocationLoad.Subscribe(LookAroundInLocation);
    Game.OnLocationUnload.Subscribe(LookAroundInLocation);
    Game.OnCritterPreLoad.Subscribe(LookAroundAsCritter);
    Game.OnCritterUnload.Subscribe(LookAroundAsCritter);

    DoStartSteps(Settings.Ownership.ModuleSteps);
}

[[Event]]
EventResult OnInit()
{
    Journal("OnInit");
    DoStartSteps(Settings.Ownership.InitSteps);
    return EventResult::ContinueChain;
}

void DoStartSteps(string text)
{
    array<string> steps = text.split(", ", true);

    for (int i = 0; i < steps.length(); i++) {
        DoStartStep(steps[i]);
    }
}

// Without another meaning a step is the name of a role to claim, or with a minus of a role to give back
void DoStartStep(string step)
{
    if (step == "look") {
        Journal("Day " + UseValue("read"));
    }
    else if (step == "load-critter") {
        Journal("LoadCritter " + LoadCritter(Game.DbGetAllRecordIds("Critters".hstr())[0]));
    }
    else if (step == "load-location") {
        Journal("LoadLocation " + LoadLocation(Game.DbGetAllRecordIds("Locations".hstr())[0]));
    }
    else if (step == "unload-location") {
        Journal("UnloadLocation " + TryUnloadLocation(Game.GetLocation("Harbor".hstr())));
    }
    else if (step == "make-location") {
        MakeHarbor();
    }
    else if (step == "load-location-later") {
        Journal("LoadLocationAsync " + LoadLocationAsync(Game.DbGetAllRecordIds("Locations".hstr())[0]));
    }
    else if (step == "ask-through-clerk") {
        Journal("AskThroughClerk " + AskThroughClerk(Game.DbGetAllRecordIds("Critters".hstr())[0]));
    }
    else if (step.startsWith("-")) {
        string role = step.substr(1);
        Journal("ReleaseRole " + role + " " + ReleaseRole(role));
    }
    else {
        Journal("ClaimRole " + step + " " + ClaimRole(step));
    }
}

[[Event]]
void OnGenerateWorld()
{
    Journal("OnGenerateWorld");
}

[[Event]]
void OnStart()
{
    Journal("OnStart");
    DoStartSteps(Settings.Ownership.StartSteps);
}

[[Event]]
void OnFinish()
{
    Journal("OnFinish");

    if (Settings.Ownership.LastWords == "asks") {
        array<ident> critters = Game.DbGetAllRecordIds("Critters".hstr());
        Journal("LoadCritterAsync " + LoadCritterAsync(critters[0]));
        Journal("LoadLocationAsync " + LoadLocationAsync(critters[0]));
        Journal("ClaimRoleAsync " + ClaimRoleAsync("Market"));
        Journal("LoadCritter " + LoadCritter(critters[0]));
        Journal("ClaimRole " + ClaimRole("Market"));
    }
}

// These events have no result, so a fault in a handler is the last thing that it does
void MayFail(string habit)
{
    if (habit == "fails in every event") {
        throw("This handler never works");
    }
}

[[Event]]
void OnRoleClaim(string role)
{
    Journal("OnRoleClaim " + role + " held " + Game.HasRole(role));
    MayFail(role);

    if (role == "Curious") {
        Journal("ClaimRole " + ClaimRole(role));
        Journal("ReleaseRole " + ReleaseRole(role));
    }
    else if (role == "Mayor") {
        DoStartStep("Market");
    }
}

[[Event]]
void OnRoleRelease(string role)
{
    Journal("OnRoleRelease " + role + " held " + Game.HasRole(role));
    MayFail(role);

    if (role == "Curious") {
        Journal("ClaimRole " + ClaimRole(role));
        Journal("ReleaseRole " + ReleaseRole(role));
    }
}

[[Event]]
EventResult OnLocationStartupLoad(ident locId, hstring locPid, bool& load)
{
    Journal("OnLocationStartupLoad " + locId + " " + locPid + " " + load);

    if (Settings.Ownership.StartAnswer == "leave") {
        load = false;
    }
    else if (Settings.Ownership.StartAnswer == "stop") {
        return EventResult::StopChain;
    }
    else if (Settings.Ownership.StartAnswer == "fail") {
        throw("Nobody knows where this location belongs", locId);
    }
    else if (Settings.Ownership.StartAnswer.startsWith("load")) {
        Journal("LoadLocation " + LoadLocation(locId));
        load = HasMoreWork(Game.GetLocation(locId));
    }

    return EventResult::ContinueChain;
}

// Whether the start has something left to do for a location that its handler has loaded
bool HasMoreWork(Location? loc)
{
    if (loc == null) {
        return false;
    }
    if (Settings.Ownership.StartAnswer == "load and change") {
        loc.Habit = "Has a new pier";
        Game.UnloadLocation(loc);
        return true;
    }
    if (Settings.Ownership.StartAnswer == "load and destroy") {
        Game.DestroyEntity(loc);
        return true;
    }

    return false;
}

[[Event]]
void OnLocationStartupLoadWithoutResult(ident locId, hstring locPid, bool& load)
{
    if (Settings.Ownership.StartAnswer == "fail without a result") {
        throw("Nobody knows where this location belongs", locId);
    }
}

[[Event]]
void OnLocationInit(Location loc, bool firstTime)
{
    Journal("OnLocationInit " + loc.Id + " " + firstTime);

    if (firstTime) {
        return;
    }
    if (loc.Habit == "is destroyed in its init") {
        Game.DestroyEntity(loc);
    }
    else if (loc.Habit == "is unloaded in its init") {
        Game.UnloadLocation(loc);
    }
    else if (loc.Habit == "lets a guest in") {
        Game.CreateCritter("UnitTestRat".hstr(), true).TransferToMap(loc.GetMapByIndex(0), mpos(20, 20));
    }
    else if (loc.Habit == "calls its keeper") {
        DoStartStep("load-critter");
    }
    else {
        MayFail(loc.Habit);
    }
}

[[Event]]
void OnLocationLoad(Location loc)
{
    Journal("OnLocationLoad " + loc.Id);
    MayFail(loc.Habit);

    if (loc.Habit == "is destroyed after its load") {
        Game.DestroyEntity(loc);
    }
    else if (loc.Habit == "is unloaded after its load") {
        Game.UnloadLocation(loc);
    }
}

[[Event]]
void OnLocationUnload(Location loc)
{
    Journal("OnLocationUnload " + loc.Id);
    MayFail(loc.Habit);

    if (loc.Habit == "asks for itself") {
        Journal("LoadLocation " + LoadLocation(loc.Id));
    }
    else if (loc.Habit == "asks to go") {
        Journal("UnloadLocation " + TryUnloadLocation(loc));
    }
    else if (loc.Habit == "is destroyed on its way out") {
        Game.DestroyEntity(loc);
        Journal("Destroyed " + loc.IsDestroyed);
    }
    else if (loc.Habit == "lets somebody in") {
        LetSomebodyIn(loc);
    }
    else if (loc.Habit == "keeps its critters here") {
        array<Critter> critters = loc.GetMapByIndex(0).GetCritters(CritterFindType::Any);

        for (int i = 0; i < critters.length(); i++) {
            critters[i].TransferOffMap();
        }
    }
    else if (loc.Habit == "dismisses its critters") {
        array<Critter> critters = loc.GetMapByIndex(0).GetCritters(CritterFindType::Any);

        for (int i = 0; i < critters.length(); i++) {
            Game.DestroyEntity(critters[i]);
        }
    }
    else if (loc.Habit == "leaves a note") {
        loc.Habit = "Location was here";
    }
}

[[Event]]
void OnLocationFinish(Location loc)
{
    Journal("OnLocationFinish " + loc.Id);

    if (loc.Habit == "asks to go") {
        Journal("UnloadLocation " + TryUnloadLocation(loc));
    }
}

// Every way into a location
void LetSomebodyIn(Location loc)
{
    Map map = loc.GetMapByIndex(0);
    Critter guest = Game.CreateCritter("UnitTestRat".hstr(), true);

    try {
        guest.TransferToMap(map, mpos(20, 20));
    }
    catch {
        Journal("Guest: " + GetExceptionInfo().split("\n")[0]);
    }

    try {
        map.AddCritter("UnitTestRat".hstr(), mpos(20, 20), mdir(0));
    }
    catch {
        Journal("Critter: " + GetExceptionInfo().split("\n")[0]);
    }

    try {
        map.AddItem(mpos(20, 20), "TestItem".hstr());
    }
    catch {
        Journal("Item: " + GetExceptionInfo().split("\n")[0]);
    }

    try {
        loc.AddMap("UnitTestMap".hstr());
    }
    catch {
        Journal("Map: " + GetExceptionInfo().split("\n")[0]);
    }
}

[[Event]]
void OnMapInit(Map map, bool firstTime)
{
    Journal("OnMapInit " + map.Id + " " + firstTime);
}

[[Event]]
void OnMapFinish(Map map)
{
    Journal("OnMapFinish " + map.Id);
}

[[Event]]
EventResult OnCritterPreLoad(Critter cr)
{
    Journal("OnCritterPreLoad " + cr.Id);

    if (cr.Habit == "is refused") {
        return EventResult::StopChain;
    }
    else if (cr.Habit == "makes the handler fail") {
        throw("This critter can't be prepared", cr.Id);
    }
    else if (cr.Habit == "is destroyed before it is in") {
        Game.DestroyEntity(cr);
    }
    else if (cr.Habit == "is unloaded before it is in") {
        Game.UnloadCritter(cr);
    }
    else if (cr.Habit == "sends its location away") {
        Journal("UnloadLocation " + TryUnloadLocation(Game.GetLocation("Harbor".hstr())));
    }
    else if (cr.Habit == "shows its papers") {
        Journal("Of a player " + cr.ControlledByPlayer);
    }

    return EventResult::ContinueChain;
}

[[Event]]
void OnCritterInit(Critter cr, bool firstTime)
{
    Journal("OnCritterInit " + cr.Id + " " + firstTime);

    if (firstTime) {
        return;
    }
    if (cr.Habit == "is destroyed in its init") {
        Game.DestroyEntity(cr);
    }
    else if (cr.Habit == "is unloaded in its init") {
        Game.UnloadCritter(cr);
    }
    else {
        MayFail(cr.Habit);
    }
}

[[Event]]
void OnCritterLoad(Critter cr)
{
    Journal("OnCritterLoad " + cr.Id);
    MayFail(cr.Habit);

    if (cr.Habit == "is destroyed after its load") {
        Game.DestroyEntity(cr);
    }
    else if (cr.Habit == "is unloaded after its load") {
        Game.UnloadCritter(cr);
    }
}

[[Event]]
void OnCritterUnload(Critter cr)
{
    Journal("OnCritterUnload " + cr.Id);
    MayFail(cr.Habit);

    if (cr.Habit == "asks for itself") {
        Journal("LoadCritter " + LoadCritter(cr.Id));
        Journal("LoadCritterOrThrow " + LoadCritterOrThrow(cr.Id));
    }
    else if (cr.Habit == "jumps off") {
        try {
            cr.TransferOffMap();
        }
        catch {
            Journal("Jump: " + GetExceptionInfo().split("\n")[0]);
        }
    }
    else if (cr.Habit == "leaves a note") {
        cr.Habit = "Critter was here";
    }
}

[[Event]]
void OnCritterFinish(Critter cr)
{
    Journal("OnCritterFinish " + cr.Id);

    if (cr.Habit == "sends its location away") {
        Journal("UnloadLocation " + TryUnloadLocation(cr.GetMap().GetLocation()));
    }
}

// These handlers cover other entities than the one that they are called for
[[Event]] [[Async]]
void LookAroundInLocation(Location loc)
{
    if (loc.Habit == "looks around") {
        LookAround();
    }
}

[[Event]] [[Async]]
void LookAroundAsCritter(Critter cr)
{
    if (cr.Habit == "looks around") {
        LookAround();
    }
}

[[Async]]
void LookAround()
{
    array<Critter> critters = Game.GetCritters(CritterFindType::Any);

    for (int i = 0; i < critters.length(); i++) {
        Game.Sync(critters[i]);
        Journal("Sees " + critters[i].Id);
    }
}

[[Event]]
void OnItemInit(Item item, bool firstTime)
{
    Journal("OnItemInit " + item.Id + " " + firstTime);
}

[[Event]]
void OnItemFinish(Item item)
{
    Journal("OnItemFinish " + item.Id);
}

}
)script"};

    // What the tests let the scripts do; every answer is a text, so a wrong one can be read
    constexpr string_view REQUEST_SCRIPT {R"script(
namespace Ownership
{

ident MakeCritter()
{
    Critter cr = Game.CreateCritter("UnitTestRat".hstr(), false);
    cr.MakePersistent(true);
    return cr.Id;
}

// In the database only
ident StoreCritter(string habit)
{
    Critter cr = Game.CreateCritter("UnitTestRat".hstr(), false);
    cr.MakePersistent(true);
    cr.Habit = habit;
    Game.UnloadCritter(cr);
    return cr.Id;
}

ident MakeHarbor()
{
    array<hstring> mapPids = {"UnitTestMap".hstr()};
    Location loc = Game.CreateLocation("Harbor".hstr(), mapPids);
    loc.MakePersistent(true);
    return loc.Id;
}

// The loaded entity under the cover of this job
[[Async]]
Location CoverLocation(ident locId)
{
    Location? loc = Game.GetLocation(locId);

    if (loc == null) {
        throw("Location is not in memory", locId);
    }

    Game.Sync(loc);
    return loc;
}

[[Async]]
Critter CoverCritter(ident crId)
{
    Critter? cr = Game.GetCritter(crId);

    if (cr == null) {
        throw("Critter is not in memory", crId);
    }

    Game.Sync(cr);
    return cr;
}

[[Async]]
ident AddSailor(ident locId)
{
    return CoverLocation(locId).GetMapByIndex(0).AddCritter("UnitTestRat".hstr(), mpos(10, 10), mdir(0)).Id;
}

// The critter of a player who is offline
[[Async]]
ident AddGuest(ident locId)
{
    Map map = CoverLocation(locId).GetMapByIndex(0);
    Critter guest = Game.CreateCritter("UnitTestRat".hstr(), true);
    guest.TransferToMap(map, mpos(15, 15));
    return guest.Id;
}

// A critter enters a map and leaves it only under the cover of both
[[Async]]
Critter CoverCritterAndLocation(ident crId, ident locId)
{
    Location? loc = Game.GetLocation(locId);
    Critter? cr = Game.GetCritter(crId);

    if (loc == null || cr == null) {
        throw("Critter or location is not in memory", crId, locId);
    }

    Game.Sync(loc, cr);
    return cr;
}

[[Async]]
string TakeIn(ident crId, ident locId)
{
    Critter cr = CoverCritterAndLocation(crId, locId);
    cr.TransferToMap(Game.GetLocation(locId).GetMapByIndex(0), mpos(15, 15));
    return "Done";
}

[[Async]]
string TakeOut(ident crId, ident locId)
{
    CoverCritterAndLocation(crId, locId).TransferOffMap();
    return "Done";
}

ident MakeTemporaryHarbor()
{
    return Game.CreateLocation("Harbor".hstr()).Id;
}

[[Async]]
ident AddCrate(ident locId)
{
    return CoverLocation(locId).GetMapByIndex(0).AddItem(mpos(12, 12), "TestItem".hstr()).Id;
}

[[Async]]
ident GiveRope(ident crId)
{
    return CoverCritter(crId).AddItem("TestItem".hstr()).Id;
}

[[Async]]
ident FindMap(ident locId)
{
    return CoverLocation(locId).GetMapByIndex(0).Id;
}

[[Async]]
string SetLocationHabit(ident locId, string habit)
{
    CoverLocation(locId).Habit = habit;
    return "Done";
}

[[Async]]
string SetLocationInitScript(ident locId, string funcName)
{
    CoverLocation(locId).InitScript = funcName.hstr();
    return "Done";
}

[[Async]]
string SetCritterHabit(ident crId, string habit)
{
    CoverCritter(crId).Habit = habit;
    return "Done";
}

[[Async]]
string SetCritterInitScript(ident crId, string funcName)
{
    CoverCritter(crId).InitScript = funcName.hstr();
    return "Done";
}

// Whoever waits for an entity gets it with its cover
string DescribeCritter(Critter cr)
{
    return cr.Id + " is in" + (Game.IsEntityLocked(cr) ? "" : " without its cover");
}

string DescribeLocation(Location loc)
{
    return loc.Id + " is in" + (Game.IsEntityLocked(loc) ? "" : " without its cover");
}

string LoadCritter(ident crId)
{
    OwnershipResult result = OwnershipResult::None;

    try {
        Critter? cr = Game.LoadCritter(crId, false, result);
        return Game.EnumToString(result) + (cr != null ? ", " + DescribeCritter(cr) : "");
    }
    catch {
        return GetExceptionInfo();
    }
}

string LoadCritterOfPlayer(ident crId)
{
    OwnershipResult result = OwnershipResult::None;
    Critter? cr = Game.LoadCritter(crId, true, result);
    return Game.EnumToString(result) + (cr != null ? ", " + DescribeCritter(cr) : "");
}

string LoadLocation(ident locId)
{
    OwnershipResult result = OwnershipResult::None;

    try {
        Location? loc = Game.LoadLocation(locId, result);
        return Game.EnumToString(result) + (loc != null ? ", " + DescribeLocation(loc) : "");
    }
    catch {
        return GetExceptionInfo();
    }
}

// The forms that throw their reason
string LoadCritterOrThrow(ident crId)
{
    try {
        return DescribeCritter(Game.LoadCritter(crId, false));
    }
    catch {
        return GetExceptionInfo();
    }
}

[[Async]]
string LoadCritterOntoMap(ident crId, ident locId)
{
    Map map = CoverLocation(locId).GetMapByIndex(0);

    try {
        return DescribeCritter(Game.LoadCritter(crId, false, map));
    }
    catch {
        return GetExceptionInfo();
    }
}

// What the caller has covered before is his after the load as well
[[Async]]
string LoadBesideHarbor(ident harborId, ident crId, ident locId)
{
    Location harbor = CoverLocation(harborId);
    string answers = LoadCritter(crId) + "; " + LoadLocation(locId);
    return answers + "; " + DescribeLocation(harbor);
}

string DestroyUnloadedCritter(ident crId)
{
    try {
        Game.DestroyUnloadedCritter(crId);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Done";
}

string ClaimRole(string role)
{
    try {
        return Game.EnumToString(Game.ClaimRole(role));
    }
    catch {
        return GetExceptionInfo();
    }
}

string ReleaseRole(string role)
{
    try {
        Game.ReleaseRole(role);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Done";
}

// Goes on until this job itself has given the role back that often. The other jobs that do the same are in its way
string TakeAndGiveBack(string role, int times)
{
    int releases = 0;

    for (int i = 0; i < times * 1000 && releases < times; i++) {
        ClaimRole(role);
        releases += ReleaseRole(role) == "Done" ? 1 : 0;
    }

    return "Done " + releases + " times";
}

string HasRole(string role)
{
    try {
        return Game.HasRole(role) ? "Held" : "Not held";
    }
    catch {
        return GetExceptionInfo();
    }
}

string GetRoleOwner(string role)
{
    try {
        return "Owner '" + Game.GetRoleOwner(role) + "'";
    }
    catch {
        return GetExceptionInfo();
    }
}

string GetPartOwner(ident id)
{
    try {
        return "Owner '" + Game.GetPartOwner(id) + "'";
    }
    catch {
        return GetExceptionInfo();
    }
}

// The forms that call back. The first answer tells only that the request is accepted
string LoadCritterAsync(ident crId)
{
    try {
        Game.LoadCritterAsync(crId, false, OnCritterReply);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Accepted";
}

string LoadCritterOfPlayerAsync(ident crId)
{
    Game.LoadCritterAsync(crId, true, OnCritterReply);
    return "Accepted";
}

string LoadLocationAsync(ident locId)
{
    try {
        Game.LoadLocationAsync(locId, OnLocationReply);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Accepted";
}

string ClaimRoleAsync(string role)
{
    try {
        Game.ClaimRoleAsync(role, OnRoleReply);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Accepted";
}

// The callback finds the entity by its id, and it has to cover it itself
void OnCritterReply(ident crId, OwnershipResult result)
{
    Critter? cr = Game.GetCritter(crId);
    bool covered = cr != null && Game.IsEntityLocked(cr);
    Journal("Critter " + crId + " " + Game.EnumToString(result) + (covered ? " with its cover" : ""));
}

void OnLocationReply(ident locId, OwnershipResult result)
{
    Location? loc = Game.GetLocation(locId);
    bool covered = loc != null && Game.IsEntityLocked(loc);
    Journal("Location " + locId + " " + Game.EnumToString(result) + (covered ? " with its cover" : ""));
}

void OnRoleReply(string role, OwnershipResult result)
{
    Journal("Role " + role + " " + Game.EnumToString(result));
}

// Asks for every stored critter and location and for some roles at once
string AskForEverything(int roles)
{
    array<ident> critters = Game.DbGetAllRecordIds("Critters".hstr());
    array<ident> locations = Game.DbGetAllRecordIds("Locations".hstr());

    for (int i = 0; i < critters.length(); i++) {
        Game.LoadCritterAsync(critters[i], false, OnCritterReply);
    }
    for (int i = 0; i < locations.length(); i++) {
        Game.LoadLocationAsync(locations[i], OnLocationReply);
    }
    for (int i = 0; i < roles; i++) {
        Game.ClaimRoleAsync("Role" + i, OnRoleReply);
    }

    return "Accepted";
}

// Every reply asks for the next thing
string AskInTurn(ident crId)
{
    Game.LoadCritterAsync(crId, false, AskForLocationNext);
    return "Accepted";
}

void AskForLocationNext(ident crId, OwnershipResult result)
{
    OnCritterReply(crId, result);
    Game.LoadLocationAsync(Game.DbGetAllRecordIds("Locations".hstr())[0], AskForRoleNext);
}

void AskForRoleNext(ident locId, OwnershipResult result)
{
    OnLocationReply(locId, result);
    Game.ClaimRoleAsync("Market", OnRoleReply);
}

class Clerk
{
    Clerk(string name)
    {
        this.name = name;
    }

    ~Clerk()
    {
        Journal(name + " goes home");
    }

    void TakeCritter(ident crId, OwnershipResult result)
    {
        Journal(name + " gets " + crId + " " + Game.EnumToString(result));
    }

    void TakeRole(string role, OwnershipResult result)
    {
        Journal(name + " gets " + role + " " + Game.EnumToString(result));
    }

    [[Async]]
    void TakeCritterTomorrow(ident crId, OwnershipResult result)
    {
        Journal(name + " waits with " + crId);
        Yield(24 * 60 * 60 * 1000);
        Journal(name + " goes on with " + crId);
    }

    string name;
}

// Only the callback keeps the clerk alive
string AskThroughClerk(ident crId)
{
    Clerk clerk = Clerk("Clerk");
    Game.LoadCritterAsync(crId, false, callback_void_ident_OwnershipResult(clerk.TakeCritter));
    return "Accepted";
}

string AskThroughSlowClerk(ident crId)
{
    Clerk clerk = Clerk("Clerk");
    Game.LoadCritterAsync(crId, false, callback_void_ident_OwnershipResult(clerk.TakeCritterTomorrow));
    return "Accepted";
}

string CollectGarbage()
{
    RunScriptGC();
    return "Done";
}

string AskForRoleThroughClerk(string role)
{
    Clerk clerk = Clerk("Clerk");
    Game.ClaimRoleAsync(role, callback_void_string_OwnershipResult(clerk.TakeRole));
    return "Accepted";
}

string AskAndFailInReply(ident crId)
{
    Game.LoadCritterAsync(crId, false, FailInReply);
    return "Accepted";
}

void FailInReply(ident crId, OwnershipResult result)
{
    OnCritterReply(crId, result);
    throw("This reply is not welcome", crId);
}

string AskAndWorkInReply(ident crId)
{
    Game.LoadCritterAsync(crId, false, WorkInReply);
    return "Accepted";
}

void WorkInReply(ident crId, OwnershipResult result)
{
    Journal("ClaimRole " + ClaimRole("Market"));
    OnCritterReply(crId, result);
    Journal("LoadCritterAsync " + LoadCritterAsync(crId));
}

string AskAndWaitInReply(ident crId)
{
    Game.LoadCritterAsync(crId, false, WaitInReply);
    return "Accepted";
}

[[Async]]
void WaitInReply(ident crId, OwnershipResult result)
{
    Yield(1);
    OnCritterReply(crId, result);
}

string AskWithoutCallback(ident crId)
{
    Game.LoadCritterAsync(crId, false, null);
    return "Accepted";
}

[[Async]]
string UnloadCritter(ident crId)
{
    return TryUnloadCritter(CoverCritter(crId));
}

[[Async]]
string UnloadCritterOnMap(ident crId, ident locId)
{
    return TryUnloadCritter(CoverCritterAndLocation(crId, locId));
}

string UnloadCritterWithoutCover(ident crId)
{
    return TryUnloadCritter(Game.GetCritter(crId));
}

string TryUnloadCritter(Critter? cr)
{
    if (cr == null) {
        return "Critter is not in memory";
    }

    try {
        Game.UnloadCritter(cr);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Done";
}

[[Async]]
string UnloadLocation(ident locId)
{
    return TryUnloadLocation(CoverLocation(locId));
}

string UnloadLocationWithoutCover(ident locId)
{
    return TryUnloadLocation(Game.GetLocation(locId));
}

string TryUnloadLocation(Location? loc)
{
    if (loc == null) {
        return "Location is not in memory";
    }

    try {
        Game.UnloadLocation(loc);
    }
    catch {
        return GetExceptionInfo();
    }

    return "Done";
}

[[Async]]
string DestroyLocation(ident locId)
{
    Game.DestroyEntity(CoverLocation(locId));
    return "Done";
}

[[Async]]
string DestroyCritter(ident crId, ident locId)
{
    Game.DestroyEntity(CoverCritterAndLocation(crId, locId));
    return "Done";
}

[[Async]]
string IsCritterOfPlayer(ident crId)
{
    return "" + CoverCritter(crId).ControlledByPlayer;
}

[[Async]]
string ReadCritterHabit(ident crId)
{
    return CoverCritter(crId).Habit;
}

[[Async]]
string ReadHabits(ident locId)
{
    Location loc = CoverLocation(locId);
    string text = loc.Habit;
    array<Critter> critters = loc.GetMapByIndex(0).GetCritters(CritterFindType::Any);

    for (int i = 0; i < critters.length(); i++) {
        text += ", " + critters[i].Habit;
    }

    return text;
}

}
)script"};

    // What belongs to a server or to a role, and what belongs to the server network
    constexpr string_view VALUE_SCRIPT {R"script(
///@ Property Game Server int32 DayNumber Mutable Persistent Scope = World
///@ Property Game Server int32 VisitCount Mutable Persistent Scope = Node
///@ Entity Server TradeRoute
///@ EntityHolder Server Game TradeRoute TradeRoute Persistent Scope = World

namespace Ownership
{

// Every way touches the value once, so the answer is about this way only. A lock of Game ends with the job
string UseValue(string way)
{
    try {
        if (way == "read") {
            return "" + Game.DayNumber;
        }
        else if (way == "write") {
            Game.DayNumber = 1;
            return "Done";
        }
        else if (way == "read by name") {
            return "" + Game.GetAsInt(GameProperty::DayNumber);
        }
        else if (way == "write by name") {
            Game.SetAsInt(GameProperty::DayNumber, 2);
            return "Done";
        }
        else if (way == "look for routes") {
            return "" + Game.HasTradeRoutes();
        }
        else if (way == "take routes") {
            Game.Lock();
            return "" + Game.GetTradeRoutes().length();
        }
        else if (way == "count routes") {
            return "" + Game.TradeRouteIds.length();
        }
        else if (way == "add a route") {
            Game.Lock();
            Game.AddTradeRoute();
            return "Done";
        }
    }
    catch {
        return GetExceptionInfo();
    }

    return "Unknown way";
}

string CountVisit()
{
    Game.VisitCount = Game.VisitCount + 1;
    return "" + Game.VisitCount;
}

// Every method that changes a record, with both kinds of ids
string WriteRecord(string collectionName, int method, ident id, string key)
{
    hstring collection = collectionName.hstr();
    dict<string, string> fields = {{"Note", "A script was here"}};

    try {
        switch (method) {
        case 0:
            Game.DbTryInsertRecord(collection, id, fields);
            break;
        case 1:
            Game.DbTryInsertRecord(collection, key, fields);
            break;
        case 2:
            Game.DbCompareExchangeRecordString(collection, id, "Note", "", "A script was here");
            break;
        case 3:
            Game.DbCompareExchangeRecordString(collection, key, "Note", "", "A script was here");
            break;
        case 4:
            Game.DbInsertRecord(collection, id, fields);
            break;
        case 5:
            Game.DbInsertRecord(collection, key, fields);
            break;
        case 6:
            Game.DbUpdateRecordString(collection, id, "Note", "A script was here");
            break;
        case 7:
            Game.DbUpdateRecordString(collection, key, "Note", "A script was here");
            break;
        case 8:
            Game.DbUpdateRecordInt64(collection, id, "Note", 1);
            break;
        case 9:
            Game.DbUpdateRecordInt64(collection, key, "Note", 1);
            break;
        case 10:
            Game.DbUpdateRecordFloat64(collection, id, "Note", 1.5);
            break;
        case 11:
            Game.DbUpdateRecordFloat64(collection, key, "Note", 1.5);
            break;
        case 12:
            Game.DbUpdateRecordBool(collection, id, "Note", true);
            break;
        case 13:
            Game.DbUpdateRecordBool(collection, key, "Note", true);
            break;
        case 14:
            Game.DbRemoveRecord(collection, id);
            break;
        case 15:
            Game.DbRemoveRecord(collection, key);
            break;
        default:
            return "Unknown method";
        }
    }
    catch {
        return GetExceptionInfo();
    }

    return "Done";
}

string ReadRecords(string collectionName)
{
    hstring collection = collectionName.hstr();
    string text = "";

    try {
        if (collectionName == "NetworkParts") {
            array<ident> ids = Game.DbGetAllRecordIds(collection);

            for (int i = 0; i < ids.length(); i++) {
                text += ids[i] + " " + Game.DbHasRecord(collection, ids[i]) + DescribeRecord(Game.DbGetRecord(collection, ids[i]));
            }
        }
        else {
            array<string> keys = Game.DbGetAllRecordKeys(collection);

            for (int i = 0; i < keys.length(); i++) {
                text += keys[i] + " " + Game.DbHasRecord(collection, keys[i]) + DescribeRecord(Game.DbGetRecord(collection, keys[i]));
            }
        }
    }
    catch {
        return GetExceptionInfo();
    }

    return text;
}

string DescribeRecord(dict<string, string> record)
{
    string text = "";

    for (int i = 0; i < record.length(); i++) {
        text += ", " + record.getKey(i) + " = " + record.getValue(i);
    }

    return text + "; ";
}

}
)script"};

    void WaitForShutdown(ptr<const ServerEngine> engine)
    {
        FO_VERIFY_AND_CONTINUE(WaitUntil([engine]() { return engine->IsShutdownInProgress(); }), "Test server does not stop");
    }

    // From now on the action runs before the handlers of the scripts, until the server stops. Whatever it refers to has to live as long,
    // and nobody may fire the event during this call
    template<typename Event, typename Action>
    void DoBeforeScripts(Event& event, Action action)
    {
        static constexpr uintptr_t subscription {1}; // The scripts have the addresses of their functions here

        Entity::EventCallbackData callback_data {};
        callback_data.Callback = [action = std::move(action)](FuncCallData&) mutable {
            action();
            return Entity::EventResult::ContinueChain;
        };
        callback_data.SubscriptionPtr = subscription;
        callback_data.HasExplicitResult = true;
        callback_data.Priority = Entity::EventPriority::Highest;
        event.Subscribe(std::move(callback_data));
    }

    // Counts everybody who comes and holds them until the test opens it
    class Gate final
    {
    public:
        void Pass()
        {
            _visitors++;
            (void)WaitUntil([this]() -> bool { return _isOpen; });
        }

        [[nodiscard]] auto WaitForVisitors(int32_t count) const -> bool
        {
            return WaitUntil([this, count]() { return _visitors >= count; });
        }

        void Open() noexcept { _isOpen = true; }

    private:
        std::atomic_int32_t _visitors {};
        std::atomic_bool _isOpen {};
    };

    // The declarations and the code of a project, baked once for any number of servers
    class ScriptResources final
    {
    public:
        ScriptResources(const vector<pair<string, string>>& scripts, const map<string, string>& settings)
        {
            BakerTests::TestRig rig {};

            for (const auto& [name, value] : settings) {
                rig.Settings.SetCustomSetting(name, any_t {value});
            }
            for (const auto& [name, script] : scripts) {
                rig.AddSourceFile(name, script);
            }

            MetadataBaker metadata_baker {rig.MakeContext("Metadata")};
            metadata_baker.BakeFiles(rig.GetAllSourceFiles(), "");
            _metadata = rig.Outputs.at("Metadata.fometa-server");

            auto metadata_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("OwnershipMetadata")};
            metadata_source->AddFile("Metadata.fometa-server", _metadata);
            FileSystem metadata_files {};
            metadata_files.AddCustomSource(std::move(metadata_source));
            BakerServerEngine baker_engine {metadata_files};

            for (string_view name : {"Harbor", "Town"}) {
                _locationProtos.emplace_back(name, BakerTests::MakeSingleProtoResourceBlob<ProtoLocation>(baker_engine, baker_engine.Hashes.to_hashed_string("Location"), name));
            }

            _bytecode = BakerTests::CompileInlineScripts(&baker_engine, "OwnershipScripts", scripts, [](string_view message) {
                if (strex(message).lower().str().find("error") != string::npos) {
                    throw ScriptSystemException(message);
                }
            });
        }

        [[nodiscard]] auto MakeFiles() const -> FileSystem
        {
            FileSystem files {MakeServerTestResourcesWithScript("OwnershipScripts.fos-bin-server", [this](const FileSystem&) { return _bytecode; }, _metadata)};
            auto proto_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("OwnershipLocations")};

            for (const auto& [name, proto] : _locationProtos) {
                proto_source->AddFile(strex("{}.fopro-bin-server", name), proto);
            }

            files.AddCustomSource(std::move(proto_source));
            return files;
        }

    private:
        vector<uint8_t> _metadata {};
        vector<uint8_t> _bytecode {};
        vector<pair<string, vector<uint8_t>>> _locationProtos {};
    };

    // What the scripts tell through Game.Log. Ids read as the names that the test gives them
    class ScriptJournal final
    {
    public:
        ScriptJournal() :
            _logKey {strex("ownership-scripts-{}", static_cast<const void*>(this))}
        {
            logging::set_callback(_logKey, [this](logging::type, string_view message, nptr<const stack_trace::catched_data>) FO_DEFERRED { ReadMessage(message); });
        }
        ScriptJournal(const ScriptJournal&) = delete;
        ScriptJournal(ScriptJournal&&) noexcept = delete;
        auto operator=(const ScriptJournal&) = delete;
        auto operator=(ScriptJournal&&) noexcept = delete;
        ~ScriptJournal() { logging::set_callback(_logKey, {}); }

        void SetName(ident_t id, string_view name)
        {
            scoped_lock locker {_locker};

            _names.insert_or_assign(strex("{}", id).str(), string(name));
        }

        [[nodiscard]] auto UseNames(string_view text) const -> string
        {
            scoped_lock locker {_locker};

            strex result {text};

            for (const auto& [id, name] : _names) {
                result.replace(id, name);
            }

            // The arguments of an exception stand in lines of their own
            return result.replace("\n- ", ", ").trim().str();
        }

        // Everything that the scripts of this server have told since the last call
        [[nodiscard]] auto Take(string_view server) -> vector<string>
        {
            // The log counts equal messages that follow each other, and tells the number before the next other one
            logging::write("Journal of '{}' is taken", server);

            string line_start {strex("Journal of '{}': ", server)};
            vector<string> lines {};

            {
                scoped_lock locker {_locker};

                for (size_t& index {_takenMessages[string(server)]}; index < _messages.size(); index++) {
                    string_view message {_messages[index]};

                    if (size_t start_pos {message.find(line_start)}; start_pos != string_view::npos) {
                        lines.emplace_back(message.substr(start_pos + line_start.length()));
                    }
                }
            }

            for (string& line : lines) {
                line = UseNames(line);
            }

            return lines;
        }

        // The same without the lines of the event handlers, which begin with the names of the events
        [[nodiscard]] auto TakeAnswers(string_view server) -> vector<string>
        {
            vector<string> lines {Take(server)};
            std::erase_if(lines, [](const string& line) { return line.starts_with("On"); });
            return lines;
        }

        // Empty when they have told nothing
        [[nodiscard]] auto TakeLast(string_view server) -> string
        {
            vector<string> lines {Take(server)};
            return !lines.empty() ? lines.back() : string {};
        }

        // Messages of the engine count as well
        [[nodiscard]] auto CountMessages(string_view text) -> int32_t
        {
            // The log counts equal messages that follow each other, and tells the number before the next other one
            logging::write("Messages are counted");

            vector<string> messages {};

            {
                scoped_lock locker {_locker};

                messages = _messages;
            }

            return numeric_cast<int32_t>(std::ranges::count_if(messages, [this, text](const string& message) { return UseNames(message).find(text) != string::npos; }));
        }

    private:
        static constexpr string_view REPEAT_START {"...and "};

        void ReadMessage(string_view message)
        {
            scoped_lock locker {_locker};

            size_t repeat_pos {message.find(REPEAT_START)};

            if (repeat_pos == string_view::npos) {
                _messages.emplace_back(message);
                return;
            }

            int32_t count {strvex(message.substr(repeat_pos + REPEAT_START.length())).substring_until(' ').to_int32()};
            string last_message {!_messages.empty() ? _messages.back() : string {}};
            _messages.insert(_messages.end(), numeric_cast<size_t>(count), last_message);
        }

        string _logKey;
        mutable mutex _locker {};
        vector<string> _messages {};
        map<string, size_t> _takenMessages {};
        map<string, string> _names {};
    };

    // Servers of one database that run the same scripts
    class ScriptedNetwork final
    {
    public:
        ScriptedNetwork() :
            ScriptedNetwork(GetOwnershipResources(), GetOwnershipSettings())
        {
        }
        ScriptedNetwork(ptr<const ScriptResources> resources, map<string, string> settings) :
            _settings {std::move(settings)},
            _servers {[resources]() { return resources->MakeFiles(); }}
        {
        }

        [[nodiscard]] static auto MakeFiles() -> FileSystem { return GetOwnershipResources()->MakeFiles(); }
        [[nodiscard]] auto GetServers() noexcept -> ptr<TestNetwork> { return &_servers; }
        [[nodiscard]] auto GetJournal() noexcept -> ptr<ScriptJournal> { return &_journal; }

        // For the next start
        void SetSetting(string_view server, string_view name, string_view value) { _servers.GetSettings(server)->SetCustomSetting(name, any_t {string(value)}); }

        auto Start(string_view server) -> ptr<ServerEngine>
        {
            PrepareSettings(server);
            return _servers.Start(server);
        }

        // Empty after a good start, otherwise everything that was logged
        auto TryStart(string_view server) -> string
        {
            PrepareSettings(server);
            return _servers.TryStart(server);
        }

        // Settings that are not named get their defaults. Returns what the scripts have logged since the new start
        auto Restart(string_view server, const map<string, string>& settings) -> vector<string>
        {
            _servers.Stop(server);
            (void)_journal.Take(server);

            for (const auto& [name, value] : _settings) {
                auto it {settings.find(name)};
                SetSetting(server, name, it != settings.end() ? it->second : value);
            }

            Start(server);
            return _journal.Take(server);
        }

        // Runs a script function as a job of the server
        template<typename... Args>
        auto Send(string_view server, string_view func_name, Args... args) -> std::future<string>
        {
            return SendFunc<string>(server, func_name, MakeArg(args)...);
        }

        auto Read(std::future<string>& answer) -> string { return _journal.UseNames(WaitForAnswer(answer)); }

        template<typename... Args>
        auto Ask(string_view server, string_view func_name, Args... args) -> string
        {
            INFO(func_name);
            auto answer {Send(server, func_name, args...)};
            return Read(answer);
        }

        // The entity that it has made, which gets a name for the texts
        template<typename... Args>
        auto Make(string_view server, string_view name, string_view func_name, Args... args) -> ident_t
        {
            INFO(func_name);
            auto answer {SendFunc<ident_t>(server, func_name, MakeArg(args)...)};
            ident_t id {WaitForAnswer(answer)};
            REQUIRE(id);
            _journal.SetName(id, name);
            return id;
        }

        // Runs a script function and keeps its thread until the server stops
        template<typename... Args>
        auto AskAndKeepThread(string_view server, string_view func_name, Args... args) -> string
        {
            ptr<ServerEngine> engine {_servers.GetEngine(server)};
            auto func {FindScriptFunc<string>(engine, func_name, MakeArg(args)...)};
            std::promise<string> result {};
            auto answer {result.get_future()};

            engine->ScheduleDelayedCallback(timespan::zero, [engine, func = std::move(func), result = std::move(result), ... args = MakeArg(args)]() mutable FO_DEFERRED {
                result.set_value(func.Call(args...) ? func.GetResult() : string {"Thrown"});
                WaitForShutdown(engine);
            });

            return Read(answer);
        }

        void KeepThread(string_view server)
        {
            ptr<ServerEngine> engine {_servers.GetEngine(server)};
            std::promise<void> start {};
            auto started {start.get_future()};

            engine->ScheduleDelayedCallback(timespan::zero, [engine, start = std::move(start)]() mutable FO_DEFERRED {
                start.set_value();
                WaitForShutdown(engine);
            });

            REQUIRE(started.wait_for(WAIT_LIMIT.value()) == std::future_status::ready);
        }

        // Returns when a job of this time runs. A single free thread has done everything by then that was due before
        void WaitForJobAfter(string_view server, timespan delay)
        {
            std::promise<void> job {};
            auto done {job.get_future()};

            _servers.GetEngine(server)->ScheduleDelayedCallback(delay, [job = std::move(job)]() mutable FO_DEFERRED { job.set_value(); });

            REQUIRE(done.wait_for(WAIT_LIMIT.value()) == std::future_status::ready);
        }

        // Every due job has ended after it, and the jobs that these have scheduled at once, like the reply to a request
        void FinishJobs(string_view server)
        {
            ptr<ServerEngine> engine {_servers.GetEngine(server)};
            int32_t threads {engine->Settings->Server.WorkerThreads};

            for (int32_t step {0}; step < 2; step++) {
                auto meeting {safe_alloc::make_shared<Gate>()};

                for (int32_t i {0}; i < threads; i++) {
                    engine->ScheduleDelayedCallback(timespan::zero, [meeting]() mutable FO_DEFERRED { meeting->Pass(); });
                }

                // Nobody works on an earlier job when all threads of the pool are here
                REQUIRE(meeting->WaitForVisitors(threads));
                meeting->Open();
            }
        }

    private:
        static auto GetOwnershipSettings() -> map<string, string> { return {{"Ownership.ModuleSteps", ""}, {"Ownership.InitSteps", ""}, {"Ownership.StartSteps", ""}, {"Ownership.StartAnswer", ""}, {"Ownership.LastWords", ""}}; }

        static auto GetOwnershipResources() -> ptr<const ScriptResources>
        {
            static const ScriptResources resources {{{"Scripts/Events.fos", string(EVENT_SCRIPT)}, {"Scripts/Requests.fos", string(REQUEST_SCRIPT)}, {"Scripts/Values.fos", string(VALUE_SCRIPT)}}, GetOwnershipSettings()};
            return &resources;
        }

        template<typename Arg>
        static auto MakeArg(const Arg& arg)
        {
            if constexpr (std::convertible_to<Arg, string_view>) {
                return string {string_view {arg}};
            }
            else {
                return arg;
            }
        }

        template<typename Result, typename... Args>
        static auto FindScriptFunc(ptr<ServerEngine> engine, string_view func_name, const Args&...) -> ScriptFunc<Result, Args...>
        {
            auto func {engine->FindFunc<Result, Args...>(engine->Hashes.to_hashed_string(strex("Ownership::{}", func_name)))};
            FO_VERIFY_AND_THROW(func, "Script function is not found", func_name);
            return func;
        }

        template<typename Result, typename... Args>
        auto SendFunc(string_view server, string_view func_name, Args... args) -> std::future<Result>
        {
            ptr<ServerEngine> engine {_servers.GetEngine(server)};
            auto func {FindScriptFunc<Result>(engine, func_name, args...)};
            std::promise<Result> answer {};
            auto future {answer.get_future()};

            engine->ScheduleDelayedCallback(timespan::zero, [func = std::move(func), answer = std::move(answer), ... args = std::move(args)]() mutable {
                if (func.Call(args...)) {
                    answer.set_value(func.GetResult());
                }
                else {
                    answer.set_exception(std::make_exception_ptr(ScriptCallException("Script has thrown, see the log")));
                }
            });

            return future;
        }

        template<typename Result>
        static auto WaitForAnswer(std::future<Result>& answer) -> Result
        {
            REQUIRE(answer.wait_for(WAIT_LIMIT.value()) == std::future_status::ready);
            return answer.get();
        }

        void PrepareSettings(string_view server)
        {
            ptr<GlobalSettings> settings {_servers.GetSettings(server)};

            for (const auto& [name, value] : _settings) {
                if (!settings->FindCustomSetting(name)) {
                    settings->SetCustomSetting(name, any_t {value});
                }
            }
        }

        map<string, string> _settings;
        ScriptJournal _journal {};
        TestNetwork _servers;
    };
}

TEST_CASE("OwnershipScriptsLearnWhyACritterDoesNotCome", "[server][scripting][network]")
{
    struct Case
    {
        string_view Habit {};
        string_view Answer {};
        bool RecordStays {};
    };

    constexpr array<Case, 9> cases {{
        {.Habit = "is refused", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "makes the handler fail", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "is unloaded before it is in", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "is unloaded in its init", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "is unloaded after its load", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "is destroyed before it is in", .Answer = "NotFound", .RecordStays = false},
        {.Habit = "is destroyed in its init", .Answer = "NotFound", .RecordStays = false},
        {.Habit = "is destroyed after its load", .Answer = "NotFound", .RecordStays = false},
        {.Habit = "", .Answer = "Granted, Guest is in", .RecordStays = true},
    }};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        size_t empty_count {engine->EntityMngr.GetEntitiesCount()};

        for (const auto& [habit, answer, record_stays] : cases) {
            CAPTURE(habit);
            ident_t guest {network.Make(server, "Guest", "StoreCritter", habit)};
            CHECK(network.Ask(server, "LoadCritter", guest) == answer);
            CHECK(engine->EntityMngr.GetEntitiesCount() == (answer.starts_with("Granted") ? empty_count + 1 : empty_count));

            engine->DbStorage.WaitCommitChanges();
            CHECK(vec_exists(network.GetServers()->GetIds("Critters"), guest) == record_stays);

            // Nothing of the first try is in the way of the second one
            CHECK(network.Ask(server, "LoadCritter", guest) == (answer.starts_with("Granted") ? "AlreadyLoaded" : answer.starts_with("NotFound") ? "NotFound" : answer));
        }

        ident_t broken {network.Make(server, "Broken", "MakeCritter")};
        CHECK(network.Ask(server, "SetCritterInitScript", broken, "Ownership::NoSuchFunction") == "Done");
        CHECK(network.Ask(server, "UnloadCritter", broken) == "Done");
        CHECK(network.Ask(server, "LoadCritter", broken) == "Rejected");
        CHECK(network.Ask(server, "LoadCritter", ident_t {777}) == "NotFound");

        // Asked from its own event it is on its way out
        ident_t curious {network.Make(server, "Curious", "MakeCritter")};
        CHECK(network.Ask(server, "SetCritterHabit", curious, "asks for itself") == "Done");
        (void)network.GetJournal()->Take(server);
        CHECK(network.Ask(server, "UnloadCritter", curious) == "Done");
        CHECK(network.GetJournal()->Take(server) == vector<string> {"OnCritterUnload Curious", "LoadCritter Busy", "LoadCritterOrThrow GenericException: Critter is being loaded or unloaded by another job, Curious"});

        // An NPC comes and goes with its location
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");
        CHECK(network.Ask(server, "LoadCritter", harbor) == "NotFound");
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(network.Ask(server, "LoadCritter", sailor) == "Rejected");
        CHECK(network.Ask(server, "LoadCritter", harbor) == "NotFound");

        // Only the first guest is left
        CHECK(engine->EntityMngr.GetEntitiesCount() == empty_count + 1);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsLearnWhyALocationDoesNotCome", "[server][scripting][network]")
{
    struct Case
    {
        string_view Habit {};
        string_view SailorHabit {};
        string_view Answer {};
        bool RecordStays {};
    };

    constexpr array<Case, 7> cases {{
        {.Habit = "is unloaded in its init", .SailorHabit = "", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "is unloaded after its load", .SailorHabit = "", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "is destroyed in its init", .SailorHabit = "", .Answer = "NotFound", .RecordStays = false},
        {.Habit = "is destroyed after its load", .SailorHabit = "", .Answer = "NotFound", .RecordStays = false},
        {.Habit = "", .SailorHabit = "is refused", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "", .SailorHabit = "makes the handler fail", .Answer = "Rejected", .RecordStays = true},
        {.Habit = "", .SailorHabit = "is destroyed before it is in", .Answer = "Granted, Harbor is in", .RecordStays = true},
    }};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        size_t empty_count {engine->EntityMngr.GetEntitiesCount()};

        for (const auto& [habit, sailor_habit, answer, record_stays] : cases) {
            CAPTURE(habit, sailor_habit);
            ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
            ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
            CHECK(network.Ask(server, "SetLocationHabit", harbor, habit) == "Done");
            CHECK(network.Ask(server, "SetCritterHabit", sailor, sailor_habit) == "Done");
            CHECK(network.Ask(server, "LoadLocation", harbor) == "AlreadyLoaded");
            CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
            CHECK(engine->EntityMngr.GetEntitiesCount() == empty_count);

            CHECK(network.Ask(server, "LoadLocation", harbor) == answer);
            CHECK(engine->EntityMngr.GetEntitiesCount() == (answer.starts_with("Granted") ? empty_count + 2 : empty_count));

            engine->DbStorage.WaitCommitChanges();
            CHECK(vec_exists(network.GetServers()->GetIds("Locations"), harbor) == record_stays);
            CHECK(network.Ask(server, "LoadLocation", harbor) == (answer.starts_with("Granted") ? "AlreadyLoaded" : answer));
        }

        ident_t broken {network.Make(server, "Broken", "MakeHarbor")};
        CHECK(network.Ask(server, "SetLocationInitScript", broken, "Ownership::NoSuchFunction") == "Done");
        CHECK(network.Ask(server, "UnloadLocation", broken) == "Done");
        CHECK(network.Ask(server, "LoadLocation", broken) == "Rejected");
        CHECK(network.Ask(server, "LoadLocation", ident_t {777}) == "NotFound");

        ident_t curious {network.Make(server, "Curious", "MakeHarbor")};
        CHECK(network.Ask(server, "SetLocationHabit", curious, "asks for itself") == "Done");
        (void)network.GetJournal()->Take(server);
        CHECK(network.Ask(server, "UnloadLocation", curious) == "Done");
        CHECK(network.GetJournal()->Take(server) == vector<string> {"OnLocationUnload Curious", "LoadLocation Busy"});

        // The id of a critter names no location, whether the critter is in memory or not
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        CHECK(network.Ask(server, "LoadLocation", guest) == "NotFound");
        CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
        CHECK(network.Ask(server, "LoadLocation", guest) == "NotFound");

        // Only the harbor of the last case is left, without its sailor
        CHECK(engine->EntityMngr.GetEntitiesCount() == empty_count + 2);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsHearWhichNodeHasAPart", "[server][scripting][network]")
{
    ScriptedNetwork network {};
    network.Start("Alpha");
    ptr<ServerEngine> beta {network.Start("Beta")};

    ident_t guest {network.Make("Beta", "Guest", "MakeCritter")};
    ident_t harbor {network.Make("Beta", "Harbor", "MakeHarbor")};
    ident_t sailor {network.Make("Beta", "Sailor", "AddSailor", harbor)};
    CHECK(network.Ask("Beta", "ClaimRole", "Market") == "Granted");
    beta->DbStorage.WaitCommitChanges();

    CHECK(network.Ask("Alpha", "LoadCritter", guest) == "OtherNode");
    CHECK(network.Ask("Alpha", "LoadCritterOrThrow", guest) == "GenericException: Critter is owned by another node, Guest, Beta");
    CHECK(network.Ask("Alpha", "DestroyUnloadedCritter", guest) == "GenericException: Critter is owned by another node, Guest, Beta");
    CHECK(network.Ask("Alpha", "LoadLocation", harbor) == "OtherNode");
    CHECK(network.Ask("Alpha", "LoadCritter", sailor) == "Rejected");
    CHECK(network.Ask("Alpha", "LoadCritter", harbor) == "NotFound");
    CHECK(network.Ask("Alpha", "ClaimRole", "Market") == "OtherNode");
    CHECK(network.Ask("Alpha", "HasRole", "Market") == "Not held");
    CHECK(network.Ask("Alpha", "ReleaseRole", "Market") == "GenericException: Role is not held by this node, Market");

    // The forms that call back wait for the jobs of their own node only
    CHECK(network.Ask("Alpha", "LoadCritterAsync", guest) == "Accepted");
    CHECK(network.Ask("Alpha", "LoadLocationAsync", harbor) == "Accepted");
    CHECK(network.Ask("Alpha", "ClaimRoleAsync", "Market") == "Accepted");
    network.FinishJobs("Alpha");
    vector<string> replies {network.GetJournal()->TakeAnswers("Alpha")};
    std::ranges::sort(replies);
    CHECK(replies == vector<string> {"Critter Guest OtherNode", "Location Harbor OtherNode", "Role Market OtherNode"});

    for (string_view server : {string_view {"Alpha"}, string_view {"Beta"}}) {
        CHECK(network.Ask(server, "GetPartOwner", guest) == "Owner 'Beta'");
        CHECK(network.Ask(server, "GetPartOwner", harbor) == "Owner 'Beta'");
        CHECK(network.Ask(server, "GetPartOwner", sailor) == "Owner ''");
        CHECK(network.Ask(server, "GetPartOwner", ident_t {777}) == "Owner ''");
        CHECK(network.Ask(server, "GetRoleOwner", "Market") == "Owner 'Beta'");
        CHECK(network.Ask(server, "GetRoleOwner", "Bank") == "Owner ''");
    }

    // What one node gives back is there for the other one
    CHECK(network.Ask("Beta", "UnloadCritter", guest) == "Done");
    CHECK(network.Ask("Beta", "UnloadLocation", harbor) == "Done");
    CHECK(network.Ask("Beta", "ReleaseRole", "Market") == "Done");
    REQUIRE(WaitForRest(beta));

    CHECK(network.Ask("Alpha", "LoadCritter", guest) == "Granted, Guest is in");
    CHECK(network.Ask("Alpha", "LoadLocation", harbor) == "Granted, Harbor is in");
    CHECK(network.Ask("Alpha", "ClaimRole", "Market") == "Granted");
    CHECK(network.Ask("Beta", "LoadCritter", guest) == "OtherNode");
    CHECK(network.Ask("Beta", "LoadLocation", harbor) == "OtherNode");
    CHECK(network.Ask("Beta", "ClaimRole", "Market") == "OtherNode");
    CHECK(network.GetServers()->FindOwnershipFaults() == "");
}

// Whoever gets the role next can load at once what its last holder has unloaded for him
TEST_CASE("OwnershipScriptsHandOverARoleBehindItsParts", "[server][scripting][network]")
{
    ScriptedNetwork network {};
    StorageGate last_change {};
    StorageGate release {};
    network.Start("Alpha");
    ptr<ServerEngine> beta {network.Start("Beta")};
    ident_t harbor {network.Make("Beta", "Harbor", "MakeHarbor")};
    CHECK(network.Ask("Beta", "ClaimRole", "Harbormaster") == "Granted");
    REQUIRE(WaitForRest(beta));

    // Nothing goes back before the last change is saved, so the harbor and the role wait together
    last_change.HoldWrite(*network.GetServers(), "Beta", [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "Locations"; });
    CHECK(network.Ask("Beta", "SetLocationHabit", harbor, "has a new pier") == "Done");
    REQUIRE(last_change.WaitForArrival());
    CHECK(network.Ask("Beta", "UnloadLocation", harbor) == "Done");
    CHECK(network.Ask("Beta", "ReleaseRole", "Harbormaster") == "Done");

    // The harbor goes first, and as long as it is not free the role is not free either
    release.HoldWrite(*network.GetServers(), "Beta", [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "NetworkParts"; });
    last_change.Open();
    REQUIRE(release.WaitForArrival());
    CHECK(network.Ask("Alpha", "ClaimRole", "Harbormaster") == "OtherNode");

    release.Open();
    REQUIRE(WaitUntil([&network]() { return network.Ask("Alpha", "ClaimRole", "Harbormaster") == "Granted"; }));
    CHECK(network.Ask("Alpha", "LoadLocation", harbor) == "Granted, Harbor is in");
    CHECK(network.GetServers()->FindOwnershipFaults() == "");
}

TEST_CASE("OwnershipScriptsLearnThatTheDatabaseIsSilent", "[server][scripting][network]")
{
    SECTION("Node")
    {
        std::atomic_bool is_silent {};
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start("Alpha")};
        ident_t guest {network.Make("Alpha", "Guest", "StoreCritter", "")};
        ident_t harbor {network.Make("Alpha", "Harbor", "MakeHarbor")};
        CHECK(network.Ask("Alpha", "UnloadLocation", harbor) == "Done");
        REQUIRE(WaitForRest(engine));

        network.GetServers()->SetWriteHook("Alpha", [&is_silent](const_span<DataBaseWrite>) FO_DEFERRED { return is_silent ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::Apply; });
        is_silent = true;
        CHECK(network.Ask("Alpha", "LoadCritter", guest) == "Unavailable");
        CHECK(network.Ask("Alpha", "LoadCritterOrThrow", guest) == "GenericException: Critter data base loading error, Guest");
        CHECK(network.Ask("Alpha", "LoadLocation", harbor) == "Unavailable");
        CHECK(network.Ask("Alpha", "ClaimRole", "Market") == "Unavailable");
        CHECK(network.Ask("Alpha", "HasRole", "Market") == "Not held");

        // The forms that call back give up as well
        (void)network.GetJournal()->Take("Alpha");
        CHECK(network.Ask("Alpha", "LoadCritterAsync", guest) == "Accepted");
        CHECK(network.Ask("Alpha", "LoadLocationAsync", harbor) == "Accepted");
        CHECK(network.Ask("Alpha", "ClaimRoleAsync", "Market") == "Accepted");
        network.FinishJobs("Alpha");
        vector<string> replies {network.GetJournal()->TakeAnswers("Alpha")};
        std::ranges::sort(replies);
        CHECK(replies == vector<string> {"Critter Guest Unavailable", "Location Harbor Unavailable", "Role Market Unavailable"});
        CHECK(engine->EntityMngr.GetEntitiesCount() == 0);

        // A later try succeeds, as soon as the storage is connected again
        is_silent = false;
        REQUIRE(WaitUntil([&network, guest]() { return network.Ask("Alpha", "LoadCritter", guest) == "Granted, Guest is in"; }));
        CHECK(network.Ask("Alpha", "LoadLocation", harbor) == "Granted, Harbor is in");
        CHECK(network.Ask("Alpha", "ClaimRole", "Market") == "Granted");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }

#if FO_DATABASE_JSON
    // A single server asks the database for the records only, so the files of these are damaged here
    SECTION("SingleServer")
    {
        ScriptedNetwork network {};
        string storage_dir {strex(network.GetServers()->GetDirectory(SINGLE_SERVER)).combine_path("Storage").str()};
        BakerTests::OverrideSetting(network.GetServers()->GetSettings(SINGLE_SERVER)->Server.DbStorage, strex("JSON {}", storage_dir).str());
        ptr<ServerEngine> engine {network.Start(SINGLE_SERVER)};
        ident_t guest {network.Make(SINGLE_SERVER, "Guest", "StoreCritter", "")};
        ident_t harbor {network.Make(SINGLE_SERVER, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(SINGLE_SERVER, "UnloadLocation", harbor) == "Done");
        engine->DbStorage.WaitCommitChanges();

        for (const auto& [func_name, collection, id] : vector<tuple<string, string, ident_t>> {{"LoadCritter", "Critters", guest}, {"LoadLocation", "Locations", harbor}}) {
            CAPTURE(func_name);
            string path {strex("{}/{}/{}.json", storage_dir, collection, id).str()};
            optional<string> file {fs::read_file(path)};
            REQUIRE(file);

            REQUIRE(fs::write_file(path, string_view {"{"}));
            CHECK(network.Ask(SINGLE_SERVER, func_name, id) == "Unavailable");
            CHECK(engine->EntityMngr.GetEntitiesCount() == 0);

            REQUIRE(fs::write_file(path, *file));
            REQUIRE(WaitUntil([&]() { return network.Ask(SINGLE_SERVER, func_name, id).starts_with("Granted"); }));
            CHECK(network.Ask(SINGLE_SERVER, func_name == "LoadCritter" ? "UnloadCritter" : "UnloadLocation", id) == "Done");
        }
    }
#endif
}

// Without a readable record nobody knows whether another node works with it, so nothing is taken
TEST_CASE("OwnershipScriptsHearThatTheOwnerIsUnknown", "[server][scripting][network]")
{
    ScriptedNetwork network {};
    ptr<ServerEngine> engine {network.Start("Alpha")};
    ident_t guest {network.Make("Alpha", "Guest", "StoreCritter", "")};
    REQUIRE(WaitForRest(engine));

    AnyData::Document damaged {};
    damaged.Emplace("Note", string {"Not an owner"});
    network.GetServers()->PutRecord("NetworkParts", guest, damaged);
    network.GetServers()->PutRecord("NetworkRoles", string {"Market"}, damaged);

    CHECK(network.Ask("Alpha", "GetPartOwner", guest) == "ServerNodeException: Record of an owned part or role is broken, NetworkParts, Guest");
    CHECK(network.Ask("Alpha", "GetRoleOwner", "Market") == "ServerNodeException: Record of an owned part or role is broken, NetworkRoles, Market");
    CHECK(network.Ask("Alpha", "LoadCritter", guest) == "Unavailable");
    CHECK(network.Ask("Alpha", "ClaimRole", "Market") == "Unavailable");
    CHECK(network.Ask("Alpha", "HasRole", "Market") == "Not held");
    CHECK(engine->EntityMngr.GetEntitiesCount() == 0);
}

TEST_CASE("OwnershipScriptsReadTheReasonInTheException", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        size_t empty_count {engine->EntityMngr.GetEntitiesCount()};

        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        (void)network.Make(server, "Quay", "FindMap", harbor);
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        CHECK(network.Ask(server, "LoadCritterOrThrow", sailor) == "GenericException: Critter already in game, Sailor");
        CHECK(network.Ask(server, "DestroyUnloadedCritter", sailor) == "GenericException: Critter must be unloaded before destroying");
        CHECK(network.Ask(server, "LoadCritterOrThrow", harbor) == "GenericException: Id belongs to an entity that is not a critter, Harbor");
        CHECK(network.Ask(server, "DestroyUnloadedCritter", harbor) == "Done"); // No critter has this id, so there is nothing to destroy

        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        CHECK(network.Ask(server, "LoadCritterOntoMap", guest, harbor).starts_with("GenericException: Cannot restore critter on stored map, Stored map differs from target, Guest"));
        CHECK(network.Ask(server, "LoadCritterOntoMap", ident_t {777}, harbor).starts_with("GenericException: Cannot restore critter on stored map, Critter data base loading error, 777"));

        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(network.Ask(server, "LoadCritterOrThrow", sailor) == "GenericException: Critter belongs to a location and is loaded with it, Sailor, Quay");
        CHECK(network.Ask(server, "DestroyUnloadedCritter", sailor) == "GenericException: Critter belongs to a location and is loaded with it, Sailor, Quay");

        for (const auto& [habit, text] : vector<pair<string_view, string_view>> {
                 {"is refused", "Critter data base loading error"},
                 {"makes the handler fail", "Critter data base loading error"},
                 {"is destroyed before it is in", "Critter removed during loading"},
                 {"is destroyed in its init", "Critter destroyed during loading"},
                 {"is destroyed after its load", "Critter destroyed during loading"},
                 {"is unloaded before it is in", "Critter data base loading error"},
                 {"is unloaded in its init", "Critter unloaded during loading"},
                 {"is unloaded after its load", "Critter unloaded during loading"},
             }) {
            CAPTURE(habit);
            ident_t visitor {network.Make(server, "Visitor", "StoreCritter", habit)};
            CHECK(network.Ask(server, "LoadCritterOrThrow", visitor) == strex("GenericException: {}, Visitor", text).str());
        }

        CHECK(network.Ask(server, "LoadCritterOrThrow", ident_t {777}) == "GenericException: Critter data base loading error, 777");

        // The refusals have left nothing behind, so the critter comes, goes and is destroyed without its record
        CHECK(engine->EntityMngr.GetEntitiesCount() == empty_count);
        CHECK(network.Ask(server, "LoadCritterOrThrow", guest) == "Guest is in");
        CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
        CHECK(network.Ask(server, "DestroyUnloadedCritter", guest) == "Done");
        CHECK(network.Ask(server, "LoadCritter", guest) == "NotFound");
        CHECK(network.Ask(server, "DestroyUnloadedCritter", guest) == "Done");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsOfTwoJobsShareOnePart", "[server][scripting][network]")
{
    constexpr int32_t rounds {20};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");

        for (int32_t round {0}; round < rounds; round++) {
            for (const auto& [func_name, id, name] : vector<tuple<string, ident_t, string>> {{"LoadCritter", guest, "Guest"}, {"LoadLocation", harbor, "Harbor"}}) {
                CAPTURE(round, func_name);
                auto first {network.Send(server, func_name, id)};
                auto second {network.Send(server, func_name, id)};
                vector<string> answers {network.Read(first), network.Read(second)};
                std::ranges::sort(answers);

                CHECK((answers[0] == "AlreadyLoaded" || answers[0] == "Busy"));
                CHECK(answers[1] == strex("Granted, {} is in", name).str());
                CHECK(network.Ask(server, func_name == "LoadCritter" ? "UnloadCritter" : "UnloadLocation", id) == "Done");
            }
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// The second job comes while the first one waits for the database
TEST_CASE("OwnershipScriptsDoNotLoadWhatAnotherJobLoads", "[server][scripting][network]")
{
    ScriptedNetwork network {};
    StorageGate storage {};
    ptr<ServerEngine> engine {network.Start("Alpha")};
    ident_t guest {network.Make("Alpha", "Guest", "StoreCritter", "")};
    REQUIRE(WaitForRest(engine));

    storage.HoldWrite(*network.GetServers(), "Alpha", [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "NetworkParts"; });
    auto first {network.Send("Alpha", "LoadCritter", guest)};
    REQUIRE(storage.WaitForArrival());
    auto second {network.Send("Alpha", "LoadCritterOrThrow", guest)};
    REQUIRE(WaitUntil([&network]() { return network.GetJournal()->CountMessages("Load critter Guest") == 2; }));
    storage.Open();

    CHECK(network.Read(first) == "Granted, Guest is in");
    string answer {network.Read(second)};
    CHECK((answer == "GenericException: Critter is being loaded or unloaded by another job, Guest" || answer == "GenericException: Critter already in game, Guest"));
    CHECK(network.GetServers()->FindOwnershipFaults() == "");
}

// The first job has the part already and still reads its records, so there is nothing yet that a second one could take
TEST_CASE("OwnershipScriptsHearThatAPartIsBusy", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        REQUIRE(WaitForRest(engine));

        for (const auto& [load_func, collection, id] : vector<tuple<string, hstring, ident_t>> {{"LoadCritter", engine->CrittersCollectionName, guest}, {"LoadLocation", engine->Hashes.to_hashed_string("Locations"), harbor}}) {
            CAPTURE(load_func);
            AnyData::Document damage {};
            damage.Emplace("Habit", AnyData::Array {});
            REQUIRE(network.GetServers()->GetObserver()->TryUpdate(collection, id, {}, damage));
            std::future<string> first {};

            // The first job stops where the log names the damage
            {
                LogGate reading {"Unable to load property Habit"};
                first = network.Send(server, load_func, id);
                REQUIRE(reading.WaitForMessage());
                CHECK(network.Ask(server, load_func, id) == "Busy");
            }

            CHECK(network.Read(first) == "Rejected");
            CHECK(network.Ask(server, load_func, id) == "Rejected");
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// What leaves the memory is asked for again before the storage has taken any of its changes
TEST_CASE("OwnershipScriptsTakeBackWhatIsNotSavedYet", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        Gate storage {};
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        engine->DbStorage.WaitCommitChanges();

        network.GetServers()->SetWriteHook(server, [&storage](const_span<DataBaseWrite>) FO_DEFERRED {
            storage.Pass();
            return DataBaseMemory::WriteFate::Apply;
        });
        auto open_storage {scope_exit([&storage]() noexcept { storage.Open(); })};

        for (string_view load_func : {"LoadCritter", "LoadCritterAsync"}) {
            CAPTURE(load_func);
            CHECK(network.Ask(server, "SetCritterHabit", guest, load_func) == "Done");
            CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
            CHECK(network.Ask(server, load_func, guest) == (load_func == "LoadCritter" ? "Granted, Guest is in" : "Accepted"));
            network.FinishJobs(server);
            CHECK(network.Ask(server, "ReadCritterHabit", guest) == load_func);
        }

        CHECK(network.Ask(server, "SetLocationHabit", harbor, "The harbor is crowded") == "Done");
        CHECK(network.Ask(server, "SetCritterHabit", sailor, "The sailor is tired") == "Done");
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
        CHECK(network.Ask(server, "ReadHabits", harbor) == "The harbor is crowded, The sailor is tired");

        for (const auto& [collection, id] : vector<pair<string, ident_t>> {{"Critters", guest}, {"Critters", sailor}, {"Locations", harbor}}) {
            CHECK_FALSE(network.GetServers()->GetRecord(collection, id).Contains("Habit"));
        }

        storage.Open();
        engine->DbStorage.WaitCommitChanges();
        CHECK(network.GetServers()->GetRecord("Locations", harbor)["Habit"].AsString() == "The harbor is crowded");
        CHECK(network.GetServers()->GetPartOwner(harbor) == server);
        CHECK(network.GetServers()->GetPartOwner(guest) == server);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsTakeRolesAndGiveThemBack", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        (void)journal->Take(server);

        CHECK(network.Ask(server, "HasRole", "Market") == "Not held");
        CHECK(network.Ask(server, "GetRoleOwner", "Market") == "Owner ''");
        CHECK(network.Ask(server, "ReleaseRole", "Market") == "GenericException: Role is not held by this node, Market");
        CHECK(journal->Take(server).empty());

        // A held role is granted again, but it is not news. Only a network knows owners
        CHECK(network.Ask(server, "ClaimRole", "Market") == "Granted");
        CHECK(network.Ask(server, "ClaimRole", "Market") == "Granted");
        CHECK(journal->Take(server) == vector<string> {"OnRoleClaim Market held true"});
        CHECK(network.Ask(server, "HasRole", "Market") == "Held");
        CHECK(network.Ask(server, "GetRoleOwner", "Market") == strex("Owner '{}'", server).str());

        CHECK(network.Ask(server, "ReleaseRole", "Market") == "Done");
        CHECK(network.Ask(server, "HasRole", "Market") == "Not held");
        CHECK(network.Ask(server, "ClaimRole", "Market") == "Granted");
        CHECK(network.Ask(server, "ReleaseRole", "Market") == "Done");
        CHECK(network.Ask(server, "ReleaseRole", "Market") == "GenericException: Role is not held by this node, Market");
        CHECK(journal->Take(server) == vector<string> {"OnRoleRelease Market held true", "OnRoleClaim Market held true", "OnRoleRelease Market held true"});
        CHECK(WaitUntil([&]() { return network.Ask(server, "GetRoleOwner", "Market") == "Owner ''"; }));

        // Inside of its own events the role can't go back a second time, and it is held as long as it does not go
        CHECK(network.Ask(server, "ClaimRole", "Curious") == "Granted");
        CHECK(network.Ask(server, "HasRole", "Curious") == "Held");
        CHECK(network.Ask(server, "ReleaseRole", "Curious") == "Done");
        CHECK(network.Ask(server, "HasRole", "Curious") == "Not held");
        string refusal {"ReleaseRole GenericException: Role is being claimed or released by another job, Curious"};
        CHECK(journal->Take(server) == vector<string> {"OnRoleClaim Curious held true", "ClaimRole Granted", refusal, "OnRoleRelease Curious held true", "ClaimRole Busy", refusal});
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsNameRolesByTheirRules", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);

        for (const string& role : {string(128, 'r'), string {"Location/\xD0\x93\xD0\xB0\xD0\xB2\xD0\xB0\xD0\xBD\xD1\x8C"}, string {"node"}, string {"Role_"}, string {"with space"}}) {
            CAPTURE(role);
            CHECK(network.Ask(server, "ClaimRole", role) == "Granted");
            CHECK(network.Ask(server, "HasRole", role) == "Held");
            CHECK(network.Ask(server, "GetRoleOwner", role) == strex("Owner '{}'", server).str());
            CHECK(network.Ask(server, "ReleaseRole", role) == "Done");
        }
        for (const string& role : {string {}, string(129, 'r'), string {"_World"}, string {"Node"}, string {"\xFF"}}) {
            CAPTURE(role);

            for (string_view func_name : {"ClaimRole", "ClaimRoleAsync", "ReleaseRole", "HasRole", "GetRoleOwner"}) {
                CAPTURE(func_name);
                CHECK(network.Ask(server, func_name, role).find("Exception: Role name arg is invalid") != string::npos);
            }
        }

        for (string_view func_name : {"LoadCritter", "LoadCritterAsync"}) {
            CHECK(network.Ask(server, func_name, ident_t {}) == "ScriptException: Critter id arg is zero");
        }
        for (string_view func_name : {"LoadLocation", "LoadLocationAsync"}) {
            CHECK(network.Ask(server, func_name, ident_t {}) == "ScriptException: Location id arg is zero");
        }

        CHECK(network.Ask(server, "GetPartOwner", ident_t {}) == "ScriptException: Entity id arg is zero");
    }
}

TEST_CASE("OwnershipScriptsHearOfRolesInTurns", "[server][scripting][network]")
{
    constexpr int32_t times {100};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        (void)network.GetJournal()->Take(server);

        auto first {network.Send(server, "TakeAndGiveBack", "Market", times)};
        auto second {network.Send(server, "TakeAndGiveBack", "Market", times)};
        CHECK(network.Read(first) == strex("Done {} times", times).str());
        CHECK(network.Read(second) == strex("Done {} times", times).str());
        CHECK(network.Ask(server, "HasRole", "Market") == "Not held");

        // Every release has its own pair of events, whichever job has claimed the role before it
        vector<string> events {};

        for (int32_t i {0}; i < times * 2; i++) {
            events.emplace_back("OnRoleClaim Market held true");
            events.emplace_back("OnRoleRelease Market held true");
        }

        CHECK(network.GetJournal()->Take(server) == events);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsGetOneReply", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        ident_t stranger {network.Make(server, "Stranger", "StoreCritter", "is refused")};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        (void)journal->Take(server);

        // The entity is in memory before the reply, but not under its cover
        CHECK(network.Ask(server, "LoadCritterAsync", guest) == "Accepted");
        network.FinishJobs(server);
        CHECK(journal->Take(server) == vector<string> {"OnCritterPreLoad Guest", "OnCritterInit Guest false", "OnCritterLoad Guest", "Critter Guest Granted"});
        CHECK(network.Ask(server, "LoadCritter", guest) == "AlreadyLoaded");

        CHECK(network.Ask(server, "LoadLocationAsync", harbor) == "Accepted");
        network.FinishJobs(server);
        CHECK(journal->TakeLast(server) == "Location Harbor Granted");
        CHECK(network.Ask(server, "LoadLocation", harbor) == "AlreadyLoaded");

        CHECK(network.Ask(server, "ClaimRoleAsync", "Market") == "Accepted");
        network.FinishJobs(server);
        CHECK(journal->Take(server) == vector<string> {"OnRoleClaim Market held true", "Role Market Granted"});
        CHECK(network.Ask(server, "HasRole", "Market") == "Held");

        // Refusals are replies as well
        for (const auto& [func_name, id, reply] : vector<tuple<string, ident_t, string>> {
                 {"LoadCritterAsync", guest, "Critter Guest AlreadyLoaded"},
                 {"LoadCritterAsync", harbor, "Critter Harbor NotFound"},
                 {"LoadCritterAsync", ident_t {777}, "Critter 777 NotFound"},
                 {"LoadLocationAsync", harbor, "Location Harbor AlreadyLoaded"},
                 {"LoadLocationAsync", guest, "Location Guest NotFound"},
                 {"LoadLocationAsync", ident_t {777}, "Location 777 NotFound"},
             }) {
            CAPTURE(func_name, reply);
            CHECK(network.Ask(server, func_name, id) == "Accepted");
            network.FinishJobs(server);
            CHECK(journal->Take(server) == vector<string> {reply});
        }

        CHECK(network.Ask(server, "LoadCritterAsync", stranger) == "Accepted");
        CHECK(network.Ask(server, "ClaimRoleAsync", "Market") == "Accepted");
        network.FinishJobs(server);
        vector<string> replies {journal->Take(server)};
        std::ranges::sort(replies);
        CHECK(replies == vector<string> {"Critter Stranger Rejected", "OnCritterPreLoad Stranger", "Role Market Granted"});
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsLoadTheCritterOfAPlayer", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);

        for (const auto& [load_func, is_for_player] : vector<pair<string, string>> {{"LoadCritterOfPlayer", "true"}, {"LoadCritterOfPlayerAsync", "true"}, {"LoadCritter", "false"}, {"LoadCritterAsync", "false"}}) {
            CAPTURE(load_func);
            ident_t guest {network.Make(server, "Guest", "StoreCritter", "shows its papers")};
            (void)network.GetJournal()->Take(server);
            CHECK(network.Ask(server, load_func, guest) == (load_func.ends_with("Async") ? "Accepted" : "Granted, Guest is in"));
            network.FinishJobs(server);
            CHECK(network.Ask(server, "IsCritterOfPlayer", guest) == is_for_player);

            // The first event knows it already
            CHECK(vec_exists(network.GetJournal()->Take(server), strex("Of a player {}", is_for_player).str()));
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// A request that comes while another job works on the part is asked again, and the script hears only the end of it
TEST_CASE("OwnershipScriptsDoNotHearThatAPartIsBusy", "[server][scripting][network]")
{
    constexpr timespan several_tries {std::chrono::milliseconds {25}};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        array<Gate, 3> gates {};
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ptr<ScriptJournal> journal {network.GetJournal()};

        // The part is on its way out as long as the gate is closed
        auto check_request {[&](Gate& gate, auto& leave_event, string_view leave_func, string_view ask_func, auto part, string_view reply) {
            CAPTURE(ask_func);
            DoBeforeScripts(leave_event, [&gate]() { gate.Pass(); });
            (void)journal->Take(server);

            auto leaving {network.Send(server, leave_func, part)};
            REQUIRE(gate.WaitForVisitors(1));
            CHECK(network.Ask(server, ask_func, part) == "Accepted");

            network.WaitForJobAfter(server, several_tries);
            CHECK(journal->Take(server).empty());

            gate.Open();
            CHECK(network.Read(leaving) == "Done");
            REQUIRE(WaitUntil([&]() { return journal->CountMessages(reply) != 0; }));
            network.FinishJobs(server);
            CHECK(journal->TakeLast(server) == reply);
            CHECK(journal->CountMessages(reply) == 1);
        }};

        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(server, "ClaimRole", "Market") == "Granted");
        check_request(gates[0], engine->OnCritterUnload, "UnloadCritter", "LoadCritterAsync", guest, "Critter Guest Granted");
        check_request(gates[1], engine->OnLocationUnload, "UnloadLocation", "LoadLocationAsync", harbor, "Location Harbor Granted");
        check_request(gates[2], engine->OnRoleRelease, "ReleaseRole", "ClaimRoleAsync", string {"Market"}, "Role Market Granted");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsGetNoReplyFromAStoppedServer", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        Gate loading {};
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};

        // Both threads are busy until the stop, so the request does not even begin. The object of its callback goes with the scripts
        network.KeepThread(server);
        (void)journal->Take(server);
        CHECK(network.AskAndKeepThread(server, "AskThroughClerk", guest) == "Accepted");
        network.GetServers()->Stop(server);
        CHECK(journal->Take(server) == vector<string> {"OnFinish", "Clerk goes home"});

        // The request has begun before the stop and ends after it, which is too late for the reply
        ptr<ServerEngine> engine {network.Start(server)};
        (void)journal->Take(server);
        loading.Open();
        DoBeforeScripts(engine->OnCritterPreLoad, [&loading, engine]() {
            loading.Pass();
            WaitForShutdown(engine);
        });
        CHECK(network.Ask(server, "AskThroughClerk", guest) == "Accepted");
        REQUIRE(loading.WaitForVisitors(1));
        network.GetServers()->Stop(server);
        CHECK(journal->Take(server) == vector<string> {"OnCritterPreLoad Guest", "OnCritterInit Guest false", "OnCritterLoad Guest", "OnFinish", "Clerk goes home"});
        CHECK(network.GetServers()->GetOwners().empty());

        // Neither stop has harmed the critter
        network.Start(server);
        CHECK(network.Ask(server, "LoadCritter", guest) == "Granted, Guest is in");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// A request of the start is served after it, so a start that fails takes the callback with it
TEST_CASE("OwnershipScriptsGetNoReplyFromAFailedStart", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        (void)network.Make(server, "Guest", "StoreCritter", "");
        (void)network.Make(server, "Harbor", "MakeHarbor");
        network.GetServers()->Stop(server);
        (void)network.GetJournal()->Take(server);

        network.SetSetting(server, "Ownership.InitSteps", "ask-through-clerk");
        network.SetSetting(server, "Ownership.StartAnswer", "stop");
        CHECK(network.TryStart(server).find("Location startup load script failed") != string::npos);
        CHECK(network.GetJournal()->Take(server) == vector<string> {"OnInit", "AskThroughClerk Accepted", "OnLocationStartupLoad Harbor Harbor true", "OnFinish", "Clerk goes home"});
        CHECK(network.GetServers()->GetOwners().empty());
    }
}

TEST_CASE("OwnershipScriptsEndTheirRepliesBeforeTheStop", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        Gate reply {};
        ScriptedNetwork network {};
        ptr<ScriptJournal> journal {network.GetJournal()};
        ptr<ServerEngine> engine {network.Start(server)};
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        (void)journal->Take(server);

        // The stop waits for a reply that is at work. It still finds everything, but it can't ask for more
        reply.Open();
        DoBeforeScripts(engine->OnRoleClaim, [&reply, engine]() {
            reply.Pass();
            WaitForShutdown(engine);
        });
        CHECK(network.Ask(server, "AskAndWorkInReply", guest) == "Accepted");
        REQUIRE(reply.WaitForVisitors(1));
        network.GetServers()->Stop(server);
        CHECK(journal->Take(server) ==
            vector<string> {
                "OnCritterPreLoad Guest",
                "OnCritterInit Guest false",
                "OnCritterLoad Guest",
                "OnRoleClaim Market held true",
                "ClaimRole Granted",
                "Critter Guest Granted",
                "LoadCritterAsync ScriptException: Server is stopping, the request is not accepted",
                "OnFinish",
            });
        CHECK(network.GetServers()->GetOwners().empty());

        // One that waits for a later time does not go on, and what it holds goes with the scripts
        network.Start(server);
        CHECK(network.Ask(server, "AskThroughSlowClerk", guest) == "Accepted");
        network.FinishJobs(server);
        CHECK(journal->TakeLast(server) == "Clerk waits with Guest");
        network.GetServers()->Stop(server);
        CHECK(journal->Take(server) == vector<string> {"OnFinish", "Clerk goes home"});
        CHECK(network.GetServers()->GetOwners().empty());
    }
}

TEST_CASE("OwnershipScriptsCannotAskInOnFinish", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.SetSetting(server, "Ownership.LastWords", "asks");
        network.Start(server);
        (void)network.Make(server, "Guest", "StoreCritter", "");
        (void)network.GetJournal()->Take(server);
        network.GetServers()->Stop(server);

        // No job answers any more, but whoever waits for the answer itself is still served
        CHECK(network.GetJournal()->Take(server) ==
            vector<string> {
                "OnFinish",
                "LoadCritterAsync ScriptException: Server is stopping, the request is not accepted",
                "LoadLocationAsync ScriptException: Server is stopping, the request is not accepted",
                "ClaimRoleAsync ScriptException: Server is stopping, the request is not accepted",
                "OnCritterPreLoad Guest",
                "OnCritterInit Guest false",
                "OnCritterLoad Guest",
                "LoadCritter Granted, Guest is in",
                "OnRoleClaim Market held true",
                "ClaimRole Granted",
            });
        CHECK(network.GetServers()->GetOwners().empty());
    }
}

TEST_CASE("OwnershipScriptsHearOfAFailedRequestAsRejected", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        (void)network.GetJournal()->Take(server);

        // The claim of such a role throws after the start, on a single server as well
        CHECK(network.Ask(server, "ClaimRole", "World") == "GenericException: Role with shared values is claimed only before OnInit ends, World");
        CHECK(network.Ask(server, "ClaimRoleAsync", "World") == "Accepted");
        network.FinishJobs(server);
        CHECK(network.GetJournal()->Take(server) == vector<string> {"Role World Rejected"});
        CHECK(network.GetJournal()->CountMessages("GenericException: Role with shared values is claimed only before OnInit ends") == 1);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// Two jobs ask for the same parts and roles, for many more at once than the pool has threads
TEST_CASE("OwnershipScriptsAskForMoreThanThePoolHasThreads", "[server][scripting][network]")
{
    constexpr int32_t parts {20};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        vector<string> expected_replies {};

        for (int32_t i {0}; i < parts; i++) {
            (void)network.Make(server, strex("Guest{}", i), "StoreCritter", "");
            ident_t harbor {network.Make(server, strex("Harbor{}", i), "MakeHarbor")};
            CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");

            // One request loads the part, and the other one finds it
            for (string_view reply : {"Granted", "AlreadyLoaded"}) {
                expected_replies.emplace_back(strex("Critter Guest{} {}", i, reply));
                expected_replies.emplace_back(strex("Location Harbor{} {}", i, reply));
                expected_replies.emplace_back(strex("Role Role{} Granted", i));
            }
        }

        std::ranges::sort(expected_replies);
        (void)network.GetJournal()->Take(server);

        vector<string> replies {};
        auto take_replies {[&]() -> size_t {
            vector<string> lines {network.GetJournal()->TakeAnswers(server)};
            replies.insert(replies.end(), lines.begin(), lines.end());
            return replies.size();
        }};

        auto first {network.Send(server, "AskForEverything", parts)};
        auto second {network.Send(server, "AskForEverything", parts)};
        CHECK(network.Read(first) == "Accepted");
        CHECK(network.Read(second) == "Accepted");
        REQUIRE(WaitUntil([&]() { return take_replies() >= expected_replies.size(); }));
        network.FinishJobs(server);
        (void)take_replies();

        std::ranges::sort(replies);
        CHECK(replies == expected_replies);
        CHECK(engine->EntityMngr.GetCrittersCount() == numeric_cast<size_t>(parts));
        CHECK(engine->EntityMngr.GetLocationsCount() == numeric_cast<size_t>(parts));
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsUseTheirCallbacksFreely", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");

        auto unload_guest {[&]() {
            CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
            (void)journal->Take(server);
        }};

        // A request inside of a callback
        CHECK(network.Ask(server, "AskInTurn", guest) == "Accepted");
        REQUIRE(WaitUntil([&]() { return journal->CountMessages("Role Market Granted") != 0; }));
        CHECK(journal->TakeAnswers(server) == vector<string> {"Critter Guest Granted", "Location Harbor Granted", "Role Market Granted"});
        unload_guest();

        // Nobody but the callback knows this object, so after the reply it is garbage
        CHECK(network.Ask(server, "AskThroughClerk", guest) == "Accepted");
        network.FinishJobs(server);
        CHECK(network.Ask(server, "CollectGarbage") == "Done");
        CHECK(journal->TakeAnswers(server) == vector<string> {"Clerk gets Guest Granted", "Clerk goes home"});
        CHECK(network.Ask(server, "AskForRoleThroughClerk", "Market") == "Accepted");
        network.FinishJobs(server);
        CHECK(network.Ask(server, "CollectGarbage") == "Done");
        CHECK(journal->TakeAnswers(server) == vector<string> {"Clerk gets Market Granted", "Clerk goes home"});
        unload_guest();

        // A callback that throws is one line in the log and nothing more
        CHECK(network.Ask(server, "AskAndFailInReply", guest) == "Accepted");
        network.FinishJobs(server);
        CHECK(journal->TakeAnswers(server) == vector<string> {"Critter Guest Granted"});
        CHECK(journal->CountMessages("ScriptException: This reply is not welcome") == 1);
        CHECK(network.Ask(server, "LoadCritter", guest) == "AlreadyLoaded");
        unload_guest();

        CHECK(network.Ask(server, "AskAndWaitInReply", guest) == "Accepted");
        REQUIRE(WaitUntil([&]() { return journal->CountMessages("Critter Guest Granted") == 3; }));
        CHECK(journal->TakeAnswers(server) == vector<string> {"Critter Guest Granted"});
        unload_guest();

        // Without a callback the part comes all the same
        CHECK(network.Ask(server, "AskWithoutCallback", guest) == "Accepted");
        network.FinishJobs(server);
        CHECK(journal->TakeAnswers(server).empty());
        CHECK(network.Ask(server, "LoadCritter", guest) == "AlreadyLoaded");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsSeeTheSameEventsOnEveryServer", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.SetSetting(server, "Ownership.InitSteps", "World, Market");
        ptr<ServerEngine> engine {network.Start(server)};
        ptr<ScriptJournal> journal {network.GetJournal()};
        CHECK(journal->Take(server) == vector<string> {"OnInit", "ClaimRole World Granted", "ClaimRole Market Granted", "OnGenerateWorld", "OnStart", "OnRoleClaim World held true", "OnRoleClaim Market held true"});

        ident_t harbor {network.Make(server, "OldHarbor", "MakeHarbor")};
        (void)network.Make(server, "Quay", "FindMap", harbor);
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        (void)network.Make(server, "Smith", "AddSailor", harbor);
        (void)network.Make(server, "Rope", "GiveRope", sailor);
        (void)network.Make(server, "Crate", "AddCrate", harbor);
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        ident_t traveller {network.Make(server, "Traveller", "MakeCritter")};
        (void)journal->Take(server);

        vector<string> restored {
            "OnCritterPreLoad Sailor",
            "OnCritterPreLoad Smith",
            "OnLocationInit OldHarbor false",
            "OnMapInit Quay false",
            "OnCritterInit Sailor false",
            "OnItemInit Rope false",
            "OnCritterInit Smith false",
            "OnItemInit Crate false",
        };

        // At run time. Nothing is finished, and only the location and separate critters hear that they are loaded
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(journal->Take(server) == vector<string> {"OnLocationUnload OldHarbor", "OnCritterUnload Sailor", "OnCritterUnload Smith"});
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, OldHarbor is in");
        vector<string> loaded {restored};
        loaded.emplace_back("OnLocationLoad OldHarbor");
        CHECK(journal->Take(server) == loaded);
        CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
        CHECK(network.Ask(server, "LoadCritter", guest) == "Granted, Guest is in");
        CHECK(journal->Take(server) == vector<string> {"OnCritterUnload Guest", "OnCritterPreLoad Guest", "OnCritterInit Guest false", "OnCritterLoad Guest"});

        // A clean stop neither unloads the parts nor releases the roles as far as scripts can see
        network.GetServers()->Stop(server);
        CHECK(journal->Take(server) == vector<string> {"OnFinish"});

        // At the start. Separate critters stay in the database
        vector<string> started {"OnInit", "ClaimRole World Granted", "ClaimRole Market Granted", "OnLocationStartupLoad OldHarbor Harbor true"};
        started.insert(started.end(), restored.begin(), restored.end());
        started.insert(started.end(), {"OnStart", "OnRoleClaim World held true", "OnRoleClaim Market held true"});
        engine = network.Start(server);
        CHECK(journal->Take(server) == started);
        CHECK(engine->EntityMngr.GetEntitiesCount() == 6);
        CHECK(network.Ask(server, "LoadCritter", traveller) == "Granted, Traveller is in");
        network.GetServers()->Stop(server);
        (void)journal->Take(server);

        // A location that is left at the start comes later like any other
        network.SetSetting(server, "Ownership.StartAnswer", "leave");
        network.SetSetting(server, "Ownership.InitSteps", "");
        engine = network.Start(server);
        CHECK(journal->Take(server) == vector<string> {"OnInit", "OnLocationStartupLoad OldHarbor Harbor true", "OnStart"});
        CHECK(engine->EntityMngr.GetEntitiesCount() == 0);
        CHECK(network.Ask(server, "LoadCritter", sailor) == "Rejected");
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, OldHarbor is in");
        CHECK(journal->Take(server) == loaded);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsDecideWhatTheStartLoads", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t first {network.Make(server, "First", "MakeHarbor")};
        ident_t second {network.Make(server, "Second", "MakeHarbor")};
        network.GetServers()->Stop(server);
        (void)journal->Take(server);

        // Whatever makes the answer doubtful stops the start at the first location, and nothing has happened to any of them
        for (string_view answer : {"stop", "fail", "fail without a result"}) {
            CAPTURE(answer);
            network.SetSetting(server, "Ownership.StartAnswer", answer);
            string log {network.TryStart(server)};
            CHECK(log.find("Location startup load script failed") != string::npos);
            CHECK(journal->Take(server) == vector<string> {"OnInit", "OnLocationStartupLoad First Harbor true", "OnFinish"});
            CHECK(network.GetServers()->GetOwners().empty());
        }

        network.SetSetting(server, "Ownership.StartAnswer", "leave");
        ptr<ServerEngine> engine {network.Start(server)};
        CHECK(engine->EntityMngr.GetLocationsCount() == 0);
        CHECK(network.GetServers()->GetOwners().empty());
        CHECK(journal->CountMessages(server.empty() ? "Left 2 locations in the database" : "Left 2 locations in the database, 0 belong to other nodes") == 1);
        network.GetServers()->Stop(server);

        network.SetSetting(server, "Ownership.StartAnswer", "");
        engine = network.Start(server);
        CHECK(engine->EntityMngr.GetLocationsCount() == 2);
        CHECK(network.Ask(server, "LoadLocation", first) == "AlreadyLoaded");
        CHECK(network.Ask(server, "LoadLocation", second) == "AlreadyLoaded");

        // The init event has the last word: what it sends away is gone when the world starts
        CHECK(network.Ask(server, "SetLocationHabit", first, "is unloaded in its init") == "Done");
        CHECK(network.Ask(server, "SetLocationHabit", second, "is destroyed in its init") == "Done");
        network.GetServers()->Stop(server);
        engine = network.Start(server);
        CHECK(engine->EntityMngr.GetLocationsCount() == 0);
        engine->DbStorage.WaitCommitChanges();
        CHECK(network.GetServers()->GetIds("Locations") == vector<ident_t> {first});
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// Nobody knows whose location it is before the claim, so the question comes all the same
TEST_CASE("OwnershipScriptsStartBesideTheOwnerOfALocation", "[server][scripting][network]")
{
    ScriptedNetwork network {};
    ptr<ScriptJournal> journal {network.GetJournal()};
    ptr<ServerEngine> alpha {network.Start("Alpha")};
    ident_t harbor {network.Make("Alpha", "Harbor", "MakeHarbor")};
    REQUIRE(WaitForRest(alpha));

    network.Start("Beta");
    CHECK(journal->Take("Beta") == vector<string> {"OnInit", "OnLocationStartupLoad Harbor Harbor true", "OnStart"});
    CHECK(journal->CountMessages("Left 1 locations in the database, 1 belong to other nodes") == 1);
    CHECK(network.Restart("Beta", {{"Ownership.StartAnswer", "load"}}) == vector<string> {"OnInit", "OnLocationStartupLoad Harbor Harbor true", "LoadLocation OtherNode", "OnStart"});
    CHECK(network.GetServers()->GetPartOwner(harbor) == "Alpha");
    CHECK(network.GetServers()->FindOwnershipFaults() == "");
}

// The handler of the question can work with the location at once, and the start goes on with what has become of it
TEST_CASE("OwnershipScriptsWorkWithWhatTheStartAsksAbout", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        (void)network.Make(server, "Quay", "FindMap", harbor);

        vector<string> loaded {
            "OnInit",
            "OnLocationStartupLoad Harbor Harbor true",
            "OnLocationInit Harbor false",
            "OnMapInit Quay false",
            "OnLocationLoad Harbor",
            "LoadLocation Granted, Harbor is in",
        };
        auto loaded_and {[&loaded](vector<string> rest) -> vector<string> {
            rest.insert(rest.begin(), loaded.begin(), loaded.end());
            return rest;
        }};

        // The handler has loaded it itself and says no to the server, which does not make it a location that is left
        CHECK(network.Restart(server, {{"Ownership.StartAnswer", "load"}}) == loaded_and({"OnStart"}));
        CHECK(journal->CountMessages("in the database") == 0);
        CHECK(network.Ask(server, "LoadLocation", harbor) == "AlreadyLoaded");

        // The server loads the last state, not the one that it has read before the question
        CHECK(network.Restart(server, {{"Ownership.StartAnswer", "load and change"}}) == loaded_and({"OnLocationUnload Harbor", "OnLocationInit Harbor false", "OnMapInit Quay false", "OnStart"}));
        CHECK(network.Ask(server, "ReadHabits", harbor) == "Has a new pier");

        // Nobody misses what the handler has destroyed
        CHECK(network.Restart(server, {{"Ownership.StartAnswer", "load and destroy"}}) == loaded_and({"OnLocationFinish Harbor", "OnMapFinish Quay", "OnStart"}));
        CHECK(network.Ask(server, "LoadLocation", harbor) == "NotFound");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

#if FO_DATABASE_SQLITE
// It is the whole world of the server that has made it, so there is nothing to choose
TEST_CASE("OwnershipScriptsAreNotAskedAboutASnapshot", "[server][scripting][network]")
{
    ScriptedNetwork network {};
    ptr<ScriptJournal> journal {network.GetJournal()};
    ptr<GlobalSettings> settings {network.GetServers()->GetSettings(SINGLE_SERVER)};
    string storage_dir {strex(network.GetServers()->GetDirectory(SINGLE_SERVER)).combine_path("Storage").str()};
    BakerTests::OverrideSetting(settings->Server.DbStorage, strex("SQLite {}/Source", storage_dir).str());

    ptr<ServerEngine> source {network.Start(SINGLE_SERVER)};
    ident_t harbor {network.Make(SINGLE_SERVER, "Harbor", "MakeHarbor")};
    (void)network.Make(SINGLE_SERVER, "Quay", "FindMap", harbor);
    auto snapshot {source->CreateSnapshot(WAIT_LIMIT)};
    REQUIRE(snapshot.State);
    network.GetServers()->Stop(SINGLE_SERVER);
    (void)journal->Take(SINGLE_SERVER);

    // This answer would leave the harbor in the database
    network.SetSetting(SINGLE_SERVER, "Ownership.StartAnswer", "leave");
    BakerTests::OverrideSetting(settings->Server.DbStorage, strex("SQLite {}/Restored", storage_dir).str());
    auto restored {safe_alloc::make_refcounted<ServerEngine>(settings, ScriptedNetwork::MakeFiles(), ServerSnapshotRestore {std::move(*snapshot.State), std::move(snapshot.Payload)})};
    auto shutdown {scope_exit([&restored]() noexcept { safe_call([&restored]() { restored->Shutdown(); }); })};
    string startup_error {WaitForServerStart(restored)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    CHECK(journal->Take(SINGLE_SERVER) == vector<string> {"OnInit", "OnLocationInit Harbor false", "OnMapInit Quay false", "OnStart"});
}
#endif

// It has always stopped the start, and the question of the start is the way around it
TEST_CASE("OwnershipScriptsStartWithoutABrokenLocation", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        CHECK(network.Ask(server, "SetLocationInitScript", harbor, "Ownership::NoSuchFunction") == "Done");
        network.GetServers()->Stop(server);

        CHECK(network.TryStart(server).find("Init function not found or has a mismatched signature") != string::npos);
        CHECK(network.GetServers()->GetOwners().empty());

        network.SetSetting(server, "Ownership.StartAnswer", "leave");
        ptr<ServerEngine> engine {network.Start(server)};
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Rejected");
        CHECK(engine->EntityMngr.GetLocationsCount() == 0);
        CHECK(network.GetServers()->GetIds("Locations") == vector<ident_t> {harbor});
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// What a script loads or creates before the server restores the world is a part of this world: nobody is asked about it, and it gets its init once
TEST_CASE("OwnershipScriptsLoadPartsWhileTheServerStarts", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};
        (void)network.Make(server, "Keeper", "MakeCritter");
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        (void)network.Make(server, "Quay", "FindMap", harbor);
        (void)network.Make(server, "Sailor", "AddSailor", harbor);

        CHECK(network.Restart(server, {{"Ownership.ModuleSteps", "load-location"}}) ==
            vector<string> {
                "OnCritterPreLoad Sailor",
                "OnLocationInit Harbor false",
                "OnMapInit Quay false",
                "OnCritterInit Sailor false",
                "OnLocationLoad Harbor",
                "LoadLocation Granted, Harbor is in",
                "OnInit",
                "OnStart",
            });

        CHECK(network.Restart(server, {{"Ownership.InitSteps", "load-critter, load-location"}}) ==
            vector<string> {
                "OnInit",
                "OnCritterPreLoad Keeper",
                "OnCritterInit Keeper false",
                "OnCritterLoad Keeper",
                "LoadCritter Granted, Keeper is in",
                "OnCritterPreLoad Sailor",
                "OnLocationInit Harbor false",
                "OnMapInit Quay false",
                "OnCritterInit Sailor false",
                "OnLocationLoad Harbor",
                "LoadLocation Granted, Harbor is in",
                "OnStart",
            });

        // What a script has sent away again is asked about like everything else that is not in memory
        CHECK(network.Restart(server, {{"Ownership.InitSteps", "load-location, unload-location"}}) ==
            vector<string> {
                "OnInit",
                "OnCritterPreLoad Sailor",
                "OnLocationInit Harbor false",
                "OnMapInit Quay false",
                "OnCritterInit Sailor false",
                "OnLocationLoad Harbor",
                "LoadLocation Granted, Harbor is in",
                "OnLocationUnload Harbor",
                "OnCritterUnload Sailor",
                "UnloadLocation Done",
                "OnLocationStartupLoad Harbor Harbor true",
                "OnCritterPreLoad Sailor",
                "OnLocationInit Harbor false",
                "OnMapInit Quay false",
                "OnCritterInit Sailor false",
                "OnStart",
            });
        CHECK(network.GetServers()->GetPartOwner(harbor) == server);
        CHECK(network.Ask(server, "SetLocationHabit", harbor, "calls its keeper") == "Done");

        // The init event of a location that the server itself loads can bring a critter as well
        CHECK(network.Restart(server, {}) ==
            vector<string> {
                "OnInit",
                "OnLocationStartupLoad Harbor Harbor true",
                "OnCritterPreLoad Sailor",
                "OnLocationInit Harbor false",
                "OnCritterPreLoad Keeper",
                "OnCritterInit Keeper false",
                "OnCritterLoad Keeper",
                "LoadCritter Granted, Keeper is in",
                "OnMapInit Quay false",
                "OnCritterInit Sailor false",
                "OnStart",
            });
        CHECK(network.Ask(server, "SetLocationHabit", harbor, "") == "Done");

        // In OnStart the world is ready, and whatever the start has left in the database can come
        CHECK(network.Restart(server, {{"Ownership.StartAnswer", "leave"}, {"Ownership.StartSteps", "load-critter, load-location"}}) ==
            vector<string> {
                "OnInit",
                "OnLocationStartupLoad Harbor Harbor true",
                "OnStart",
                "OnCritterPreLoad Keeper",
                "OnCritterInit Keeper false",
                "OnCritterLoad Keeper",
                "LoadCritter Granted, Keeper is in",
                "OnCritterPreLoad Sailor",
                "OnLocationInit Harbor false",
                "OnMapInit Quay false",
                "OnCritterInit Sailor false",
                "OnLocationLoad Harbor",
                "LoadLocation Granted, Harbor is in",
            });
        CHECK(network.GetServers()->GetPartOwner(harbor) == server);

        // The form that calls back waits for the end of the start, however early it is called
        (void)network.Restart(server, {{"Ownership.StartAnswer", "leave"}, {"Ownership.ModuleSteps", "load-location-later"}});
        network.FinishJobs(server);
        CHECK(journal->CountMessages("LoadLocationAsync Accepted") == 1);
        CHECK(journal->CountMessages("Location Harbor Granted") == 1);

        (void)network.Restart(server, {{"Ownership.InitSteps", "make-location"}});
        CHECK(network.GetServers()->GetEngine(server)->EntityMngr.GetLocationsCount() == 2);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// A handler without a result can refuse nothing, so its fault is a report in the log, and the server goes on
TEST_CASE("OwnershipScriptsFailInTheirEventsWithoutHarm", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ScriptJournal> journal {network.GetJournal()};
        string_view habit {"fails in every event"};
        ptr<ServerEngine> engine {network.Start(server)};
        auto take_faults {[&, faults = int32_t {}]() mutable -> int32_t {
            int32_t old_faults {std::exchange(faults, journal->CountMessages("ScriptException: This handler never works"))};
            return faults - old_faults;
        }};

        CHECK(network.Ask(server, "ClaimRole", habit) == "Granted");
        CHECK(network.Ask(server, "HasRole", habit) == "Held");
        CHECK(network.Ask(server, "ReleaseRole", habit) == "Done");
        CHECK(network.Ask(server, "HasRole", habit) == "Not held");
        CHECK(take_faults() == 2);

        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        CHECK(network.Ask(server, "SetLocationHabit", harbor, habit) == "Done");
        CHECK(network.Ask(server, "SetCritterHabit", sailor, habit) == "Done");
        CHECK(network.Ask(server, "SetCritterHabit", guest, habit) == "Done");

        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
        CHECK(engine->EntityMngr.GetEntitiesCount() == 0);
        CHECK(take_faults() == 3);

        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
        CHECK(network.Ask(server, "LoadCritter", guest) == "Granted, Guest is in");
        CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");
        CHECK(take_faults() == 5);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsUnloadOnlyWhatMayGo", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        (void)journal->Take(server);

        // A refusal leaves the location at its work: no script hears of the try, and nothing has left
        auto check_refusal {[&](ident_t location, string_view func_name, string_view reason) {
            CAPTURE(reason);
            size_t count {engine->EntityMngr.GetEntitiesCount()};
            CHECK(network.Ask(server, func_name, location).starts_with(reason));
            CHECK(journal->Take(server).empty());
            CHECK(engine->EntityMngr.GetEntitiesCount() == count);
            CHECK(network.Ask(server, "LoadLocation", location) == "AlreadyLoaded");
        }};

        check_refusal(harbor, "UnloadLocationWithoutCover", "ScriptException: Entity access without sync");
        ident_t shelter {network.Make(server, "Shelter", "MakeTemporaryHarbor")};
        (void)journal->Take(server);
        check_refusal(shelter, "UnloadLocation", "GenericException: Location is not persistent, destroy it instead, Shelter");
        CHECK(network.Ask(server, "DestroyLocation", shelter) == "Done");

        // A critter on a map changes the map as well
        ident_t traveller {network.Make(server, "Traveller", "MakeCritter")};
        CHECK(network.Ask(server, "UnloadCritterWithoutCover", traveller).starts_with("ScriptException: Entity access without sync"));
        CHECK(network.Ask(server, "UnloadCritter", sailor).starts_with("ScriptException: Entity access without sync"));
        CHECK(network.Ask(server, "LoadCritter", traveller) == "AlreadyLoaded");
        CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");

        // An offline player would find neither the place nor the critter
        ident_t guest {network.Make(server, "Guest", "AddGuest", harbor)};
        (void)journal->Take(server);
        check_refusal(harbor, "UnloadLocation", "GenericException: Location has a critter of a player, Harbor, Guest");
        CHECK(network.Ask(server, "TakeOut", guest, harbor) == "Done");
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");

        // While something of it is on its way in or out
        CHECK(network.Ask(server, "SetLocationHabit", harbor, "asks to go") == "Done");
        (void)journal->Take(server);
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        CHECK(journal->Take(server) == vector<string> {"OnLocationUnload Harbor", "UnloadLocation GenericException: Location is being destroyed or unloaded, Harbor", "OnCritterUnload Sailor"});
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");

        CHECK(network.Ask(server, "SetCritterHabit", sailor, "sends its location away") == "Done");
        CHECK(network.Ask(server, "SetLocationHabit", harbor, "") == "Done");
        CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
        (void)journal->Take(server);
        CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
        CHECK(vec_exists(journal->Take(server), "UnloadLocation GenericException: Location is not initialized yet, Harbor"));
        CHECK(network.Ask(server, "DestroyCritter", sailor, harbor) == "Done");
        CHECK(journal->Take(server) == vector<string> {"OnCritterFinish Sailor", "UnloadLocation GenericException: Location has content that is being destroyed, Harbor, Critter, Sailor"});

        CHECK(network.Ask(server, "SetLocationHabit", harbor, "asks to go") == "Done");
        CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");
        CHECK(vec_exists(journal->Take(server), "UnloadLocation GenericException: Location is being destroyed or unloaded, Harbor"));
        CHECK(network.Ask(server, "LoadLocation", harbor) == "NotFound");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// An NPC that is unloaded without its location is a part of its own from then on, until a script brings it back to its place
TEST_CASE("OwnershipScriptsUnloadACritterFromAMap", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        auto reload_harbor {[&]() {
            CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
            CHECK(engine->EntityMngr.GetCrittersCount() == 0); // Whoever belongs to it leaves with it
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
        }};

        CHECK(network.Ask(server, "UnloadCritterOnMap", sailor, harbor) == "Done");
        CHECK(network.Ask(server, "LoadCritterOntoMap", sailor, harbor) == "Sailor is in");
        reload_harbor();
        CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");

        CHECK(network.Ask(server, "UnloadCritterOnMap", sailor, harbor) == "Done");
        reload_harbor();
        CHECK(engine->EntityMngr.GetCrittersCount() == 0);
        CHECK(network.Ask(server, "LoadCritter", sailor) == "Granted, Sailor is in");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// The record of an older server does not say that its critter lives on without a map
TEST_CASE("OwnershipScriptsKeepACritterWithAnOldRecord", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t guest {network.Make(server, "Guest", "StoreCritter", "")};
        REQUIRE(WaitForRest(engine));

        AnyData::Document record {network.GetServers()->GetRecord("Critters", guest)};
        REQUIRE(record.Contains("ExplicitlyPersistent"));
        record.Erase("ExplicitlyPersistent");
        network.GetServers()->EraseRecord("Critters", guest);
        network.GetServers()->PutRecord("Critters", guest, record);

        CHECK(network.Ask(server, "LoadCritter", guest) == "Granted, Guest is in");
        CHECK(network.Ask(server, "TakeIn", guest, harbor) == "Done");
        CHECK(network.Ask(server, "TakeOut", guest, harbor) == "Done");
        CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
        CHECK(network.Ask(server, "LoadCritter", guest) == "Granted, Guest is in");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsChangeWhatIsOnItsWayOut", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ptr<ScriptJournal> journal {network.GetJournal()};

        auto unload_harbor {[&](string_view habit, string_view sailor_habit) -> pair<ident_t, ident_t> {
            ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
            ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
            CHECK(network.Ask(server, "SetLocationHabit", harbor, habit) == "Done");
            CHECK(network.Ask(server, "SetCritterHabit", sailor, sailor_habit) == "Done");
            (void)journal->Take(server);
            CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
            return {harbor, sailor};
        }};

        // The last changes are saved
        {
            auto [harbor, sailor] {unload_harbor("leaves a note", "leaves a note")};
            CHECK(engine->EntityMngr.GetEntitiesCount() == 0);
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
            CHECK(network.Ask(server, "ReadHabits", harbor) == "Location was here, Critter was here");
            CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");

            ident_t guest {network.Make(server, "Guest", "MakeCritter")};
            CHECK(network.Ask(server, "SetCritterHabit", guest, "leaves a note") == "Done");
            CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
            CHECK(network.Ask(server, "LoadCritter", guest) == "Granted, Guest is in");
            CHECK(network.Ask(server, "ReadCritterHabit", guest) == "Critter was here");
            CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
        }

        // It is too late to destroy the location, which stays in the database
        {
            auto [harbor, sailor] {unload_harbor("is destroyed on its way out", "")};
            CHECK(journal->Take(server) == vector<string> {"OnLocationUnload Harbor", "Destroyed false", "OnCritterUnload Sailor"});
            CHECK(engine->EntityMngr.GetEntitiesCount() == 0);
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
            CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");
            CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");
        }

        // Nobody gets in any more
        {
            auto [harbor, sailor] {unload_harbor("lets somebody in", "")};
            CHECK(journal->TakeAnswers(server) ==
                vector<string> {
                    "Guest: VerificationException: Cannot transfer a critter to a map that is being destroyed",
                    "Critter: ScriptException: Cannot add a critter to a map that is being destroyed",
                    "Item: ScriptException: Cannot add an item to a map that is being destroyed",
                    "Map: ScriptException: Cannot add a map to a location that is being destroyed",
                });
            CHECK(engine->EntityMngr.GetEntitiesCount() == 1); // The guest is outside and stays there for the next cases
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
            CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");
            CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");
        }

        // Whoever is taken out in the event of the location stays in the game, and the location comes back without it
        {
            auto [harbor, sailor] {unload_harbor("keeps its critters here", "")};
            CHECK(journal->Take(server) == vector<string> {"OnLocationUnload Harbor"});
            CHECK(engine->EntityMngr.GetLocationsCount() == 0);
            CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
            CHECK_FALSE(vec_exists(journal->Take(server), "OnCritterPreLoad Sailor"));
            CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");
        }

        // Whoever is destroyed there does not come back
        {
            auto [harbor, sailor] {unload_harbor("dismisses its critters", "")};
            CHECK(journal->Take(server) == vector<string> {"OnLocationUnload Harbor", "OnCritterFinish Sailor"});
            CHECK(network.Ask(server, "LoadCritter", sailor) == "NotFound");
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
            CHECK_FALSE(vec_exists(journal->Take(server), "OnCritterPreLoad Sailor"));
            CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");
        }

        // In its own event a critter goes with its location, there is no other way
        {
            auto [harbor, sailor] {unload_harbor("", "jumps off")};
            CHECK(journal->Take(server) == vector<string> {"OnLocationUnload Harbor", "OnCritterUnload Sailor", "Jump: ScriptException: Transfers locked"});
            CHECK_FALSE(engine->EntityMngr.GetCritter(sailor));
            CHECK(network.Ask(server, "LoadLocation", harbor) == "Granted, Harbor is in");
            CHECK(network.Ask(server, "LoadCritter", sailor) == "AlreadyLoaded");
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// A handler may cover other entities for its own work, and the server goes on with what it has covered itself
TEST_CASE("OwnershipScriptsLookAroundDuringALoad", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ServerEngine> engine {network.Start(server)};
        ptr<ScriptJournal> journal {network.GetJournal()};
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t sailor {network.Make(server, "Sailor", "AddSailor", harbor)};
        (void)network.Make(server, "Traveller", "MakeCritter");
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        CHECK(network.Ask(server, "SetLocationHabit", harbor, "looks around") == "Done");
        CHECK(network.Ask(server, "SetCritterHabit", sailor, "looks around") == "Done");
        CHECK(network.Ask(server, "SetCritterHabit", guest, "looks around") == "Done");
        size_t count {engine->EntityMngr.GetEntitiesCount()};

        for (const auto& [unload_func, load_func, id, answer] : vector<tuple<string, string, ident_t, string>> {
                 {"UnloadLocation", "LoadLocation", harbor, "Granted, Harbor is in"},
                 {"UnloadCritter", "LoadCritter", guest, "Granted, Guest is in"},
             }) {
            CAPTURE(load_func);
            (void)journal->Take(server);
            CHECK(network.Ask(server, unload_func, id) == "Done");
            CHECK(vec_exists(journal->Take(server), "Sees Traveller"));
            CHECK(engine->EntityMngr.GetEntitiesCount() < count);
            CHECK(network.Ask(server, load_func, id) == answer);
            CHECK(vec_exists(journal->Take(server), "Sees Traveller"));
            CHECK(engine->EntityMngr.GetEntitiesCount() == count);
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsKeepTheirCoverDuringALoad", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
        ident_t shelter {network.Make(server, "Shelter", "MakeHarbor")};
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};

        // Handlers that cover other entities change nothing for the caller
        for (string_view habit : {"", "looks around"}) {
            CAPTURE(habit);
            CHECK(network.Ask(server, "SetLocationHabit", shelter, habit) == "Done");
            CHECK(network.Ask(server, "SetCritterHabit", guest, habit) == "Done");
            CHECK(network.Ask(server, "UnloadLocation", shelter) == "Done");
            CHECK(network.Ask(server, "UnloadCritter", guest) == "Done");
            CHECK(network.Ask(server, "LoadBesideHarbor", harbor, guest, shelter) == "Granted, Guest is in; Granted, Shelter is in; Harbor is in");
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

// Its init script fails, and it can't leave the memory again, because its init event has let the critter of a player in
TEST_CASE("OwnershipScriptsHearOfALocationThatCanNotLeave", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.Start(server);
        ptr<ScriptJournal> journal {network.GetJournal()};

        for (string_view load_func : {"LoadLocation", "LoadLocationAsync"}) {
            CAPTURE(load_func);
            ident_t harbor {network.Make(server, "Harbor", "MakeHarbor")};
            CHECK(network.Ask(server, "SetLocationHabit", harbor, "lets a guest in") == "Done");
            CHECK(network.Ask(server, "SetLocationInitScript", harbor, "Ownership::NoSuchFunction") == "Done");
            CHECK(network.Ask(server, "UnloadLocation", harbor) == "Done");
            (void)journal->Take(server);
            string answer {network.Ask(server, load_func, harbor)};

            if (load_func == "LoadLocation") {
                CHECK(answer.starts_with("GenericException: Location has a critter of a player, Harbor, "));
            }
            else {
                network.FinishJobs(server);
                CHECK(journal->TakeLast(server) == "Location Harbor Rejected");
            }

            // The project finds it in memory and can clear it
            CHECK(network.Ask(server, "LoadLocation", harbor) == "AlreadyLoaded");
            CHECK(network.Ask(server, "DestroyLocation", harbor) == "Done");
        }

        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsDoNotWriteTheRecordsOfTheNetwork", "[server][scripting][network]")
{
    constexpr int32_t writing_methods {16};

    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.SetSetting(server, "Ownership.InitSteps", "World, Market");
        ptr<ServerEngine> engine {network.Start(server)};
        ident_t guest {network.Make(server, "Guest", "MakeCritter")};
        REQUIRE(WaitForRest(engine));

        // Whoever adds a method has to decide whether it may write here
        set<string> methods {};

        for (const MethodDesc& method : engine->GetEntityType(engine->Hashes.to_hashed_string("Game")).Methods) {
            if (method.Name.starts_with("Db")) {
                methods.emplace(method.Name);
            }
        }

        CHECK(methods ==
            set<string> {
                "DbTryInsertRecord",
                "DbCompareExchangeRecordString",
                "DbInsertRecord",
                "DbUpdateRecordString",
                "DbUpdateRecordInt64",
                "DbUpdateRecordFloat64",
                "DbUpdateRecordBool",
                "DbRemoveRecord",
                "DbGetAllRecordIds",
                "DbGetAllRecordKeys",
                "DbGetPlayerData",
                "DbGetRecord",
                "DbHasEntity",
                "DbHasRecord",
            });

        for (const auto& [collection, key] : vector<pair<string, string>> {{"NetworkState", "Network"}, {"NetworkParts", "Guest"}, {"NetworkRoles", "Market"}, {"NetworkCounters", "EntityIds"}}) {
            CAPTURE(collection);
            string records {network.Ask(server, "ReadRecords", collection)};

            // A single server keeps its ownership in memory, only the counters are the same in both worlds
            if (server.empty() && collection != "NetworkCounters") {
                CHECK(records == strex("DataBaseException: Unknown database collection, {}", collection).str());
            }
            else {
                CHECK(records.find(strex("{} true, ", key)) != string::npos);
            }

            for (int32_t method {0}; method < writing_methods; method++) {
                CAPTURE(method);
                CHECK(network.Ask(server, "WriteRecord", collection, method, guest, key) == strex("ScriptException: Collection belongs to the server network, {}", collection).str());
                CHECK(network.Ask(server, "WriteRecord", "", method, guest, key) == "ScriptException: Collection name arg is empty");
            }

            engine->DbStorage.WaitCommitChanges();
            CHECK(network.Ask(server, "ReadRecords", collection) == records);
        }

        CHECK(network.Ask(server, "WriteRecord", "Game", writing_methods, guest, "") == "Unknown method");

        // A migration may correct the values of Game wherever they are
        constexpr int32_t update_by_id {6};
        constexpr int32_t update_by_key {7};
        CHECK(network.Ask(server, "WriteRecord", "Game", update_by_id, ident_t {1}, "") == "Done");
        engine->DbStorage.WaitCommitChanges();
        CHECK(network.GetServers()->GetRecord("Game", ident_t {1}).Contains("Note"));

        if (!server.empty()) {
            for (const auto& [collection, key] : vector<pair<string, string>> {{"NetworkNodeValues", string {server}}, {"NetworkRoleValues", "World"}}) {
                CAPTURE(collection);
                CHECK(network.Ask(server, "WriteRecord", collection, update_by_key, ident_t {}, key) == "Done");
                engine->DbStorage.WaitCommitChanges();
                CHECK(network.GetServers()->GetRecord(collection, key).Contains("Note"));
            }
        }
    }
}

// What belongs to a role is there where the role is. A single server needs no role for it
TEST_CASE("OwnershipScriptsReachTheValuesOfARoleOnlyWithIt", "[server][scripting][network]")
{
    struct Access
    {
        string_view Way {};
        string_view Answer {};
        string_view ValueName {};
    };

    constexpr array<Access, 8> accesses {{
        {.Way = "read", .Answer = "0", .ValueName = "DayNumber"},
        {.Way = "write", .Answer = "Done", .ValueName = "DayNumber"},
        {.Way = "read by name", .Answer = "1", .ValueName = "DayNumber"},
        {.Way = "write by name", .Answer = "Done", .ValueName = "DayNumber"},
        {.Way = "look for routes", .Answer = "false", .ValueName = "TradeRouteIds"},
        {.Way = "take routes", .Answer = "0", .ValueName = "TradeRouteIds"},
        {.Way = "add a route", .Answer = "Done", .ValueName = "TradeRouteIds"},
        {.Way = "count routes", .Answer = "1", .ValueName = "TradeRouteIds"},
    }};

    ScriptedNetwork single {};
    single.Start(SINGLE_SERVER);
    ScriptedNetwork network {};
    network.SetSetting("Alpha", "Ownership.InitSteps", "look, World, look");
    network.Start("Alpha");
    ptr<ServerEngine> beta {network.Start("Beta")};
    size_t beta_entities {beta->EntityMngr.GetEntitiesCount()};
    CHECK(network.GetJournal()->CountMessages("Shared values of role World are not available on this node") == 1);

    // Open from the claim on, also for the rest of OnInit
    string closed_day {"PropertiesException: Shared value is available only on the node that holds its role, DayNumber, World"};
    vector<string> start {network.GetJournal()->Take("Alpha")};
    REQUIRE(start.size() > 3);
    CHECK(start[1] == strex("Day {}", closed_day).str());
    CHECK(start[2] == "ClaimRole World Granted");
    CHECK(start[3] == "Day 0");

    for (const auto& [way, answer, value_name] : accesses) {
        CAPTURE(way);
        CHECK(network.Ask("Beta", "UseValue", way) == strex("PropertiesException: Shared value is available only on the node that holds its role, {}, World", value_name).str());
        CHECK(network.Ask("Alpha", "UseValue", way) == answer);
        CHECK(single.Ask(SINGLE_SERVER, "UseValue", way) == answer);
    }

    // The refusals have made nothing, and what belongs to the node itself is always open
    CHECK(beta->EntityMngr.GetEntitiesCount() == beta_entities);
    CHECK(network.Ask("Beta", "CountVisit") == "1");
    CHECK(network.Ask("Beta", "CountVisit") == "2");
    CHECK(network.Ask("Alpha", "CountVisit") == "1");

    // The values and the held entities go where the role goes
    network.GetServers()->Stop("Alpha");
    network.GetServers()->Stop("Beta");
    network.SetSetting("Alpha", "Ownership.InitSteps", "");
    network.SetSetting("Beta", "Ownership.InitSteps", "World, look");
    network.Start("Alpha");
    network.Start("Beta");
    CHECK(network.Ask("Alpha", "UseValue", "read") == closed_day);
    CHECK(vec_exists(network.GetJournal()->Take("Beta"), "Day 2"));
    CHECK(network.Ask("Beta", "UseValue", "read") == "2");
    CHECK(network.Ask("Beta", "UseValue", "count routes") == "1");
    CHECK(network.Ask("Beta", "UseValue", "take routes") == "1");
    CHECK(network.Ask("Beta", "CountVisit") == "3");
    CHECK(network.Ask("Alpha", "CountVisit") == "2");
    CHECK(network.GetServers()->FindOwnershipFaults() == "");
}

// Whichever script of the start has claimed it, also one that hears of another role
TEST_CASE("OwnershipScriptsHearOfTheRolesOfAStartAfterIt", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        network.SetSetting(server, "Ownership.ModuleSteps", "World, look");
        network.SetSetting(server, "Ownership.InitSteps", "fails in every event, Curious");
        network.SetSetting(server, "Ownership.StartSteps", "Mayor");
        network.Start(server);
        CHECK(network.GetJournal()->Take(server) ==
            vector<string> {
                "ClaimRole World Granted",
                "Day 0",
                "OnInit",
                "ClaimRole fails in every event Granted",
                "ClaimRole Curious Granted",
                "OnGenerateWorld",
                "OnStart",
                "ClaimRole Mayor Granted",
                "OnRoleClaim World held true",
                "OnRoleClaim fails in every event held true",
                "OnRoleClaim Curious held true",
                "ClaimRole Granted",
                "ReleaseRole GenericException: Role is being claimed or released by another job, Curious",
                "OnRoleClaim Mayor held true",
                "ClaimRole Market Granted",
                "OnRoleClaim Market held true",
            });
        CHECK(network.Ask(server, "HasRole", "Market") == "Held");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

TEST_CASE("OwnershipScriptsKeepASharedRoleToTheStop", "[server][scripting][network]")
{
    for (string_view server : SERVER_KINDS) {
        CAPTURE(server);
        ScriptedNetwork network {};
        ptr<ScriptJournal> journal {network.GetJournal()};
        network.SetSetting(server, "Ownership.InitSteps", "World, Bank, Market, -World, -Bank");
        network.Start(server);
        string refusal {"GenericException: Role with shared values is kept until the server stops, World"};

        // Nobody hears about a role that goes back before anybody has heard of its claim
        CHECK(journal->Take(server) ==
            vector<string> {
                "OnInit",
                "ClaimRole World Granted",
                "ClaimRole Bank Granted",
                "ClaimRole Market Granted",
                strex("ReleaseRole World {}", refusal).str(),
                "ReleaseRole Bank Done",
                "OnGenerateWorld",
                "OnStart",
                "OnRoleClaim World held true",
                "OnRoleClaim Market held true",
            });
        CHECK(network.Ask(server, "HasRole", "Bank") == "Not held");

        CHECK(network.Ask(server, "ReleaseRole", "World") == refusal);
        CHECK(network.Ask(server, "ClaimRole", "World") == "Granted");
        CHECK(network.Ask(server, "HasRole", "World") == "Held");
        CHECK(network.Ask(server, "UseValue", "read") == "0");
        CHECK(journal->Take(server).empty());

        network.GetServers()->Stop(server);
        CHECK(journal->Take(server) == vector<string> {"OnFinish"});
        CHECK(network.GetServers()->GetOwners().empty());
    }
}

// The role goes back, because nobody may work with a part of its values
TEST_CASE("OwnershipScriptsDoNotGetARoleWithDamagedValues", "[server][scripting][network]")
{
    ScriptedNetwork network {};

    // Somebody else writes the record, and the node reads it at its next start
    auto restart_with_day {[&](AnyData::Value day) -> vector<string> {
        ptr<ServerEngine> engine {network.GetServers()->GetEngine("Alpha")};
        AnyData::Document change {};
        change.Emplace("DayNumber", std::move(day));
        engine->DbStorage.WaitCommitChanges();
        REQUIRE(network.GetServers()->GetObserver()->TryUpdate(engine->RoleValuesCollectionName, string {"World"}, {}, change));
        return network.Restart("Alpha", {{"Ownership.InitSteps", "World"}});
    }};

    network.SetSetting("Alpha", "Ownership.InitSteps", "World");
    network.Start("Alpha");

    CHECK(restart_with_day(string {"The day after tomorrow"}) == vector<string> {"OnInit", "ClaimRole World Unavailable", "OnStart"});
    CHECK(network.Ask("Alpha", "HasRole", "World") == "Not held");
    CHECK(network.Ask("Alpha", "UseValue", "read").starts_with("PropertiesException: Shared value is available only on the node that holds its role"));
    CHECK(WaitUntil([&network]() { return network.GetServers()->GetOwners().empty(); }));

    CHECK(restart_with_day(int64_t {5}) == vector<string> {"OnInit", "ClaimRole World Granted", "OnStart", "OnRoleClaim World held true"});
    CHECK(network.Ask("Alpha", "UseValue", "read") == "5");
    CHECK(network.GetServers()->FindOwnershipFaults() == "");
}

namespace
{
    // The example of the documentation, word for word: a world and a harbor that two nodes keep
    constexpr string_view EXAMPLE_SCRIPT {R"script(
///@ Setting Server bool Sample.KeepsWorld
///@ Setting Server bool Sample.KeepsHarbor
///@ Property Game Server int32 DayNumber Mutable Scope = World Persistent

const string World = "World";
const string Harbor = "Location/Harbor";
const hstring HarborPid = "Harbor".hstr();

[[ModuleInit]]
void InitDuties()
{
    Game.OnInit.Subscribe(ClaimDuties, EventPriority::High);
    Game.OnGenerateWorld.Subscribe(AllowNewWorld, EventPriority::High);
    Game.OnLocationStartupLoad.Subscribe(ChooseLocation);
    Game.OnRoleClaim.Subscribe(StartDuty);
}

[[Event]]
EventResult ClaimDuties()
{
    bool ready = (!Settings.Sample.KeepsWorld || Game.ClaimRole(World) == OwnershipResult::Granted) &&
                 (!Settings.Sample.KeepsHarbor || Game.ClaimRole(Harbor) == OwnershipResult::Granted);
    return ready ? EventResult::ContinueChain : EventResult::StopChain;
}

// Another node would create its own content only, and nobody generates a world twice
[[Event]]
EventResult AllowNewWorld()
{
    return Game.HasRole(World) ? EventResult::ContinueChain : EventResult::StopChain;
}

[[Event]]
EventResult ChooseLocation(ident locId, hstring locPid, bool& load)
{
    load = Game.HasRole(locPid == HarborPid ? Harbor : World);
    return EventResult::ContinueChain;
}

// Runs after OnStart, so everything that belongs to this node is loaded
[[Event]]
void StartDuty(string role)
{
    if (role == World) {
        Game.StartTimeEvent(timespan(1800, 3), timespan(1800, 3), NextDay); // The unit 3 is a second
    }
    else if (role == Harbor && Game.GetLocation(HarborPid) == null) {
        Game.CreateLocation(HarborPid).MakePersistent(true);
    }
}

[[TimeEvent]]
void NextDay()
{
    Game.DayNumber = Game.DayNumber + 1;
}

// A travelling NPC is in the memory of one node only
void WelcomeGuest(ident guestId)
{
    Game.LoadCritterAsync(guestId, false, OnGuestLoaded);
}

[[Async]]
void OnGuestLoaded(ident guestId, OwnershipResult result)
{
    if (result == OwnershipResult::OtherNode) {
        Game.Log("Guest " + guestId + " is with node " + Game.GetPartOwner(guestId));
        return;
    }

    Critter? guest = Game.GetCritter(guestId);

    if (guest != null && Game.TrySyncEntity(guestId)) {
        Game.Log("Guest " + guest.Name + " is here");
    }
}
)script"};

    // What the example leaves to its project, and what the test wants to know
    constexpr string_view EXAMPLE_QUESTIONS_SCRIPT {R"script(
namespace Ownership
{

[[ModuleInit]]
void SubscribeToEvents()
{
    Game.OnGenerateWorld.Subscribe(CreateTown);
}

[[Event]]
void CreateTown()
{
    Game.CreateLocation("Town".hstr()).MakePersistent(true);
}

string DescribeNode()
{
    string text = "";
    text += Game.HasRole(World) ? "keeps the world, " : "";
    text += Game.HasRole(Harbor) ? "keeps the harbor, " : "";
    text += Game.GetLocation("Town".hstr()) != null ? "has the town, " : "";
    text += Game.GetLocation(HarborPid) != null ? "has the harbor, " : "";
    text += Game.CountTimeEvent(NextDay) + " days to come";
    return text;
}

ident FindHarbor()
{
    Location? harbor = Game.GetLocation(HarborPid);
    return harbor != null ? harbor.Id : ident();
}

string ReadDay()
{
    try {
        return "Day " + Game.DayNumber;
    }
    catch {
        return GetExceptionInfo();
    }
}

string EndDay()
{
    Game.StartTimeEvent(timespan(1, 2), NextDay);
    return "Done";
}

ident StoreGuest()
{
    Critter guest = Game.CreateCritter("UnitTestRat".hstr(), false);
    guest.MakePersistent(true);
    Game.UnloadCritter(guest);
    return guest.Id;
}

string Welcome(ident guestId)
{
    WelcomeGuest(guestId);
    return "Done";
}

}
)script"};
}

// Follows the steps that the documentation describes
TEST_CASE("OwnershipExampleKeepsAWorldAndAHarborOnTwoNodes", "[server][scripting][network]")
{
    map<string, string> settings {{"Sample.KeepsWorld", "True"}, {"Sample.KeepsHarbor", "True"}};
    ScriptResources resources {{{"Scripts/Duties.fos", string(EXAMPLE_SCRIPT)}, {"Scripts/Questions.fos", string(EXAMPLE_QUESTIONS_SCRIPT)}}, settings};

    SECTION("TwoNodes")
    {
        ScriptedNetwork network {&resources, settings};
        StorageGate generation {};
        ptr<ScriptJournal> journal {network.GetJournal()};
        network.SetSetting("Alpha", "Sample.KeepsHarbor", "False");
        network.SetSetting("Beta", "Sample.KeepsWorld", "False");

        // Beta can't generate the world, and its try does no harm
        CHECK(network.TryStart("Beta").find("Generate world script failed") != string::npos);
        CHECK_FALSE(network.GetServers()->IsRunOpen("Beta"));
        CHECK(network.GetServers()->GetOwners().empty());
        CHECK(network.GetServers()->GetIds("Game").empty());

        // While Alpha generates it, Beta is refused
        generation.HoldWrite(*network.GetServers(), "Alpha", [](const DataBaseWrite& write) { return write.CollectionName.as_str() == "Game"; });
        auto alpha_start {std::async(std::launch::async, [&network]() { return network.TryStart("Alpha"); })};
        CHECK(generation.WaitForArrival());
        CHECK(network.TryStart("Beta").find("World is being generated by another node, start again when it is ready") != string::npos);
        generation.Open();
        CHECK(alpha_start.get().empty());
        CHECK(network.Ask("Alpha", "DescribeNode") == "keeps the world, has the town, 1 days to come");

        // Beta leaves every location and creates the harbor
        network.Start("Beta");
        CHECK(network.Ask("Beta", "DescribeNode") == "keeps the harbor, has the harbor, 0 days to come");
        CHECK(journal->CountMessages("Left 1 locations in the database, 0 belong to other nodes") == 1);
        ident_t harbor {network.Make("Beta", "Harbor", "FindHarbor")};
        REQUIRE(WaitForRest(network.GetServers()->GetEngine("Alpha")));
        REQUIRE(WaitForRest(network.GetServers()->GetEngine("Beta")));
        CHECK(network.GetServers()->GetPartOwner(harbor) == "Beta");
        CHECK(network.GetServers()->GetIds("Locations").size() == 2);
        CHECK(network.GetServers()->GetOwners().size() == 4);

        // The day of the world belongs to Alpha
        CHECK(network.Ask("Alpha", "ReadDay") == "Day 0");
        CHECK(network.Ask("Alpha", "EndDay") == "Done");
        CHECK(WaitUntil([&network]() { return network.Ask("Alpha", "ReadDay") == "Day 1"; }));
        CHECK(network.Ask("Beta", "ReadDay") == "PropertiesException: Shared value is available only on the node that holds its role, DayNumber, World");

        // A guest is with one of them only
        ident_t guest {network.Make("Alpha", "Marta", "StoreGuest")};
        REQUIRE(WaitForRest(network.GetServers()->GetEngine("Alpha")));
        CHECK(network.Ask("Beta", "Welcome", guest) == "Done");
        REQUIRE(WaitUntil([&journal]() { return journal->CountMessages("Guest UnitTestRat is here") == 1; }));
        CHECK(network.Ask("Alpha", "Welcome", guest) == "Done");
        REQUIRE(WaitUntil([&journal]() { return journal->CountMessages("Guest Marta is with node Beta") == 1; }));

        // Alpha restarts while Beta is up, and then while it is down
        network.GetServers()->Stop("Alpha");
        network.Start("Alpha");
        CHECK(network.Ask("Alpha", "DescribeNode") == "keeps the world, has the town, 1 days to come");
        network.GetServers()->Stop("Alpha");
        network.GetServers()->Stop("Beta");
        CHECK(network.GetServers()->GetOwners().empty());
        network.Start("Alpha");
        CHECK(network.Ask("Alpha", "DescribeNode") == "keeps the world, has the town, 1 days to come");
        CHECK(network.Ask("Alpha", "ReadDay") == "Day 1");

        // Beta comes back to its harbor and to nothing else
        ptr<ServerEngine> beta {network.Start("Beta")};
        CHECK(network.Ask("Beta", "DescribeNode") == "keeps the harbor, has the harbor, 0 days to come");
        CHECK(network.Make("Beta", "Harbor", "FindHarbor") == harbor);
        CHECK(beta->EntityMngr.GetLocationsCount() == 1);
        CHECK(network.GetServers()->GetIds("Locations").size() == 2);

        // A node that is started without its arguments wants both duties and gets none
        map<string, string> owners {network.GetServers()->GetOwners()};
        CHECK(network.TryStart("Gamma").find("Initialization script failed") != string::npos);
        CHECK(network.GetServers()->GetOwners() == owners);
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }

    // Without arguments there is one server with both duties. Its database becomes the one of the network
    SECTION("SingleServer")
    {
        ScriptedNetwork network {&resources, settings};
        network.SetSetting("Alpha", "Sample.KeepsHarbor", "False");
        network.SetSetting("Beta", "Sample.KeepsWorld", "False");

        network.Start(SINGLE_SERVER);
        CHECK(network.Ask(SINGLE_SERVER, "DescribeNode") == "keeps the world, keeps the harbor, has the town, has the harbor, 1 days to come");
        CHECK(network.Ask(SINGLE_SERVER, "EndDay") == "Done");
        CHECK(WaitUntil([&network]() { return network.Ask(SINGLE_SERVER, "ReadDay") == "Day 1"; }));
        ident_t harbor {network.Make(SINGLE_SERVER, "Harbor", "FindHarbor")};
        ident_t guest {network.Make(SINGLE_SERVER, "Marta", "StoreGuest")};
        CHECK(network.Ask(SINGLE_SERVER, "Welcome", guest) == "Done");
        REQUIRE(WaitUntil([&network]() { return network.GetJournal()->CountMessages("Guest UnitTestRat is here") == 1; }));
        network.GetServers()->Stop(SINGLE_SERVER);

        network.Start("Beta");
        network.Start("Alpha");
        CHECK(network.Ask("Beta", "DescribeNode") == "keeps the harbor, has the harbor, 0 days to come");
        CHECK(network.Make("Beta", "Harbor", "FindHarbor") == harbor);
        CHECK(network.Ask("Alpha", "DescribeNode") == "keeps the world, has the town, 1 days to come");
        CHECK(network.Ask("Alpha", "ReadDay") == "Day 1");
        CHECK(network.GetServers()->FindOwnershipFaults() == "");
    }
}

FO_END_NAMESPACE

#endif
