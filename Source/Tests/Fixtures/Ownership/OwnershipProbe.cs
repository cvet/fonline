///@ Setting Server string OwnershipProbe.StartupPlan
///@ Property Location Server int32 Visits Mutable Persistent

namespace EngineTests;

using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using FOnline;

// Requests for ownership as a script makes them and the events around them. Whatever the scripts see goes into the notes
public static class OwnershipProbe
{
#if SERVER
    private static readonly List<string> Notes = new();

    // What the handler that has to answer at once asks for
    private static ident ErrandCritter;
    private static ident ErrandLocation;

    [ModuleInit]
    internal static void Subscribe()
    {
        Game.OnInit.Subscribe(ClaimWatch);
        Game.OnStart.Subscribe(NoteStart);
        Game.OnFinish.Subscribe(AskAtTheEnd);
        Game.OnRoleClaim.Subscribe(NoteRoleClaim, EventPriority.High);
        Game.OnRoleClaim.Subscribe(AnswerRoleClaim);
        Game.OnRoleRelease.Subscribe(NoteRoleRelease, EventPriority.High);
        Game.OnRoleRelease.Subscribe(AnswerRoleRelease);
        Game.OnLocationLoad.Subscribe(NoteLocationLoad);
        Game.OnLocationUnload.Subscribe(NoteLocationUnload);
        Game.OnCritterLoad.Subscribe(NoteCritterLoad);
        Game.OnCritterUnload.Subscribe(NoteCritterUnload);

        switch (Settings.OwnershipProbe.StartupPlan) {
        case "Leave all":
            Game.OnLocationStartupLoad.Subscribe(LeaveEveryLocation);
            break;
        case "Two handlers":
            Game.OnLocationStartupLoad.Subscribe(LeaveEveryLocation, EventPriority.High);
            Game.OnLocationStartupLoad.Subscribe(TakeHarborBack);
            break;
        case "Without result":
            Game.OnLocationStartupLoad.Subscribe(LeaveMine);
            break;
        case "Fault without result":
            Game.OnLocationStartupLoad.Subscribe(LeaveMineAndFail);
            break;
        case "Fault with result":
            Game.OnLocationStartupLoad.Subscribe(FailToAnswer);
            break;
        case "Stop":
            Game.OnLocationStartupLoad.Subscribe(StopTheStart);
            break;
        }
    }

    [CallableFromNative]
    internal static string TakeNotes()
    {
        lock (Notes) {
            string text = string.Join("\n", Notes);
            Notes.Clear();
            return text;
        }
    }

    // Every request starts without cover: the answer may be there before the script waits for it, and then the cover stays
    [CallableFromNative]
    internal static async Task AskInTurn(List<ident> critters, List<ident> locations, List<string> roles)
    {
        foreach (ident id in critters) {
            await Task.Yield();
            OwnershipResult result = await ScriptTask.LoadCritter(id, true);
            Note($"await LoadCritter {Name(id)}: {result}, {await Lock(Game.GetCritter(id))}");
        }

        foreach (ident id in locations) {
            await Task.Yield();
            OwnershipResult result = await ScriptTask.LoadLocation(id);
            Note($"await LoadLocation {Name(id)}: {result}, {await Lock(Game.GetLocation(id))}");
        }

        foreach (string role in roles) {
            OwnershipResult result = await ScriptTask.ClaimRole(role);
            Note($"await ClaimRole {role}: {result}" + Held(role));
        }

        Note("End");
    }

    // The test holds the answer back until the script has left its place, and with it what it covers
    [CallableFromNative]
    internal static async Task AskUnderCover(ident covered, ident wanted)
    {
        await Task.Yield();
        int pumpThread = Environment.CurrentManagedThreadId;
        Critter? critter = Game.GetCritter(covered);
        Invariant.Verify(critter != null && await Sync.Lock(critter), "Critter must be here", covered);
        Game.Log($"Probe asks with {Sync.Snapshot().Count} covered");

        Task next = LogNextPlace();
        OwnershipResult result = await ScriptTask.LoadCritter(wanted, false);
        string place = Environment.CurrentManagedThreadId == pumpThread ? "on the pump" : "on another thread";
        Game.Log($"Probe comes back {place} with {Sync.Snapshot().Count} covered: {result}");
        await next;
    }

    // The script reaches the `await` after the answer, so it goes on at once
    [CallableFromNative]
    internal static async Task AwaitEarlyAnswer(ident covered, ident wanted)
    {
        await Task.Yield();
        Critter? critter = Game.GetCritter(covered);
        Invariant.Verify(critter != null && await Sync.Lock(critter), "Critter must be here", covered);

        Task<OwnershipResult> request = ScriptTask.LoadCritter(wanted, false);
        _ = SpinWait.SpinUntil(() => request.IsCompleted, 60000);
        Note($"await LoadCritter {Name(wanted)}: {await request}, {Name(covered)} is {Cover(critter)}");
        Note("End");
    }

