namespace Sample;

using System;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using FOnline;

#if SERVER

// The part of the world that the example leaves to its project, and what the test asks the scripts of a node
public static class DutiesProbe
{
    [ModuleInit]
    internal static void Subscribe()
    {
        Game.OnGenerateWorld.Subscribe(CreateTown);
    }

    [CallableFromNative]
    internal static string Describe()
    {
        string roles = string.Join(", ", new[] {"World", "Location/Harbor"}.Where(Game.HasRole));
        string locations = string.Join(", ", Game.GetLocations().Select(location => location.ProtoId.ToString()).Order(StringComparer.Ordinal));
        return $"Roles: {roles}. Locations: {locations}. Day timers: {Game.CountTimeEvent(Duties.NextDay)}. Day: {ReadDay()}";
    }

    [CallableFromNative]
    internal static void EndDay() => Game.StartTimeEvent(new timespan(1, TimePlace.Milliseconds), Duties.NextDay);

    [CallableFromNative]
    internal static Task Welcome(ident guestId) => Duties.WelcomeGuest(guestId);

    [Event]
    internal static void CreateTown()
    {
        Game.CreateLocation("Town".hstr()).MakePersistent(true);
    }

    private static string ReadDay()
    {
        try {
            return Game.DayNumber.ToString(CultureInfo.InvariantCulture);
        }
        catch (InvalidOperationException exception) {
            return exception.Message.ReplaceLineEndings(" ");
        }
    }
}

#endif
