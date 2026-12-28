namespace FOnline;

#if SERVER
using System;
#endif
using System.Threading.Tasks;

public static class ScriptTask
{
    // An engine timer, not Task.Delay: it completes on an engine worker, ScriptSynchronizationContext returns the
    // continuation to the owning engine's script pump, and a synchronous callback is refused instead of deadlocking
    public static Task Delay(int ms)
    {
        return Delay(new timespan(ms, TimePlace.Milliseconds));
    }

    public static Task Delay(timespan duration)
    {
        ScriptSynchronizationContext.VerifyCanYield();
        var completion = new TaskCompletionSource<bool>();
        Game.StartTimeEvent(duration, () => completion.TrySetResult(true));
        return completion.Task;
    }

#if SERVER
    // The ownership requests of `Game` with a callback, in a form for `await`. The script goes on without entity cover,
    // or with its old cover when the answer came before the `await`: it locks what it has asked for in both cases
    public static Task<OwnershipResult> LoadCritter(ident crId, bool forPlayer)
    {
        return RequestOwnership(reply => Game.LoadCritterAsync(crId, forPlayer, (_, result) => reply(result)));
    }

    public static Task<OwnershipResult> LoadLocation(ident locId)
    {
        return RequestOwnership(reply => Game.LoadLocationAsync(locId, (_, result) => reply(result)));
    }

    public static Task<OwnershipResult> ClaimRole(string role)
    {
        return RequestOwnership(reply => Game.ClaimRoleAsync(role, (_, result) => reply(result)));
    }

    // The awaitable forms are not in `Game`: there a `LoadCritterAsync` with a task would pass for the asynchronous
    // form of `LoadCritter`, and the analyzers would ask every caller to await it, although it returns no critter
    private static Task<OwnershipResult> RequestOwnership(Action<Action<OwnershipResult>> request)
    {
        ScriptSynchronizationContext.VerifyCanYield();
        var completion = new TaskCompletionSource<OwnershipResult>();
        request(completion.SetResult);
        return completion.Task;
    }
#endif
}