    // Nobody waits for the answer to one request before the next one
    [CallableFromNative]
    internal static async Task AskAtOnce(List<ident> critters, List<ident> locations, List<string> roles)
    {
        List<string> names = new();
        names.AddRange(critters.Select(Name));
        names.AddRange(locations.Select(Name));
        names.AddRange(roles);

        List<Task<OwnershipResult>> requests = new();
        requests.AddRange(critters.Select(id => ScriptTask.LoadCritter(id, false)));
        requests.AddRange(locations.Select(ScriptTask.LoadLocation));
        requests.AddRange(roles.Select(ScriptTask.ClaimRole));
        Note($"Asked {requests.Count}, answered {requests.Count(request => request.IsCompleted)}");

        OwnershipResult[] results = await Task.WhenAll(requests);

        foreach ((string name, OwnershipResult result) in names.Zip(results)) {
            Note($"Answer for {name}: {result}");
        }

        Note("End");
    }

    // The server stops before an answer, so a line behind the request would show a script that goes on without its server
    [CallableFromNative]
    internal static Task AskBeforeTheEnd(List<ident> critters) => Task.WhenAll(critters.Select(AskAndLog));

    [CallableFromNative]
    internal static void AskWrongly()
    {
        NoteRequest("LoadCritter", () => ScriptTask.LoadCritter(default, false));
        NoteRequest("LoadLocation", () => ScriptTask.LoadLocation(default));
        NoteRequest("ClaimRole", () => ScriptTask.ClaimRole("_World"));
    }

    [CallableFromNative]
    internal static void SetErrand(ident critter, ident location)
    {
        ErrandCritter = critter;
        ErrandLocation = location;
    }

    // The forms that answer at once, called where a script has no cover yet
    [CallableFromNative]
    internal static async Task LoadAtOnce(List<ident> critters, List<ident> locations)
    {
        await Task.Yield();

        foreach (ident id in critters) {
            OwnershipResult result = OwnershipResult.None;
            Critter? critter = Game.LoadCritter(id, false, ref result);
            Note($"LoadCritter {Name(id)}: {result}, {Cover(critter)}");
        }

        foreach (ident id in locations) {
            OwnershipResult result = OwnershipResult.None;
            Location? location = Game.LoadLocation(id, ref result);
            Note($"LoadLocation {Name(id)}: {result}, {Cover(location)}");
        }

        Note("End");
    }

    [CallableFromNative]
    internal static async Task Unload(List<ident> critters, List<ident> locations)
    {
        await Task.Yield();

        foreach (ident id in critters) {
            Critter? critter = Game.GetCritter(id);
            Invariant.Verify(critter != null && await Sync.Lock(critter), "Critter must be here", id);
            Game.UnloadCritter(critter);
            Note($"UnloadCritter {Name(id)}: {Cover(Game.GetCritter(id))}");
        }

        foreach (ident id in locations) {
            Location? location = Game.GetLocation(id);
            Invariant.Verify(location != null, "Location must be here", id);
            await Sync.WidenLocationForDestroy(location);
            Game.UnloadLocation(location);
            Note($"UnloadLocation {Name(id)}: {Cover(Game.GetLocation(id))}");
        }

        Note("End");
    }

    [CallableFromNative]
    internal static void ClaimAndRelease(string role)
    {
        Note($"ClaimRole {role}: {Game.ClaimRole(role)}" + Held(role) + $", owner '{Game.GetRoleOwner(role)}'");
        Note($"ClaimRole {role}: {Game.ClaimRole(role)}" + Held(role));
        Game.ReleaseRole(role);
        Note($"ReleaseRole {role}" + Held(role));
    }

    [CallableFromNative]
    internal static string GetOwners(ident part, string role) => Game.GetPartOwner(part) + "|" + Game.GetRoleOwner(role);

    [Event]
    internal static void ClaimWatch()
    {
        Note($"OnInit: ClaimRole Watch {Game.ClaimRole("Watch")}" + Held("Watch"));
    }

    [Event]
    internal static void NoteStart()
    {
        Note("OnStart" + Held("Watch"));
    }

    [Event]
    internal static void AskAtTheEnd()
    {
        try {
            _ = ScriptTask.LoadCritter(new ident(1), false);
            Game.Log("Probe asks at the end");
        }
        catch (InvalidOperationException exception) {
            Game.Log("Probe is refused at the end: " + exception.Message);
        }
    }

    // A fault here does not stop the chain, because the handler has no result
    [Event]
    internal static void NoteRoleClaim(string role)
    {
        Note($"OnRoleClaim {role}" + Held(role));
        Invariant.Verify(role != "Faulty", "Claim handler fails");
    }

