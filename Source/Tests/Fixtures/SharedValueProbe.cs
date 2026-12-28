namespace EngineTests;

using System;
using System.Collections.Generic;
using FOnline;

// Every way of a script to the shared values of Game; a refused one answers with the text of its fault
public static class SharedValueProbe
{
#if SERVER
    private static int NextValue = 1;

    [CallableFromNative]
    internal static string Use(string way)
    {
        try {
            Run(way);
            return "open";
        }
        catch (InvalidOperationException exception) {
            return exception.Message;
        }
    }

    [CallableFromNative]
    internal static string Report()
    {
        return Game.SharedStage + "|" + Game.SharedNews + "|" + string.Join(",", Game.SharedPrices) + "|" + Game.GetSharedRoutes().Count;
    }

    private static void Run(string way)
    {
        // Each write brings a new value, so a write that slipped through shows up in the report
        int value = NextValue++;

        switch (way) {
            case "Stage":
                _ = Game.SharedStage;
                break;
            case "Stage=":
                Game.SharedStage = value;
                break;
            case "News":
                _ = Game.SharedNews;
                break;
            case "News=":
                Game.SharedNews = "news " + value;
                break;
            case "Prices":
                _ = Game.SharedPrices;
                break;
            case "Prices=":
                Game.SharedPrices = new List<int> { value, value };
                break;
            case "HasTrade":
                Invariant.Verify(!Game.HasSharedTrade, "Trade component must stay switched off");
                break;
            case "AddRoute":
                Invariant.Verify(Game.AddSharedRoute().Id.value != 0, "Created route must have an id");
                break;
            case "HasRoutes":
                Invariant.Verify(Game.HasSharedRoutes(), "Created route must be held");
                break;
            case "Routes":
                Invariant.Verify(Game.GetSharedRoutes().Count == 1, "Exactly one route must be held");
                break;
            case "RoutesBuffer":
                Invariant.Verify(Game.GetSharedRoutes(new RuntimeRoute[1]) == 1, "Exactly one route must be counted");
                break;
            case "RouteIds":
                Invariant.Verify(Game.SharedRouteIds.Count == 1, "Exactly one route must be listed");
                break;
            default:
                throw new ArgumentOutOfRangeException(nameof(way));
        }
    }
#endif
}
