///@ Setting Server bool Sample.KeepsWorld
///@ Setting Server bool Sample.KeepsHarbor
///@ Property Game Server int32 DayNumber Mutable Scope = World Persistent

namespace Sample;

using System.Threading.Tasks;
using FOnline;

#if SERVER

public static class Duties
{
    private const string World = "World";
    private const string Harbor = "Location/Harbor";

    [ModuleInit]
    internal static void InitDuties()
    {
        Game.OnInit.Subscribe(ClaimDuties, EventPriority.High);
        Game.OnGenerateWorld.Subscribe(AllowNewWorld, EventPriority.High);
        Game.OnLocationStartupLoad.Subscribe(ChooseLocation);
        Game.OnRoleClaim.Subscribe(StartDuty);
    }

    [Event]
    internal static EventResult ClaimDuties()
    {
        bool ready = (!Settings.Sample.KeepsWorld || Game.ClaimRole(World) == OwnershipResult.Granted) &&
                     (!Settings.Sample.KeepsHarbor || Game.ClaimRole(Harbor) == OwnershipResult.Granted);
        return ready ? EventResult.ContinueChain : EventResult.StopChain;
    }

    // Another node would create its own content only, and nobody generates a world twice
    [Event]
    internal static EventResult AllowNewWorld()
    {
        return Game.HasRole(World) ? EventResult.ContinueChain : EventResult.StopChain;
    }

    [Event]
    internal static EventResult ChooseLocation(ident locId, hstring locPid, ref bool load)
    {
        load = Game.HasRole(locPid == "Harbor".hstr() ? Harbor : World);
        return EventResult.ContinueChain;
    }

    // Runs after OnStart, so everything that belongs to this node is loaded
    [Event]
    internal static void StartDuty(string role)
    {
        if (role == World) {
            Game.StartTimeEvent(new timespan(1800, TimePlace.Seconds), new timespan(1800, TimePlace.Seconds), NextDay);
        }
        else if (role == Harbor && Game.GetLocation("Harbor".hstr()) == null) {
            Game.CreateLocation("Harbor".hstr()).MakePersistent(true);
        }
    }

    [TimeEvent]
    internal static void NextDay()
    {
        Game.DayNumber++;
    }

    // A travelling NPC is in the memory of one node only
    public static async Task WelcomeGuest(ident guestId)
    {
        if (await ScriptTask.LoadCritter(guestId, false) == OwnershipResult.OtherNode) {
            Game.Log($"Guest {guestId} is with another node");
            return;
        }

        Critter? guest = Game.GetCritter(guestId);

        if (guest != null && await Sync.Lock(guest)) {
            Game.Log($"Guest {guest.Name} is here");
        }
    }
}

#endif
