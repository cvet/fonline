namespace EngineTests;

using System.Threading.Tasks;
using FOnline;

// Tools that the runtime tests drive through the agent protocol across real engine frames
public static class AgentToolRuntimeProbe
{
#if CLIENT
    private static bool Ready;
    private static int TargetRevision;
    private static TaskCompletionSource<int>? Event;

    [CallableFromNative]
    internal static void SetReady(bool ready) => Ready = ready;

    [CallableFromNative]
    internal static void FireEvent(int value)
    {
        Invariant.Verify(Event != null, "Event probe must be awaited before it fires");
        Event.SetResult(value);
    }

    [CallableFromNative]
    internal static void ChangeTarget() => TargetRevision++;

    // Returns how often the condition was checked, which is once per frame
    [AgentTool("probe.wait_ready", AgentToolScope.Control)]
    internal static async Task<int> WaitReady(AgentToolCall call, int timeoutMs)
    {
        int checks = 0;
        await call.WaitUntilAsync(
            () =>
            {
                checks++;
                return Ready;
            },
            timeoutMs,
            "Waiting for the probe");
        return checks;
    }

    [AgentTool("probe.await_event", AgentToolScope.Control)]
    internal static async Task<int> AwaitEvent(AgentToolCall call)
    {
        Event = new TaskCompletionSource<int>();
        return await Event.Task.WaitAsync(call.CancellationToken);
    }

    // The target may change during any await, so the tool checks it again before it acts
    [AgentTool("probe.revalidate", AgentToolScope.Control)]
    internal static async Task<string> Revalidate()
    {
        int revision = TargetRevision;
        await Task.Yield();

        if (revision != TargetRevision) {
            throw new AgentToolException("Target changed while waiting");
        }

        return "unchanged";
    }
#endif

#if MAPPER
    [AgentTool("probe.mapper_echo", AgentToolScope.Control)]
    internal static string MapperEcho(string text) => "mapper:" + text;
#endif
}