    // Has to answer at once, so it can't wait for an answer itself
    [Event]
    internal static EventResult AnswerRoleClaim(string role)
    {
        Note($"OnRoleClaim {role}, second handler");

        if (role == "Errand") {
            NoteRequest("LoadCritter", () => ScriptTask.LoadCritter(ErrandCritter, false));
            NoteRequest("LoadLocation", () => ScriptTask.LoadLocation(ErrandLocation));
            NoteRequest("ClaimRole", () => ScriptTask.ClaimRole("Second errand"));
            Game.LoadCritterAsync(ErrandCritter, false, NoteErrand);
        }

        return EventResult.ContinueChain;
    }

    // Stops the chain by its fault, because the handler has a result
    [Event]
    internal static EventResult NoteRoleRelease(string role)
    {
        Note($"OnRoleRelease {role}" + Held(role));
        Invariant.Verify(role != "Faulty", "Release handler fails");
        return EventResult.ContinueChain;
    }

    [Event]
    internal static void AnswerRoleRelease(string role)
    {
        Note($"OnRoleRelease {role}, second handler");
    }

    [Event]
    internal static void NoteLocationLoad(Location location)
    {
        Note($"OnLocationLoad {Name(location.Id)}: {Cover(location)}, visits {location.Visits}");
        Invariant.Verify(location.ProtoId != "Faulty".hstr(), "Load handler fails");
    }

    [Event]
    internal static void NoteLocationUnload(Location location)
    {
        location.Visits++;
        Note($"OnLocationUnload {Name(location.Id)}: {Cover(location)}, visits {location.Visits}");
        Invariant.Verify(location.ProtoId != "Faulty".hstr(), "Unload handler fails");
    }

    [Event]
    internal static void NoteCritterLoad(Critter critter)
    {
        Note($"OnCritterLoad {Name(critter.Id)}: {Cover(critter)}, for a player {critter.ControlledByPlayer}");
    }

    [Event]
    internal static void NoteCritterUnload(Critter critter)
    {
        Note($"OnCritterUnload {Name(critter.Id)}: {Cover(critter)}");
    }

    [Event]
    internal static EventResult LeaveEveryLocation(ident locId, hstring locPid, ref bool load)
    {
        Note($"OnLocationStartupLoad {Name(locId)} of {locPid}: {load}");
        load = false;
        return EventResult.ContinueChain;
    }

    [Event]
    internal static EventResult TakeHarborBack(ident locId, hstring locPid, ref bool load)
    {
        Note($"OnLocationStartupLoad {Name(locId)}, second handler: {load}");
        load = locPid == "Harbor".hstr();
        return EventResult.ContinueChain;
    }

    [Event]
    internal static void LeaveMine(ident locId, hstring locPid, ref bool load)
    {
        load = locPid != "Mine".hstr();
    }

    [Event]
    internal static void LeaveMineAndFail(ident locId, hstring locPid, ref bool load)
    {
        load = locPid != "Mine".hstr();
        Invariant.Verify(load, "Startup handler fails", locPid);
    }

    [Event]
    internal static EventResult FailToAnswer(ident locId, hstring locPid, ref bool load)
    {
        Invariant.Verify(locPid != "Mine".hstr(), "Startup handler fails", locPid);
        return EventResult.ContinueChain;
    }

    [Event]
    internal static EventResult StopTheStart(ident locId, hstring locPid, ref bool load)
    {
        return EventResult.StopChain;
    }

    private static void NoteErrand(ident id, OwnershipResult result)
    {
        Note($"Errand {Name(id)}: {result}, {Sync.Snapshot().Count} covered, {Cover(Game.GetCritter(id))}");
        Note("End");
    }

    private static void NoteRequest(string name, Func<Task<OwnershipResult>> ask)
    {
        try {
            Task<OwnershipResult> request = ask();
            Note($"{name}: accepted, {request.Status}");
        }
        catch (InvalidOperationException exception) {
            Note($"{name}: {exception.Message.ReplaceLineEndings(" ")}");
        }
    }

    private static async Task AskAndLog(ident id)
    {
        Game.Log($"Probe asks for {Name(id)}");

        try {
            OwnershipResult result = await ScriptTask.LoadCritter(id, false);
            Game.Log($"Probe goes on for {Name(id)} with {result}");
        }
        finally {
            Game.Log($"Probe leaves {Name(id)}");
        }
    }

    private static async Task LogNextPlace()
    {
        await Task.Yield();
        Game.Log("Probe has left its place");
    }

    private static async Task<string> Lock(Entity? entity)
    {
        string before = Cover(entity);
        return entity == null ? before : $"{before}, locked {await Sync.Lock(entity)}, {Cover(entity)}";
    }

    private static string Cover(Entity? entity) => entity == null ? "nothing here" : Sync.IsCovered(entity) ? "covered" : "uncovered";

    private static string Held(string role) => Game.HasRole(role) ? ", held" : ", not held";

    // The test replaces the id by the name that it has given to the part
    private static string Name(ident id) => $"<{id}>";

    private static void Note(string text)
    {
        lock (Notes) {
            Notes.Add(text);
        }
    }
#endif
}
