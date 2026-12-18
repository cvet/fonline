namespace ExampleGame;

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using FOnline;

public enum ProbeMode
{
    Quick,
    Thorough,
}

public sealed class ProbeReport
{
    public int Total { get; set; }
    public string Mode { get; set; } = "";
}

// Declared tools of the test assembly; the declarations rejected by validation carry no attribute and are checked
// through an explicit attribute instead, so the assembly scan accepts every tool here
public static class AgentToolProbe
{
    internal static TaskCompletionSource<int> Pending = new TaskCompletionSource<int>();
    internal static Func<bool> UntilCondition = () => false;

    [AgentTool("probe.add", AgentToolScope.Control, Title = "Add", Group = "probe", Idempotent = true)]
    internal static int Add(int a, [AgentToolArg("Second term", Minimum = 0, Maximum = 10)] int b = 2) => a + b;

    [AgentTool("probe.report", ReadOnly = true)]
    internal static ProbeReport Report(ProbeMode mode, AgentToolCall call, bool verbose = false)
    {
        return new ProbeReport { Total = call.DryRun ? -1 : 1, Mode = mode + "/" + call.Reason + "/" + verbose };
    }

    [AgentTool("probe.wait", AgentToolScope.Operate, SupportsDryRun = true)]
    internal static async Task<int> Wait(long count) => (int)count + await Pending.Task;

    [AgentTool("probe.refuse")]
    internal static void Refuse(string target) => throw new AgentToolException("Refused " + target);

    [AgentTool("probe.defect")]
    internal static void Defect() => throw new InvalidOperationException("Defect");

    [AgentTool("probe.until")]
    internal static async Task<string> Until(AgentToolCall call, int timeoutMs)
    {
        await call.WaitUntilAsync(UntilCondition, timeoutMs, "Waiting for the probe");
        return "ready";
    }

    [AgentTool("probe.gate")]
    internal static async Task<int> Gate(AgentToolCall call) => await Pending.Task.WaitAsync(call.CancellationToken);

    [AgentTool("probe.abandon")]
    internal static void Abandon() => throw new OperationCanceledException("Abandoned");

    // System.Text.Json refuses pointers, so the result serialization fails after the task succeeds
    [AgentTool("probe.pointer")]
    internal static async Task<IntPtr> Pointer()
    {
        await Task.Yield();
        return IntPtr.Zero;
    }

    internal static void TwoCallParameters(AgentToolCall first, AgentToolCall second)
    {
    }

    internal static void TakesArray(int[] values)
    {
    }

    internal static void TakesRef(ref int value)
    {
    }

    internal static void WideBound([AgentToolArg("Too wide", Maximum = 1000)] byte value)
    {
    }

    internal static ValueTask ReturnsValueTask() => ValueTask.CompletedTask;
}

internal static class AgentToolScenarios
{
    private static AgentTools.DeclaredTool Find(string name)
    {
        foreach (AgentTools.DeclaredTool tool in AgentTools.CollectDeclaredTools(typeof(AgentToolProbe).Assembly)) {
            if (tool.Name == name) {
                return tool;
            }
        }

        throw new InvalidOperationException("Tool not declared: " + name);
    }

    internal static void DescriptorsDescribeParameters()
    {
        using JsonDocument add = JsonDocument.Parse(Find("probe.add").DescriptorJson);
        JsonElement root = add.RootElement;
        JsonElement schema = root.GetProperty("inputSchema");
        JsonElement b = schema.GetProperty("properties").GetProperty("b");

        Expect(root.GetProperty("scope").GetString() == "control", "scope is lowercase");
        Expect(root.GetProperty("title").GetString() == "Add" && root.GetProperty("idempotent").GetBoolean(),
               "flags are copied");
        Expect(schema.GetProperty("additionalProperties").GetBoolean() == false, "extra arguments are rejected");
        Expect(schema.GetProperty("required").GetArrayLength() == 1 &&
                   schema.GetProperty("required") [0].GetString() == "a",
               "only parameters without defaults are required");
        Expect(schema.GetProperty("properties").GetProperty("a").GetProperty("minimum").GetDouble() == int.MinValue,
               "integer range follows the type");
        Expect(b.GetProperty("description").GetString() == "Second term" && b.GetProperty("maximum").GetDouble() == 10,
               "argument attribute narrows the range");

        using JsonDocument report = JsonDocument.Parse(Find("probe.report").DescriptorJson);
        JsonElement properties = report.RootElement.GetProperty("inputSchema").GetProperty("properties");

        Expect(!properties.TryGetProperty("call", out _), "the call parameter is not an argument");
        Expect(properties.GetProperty("mode").GetProperty("enum").GetArrayLength() == 2,
               "enum names become the allowed values");

        using JsonDocument wait = JsonDocument.Parse(Find("probe.wait").DescriptorJson);
        Expect(wait.RootElement.GetProperty("inputSchema")
                       .GetProperty("properties")
                       .GetProperty("count")
                       .GetProperty("maximum")
                       .GetDouble() == 9007199254740991.0,
               "64-bit ranges stop at the exact JSON integer limit");
    }

    internal static void InvalidDeclarationsAreRejected()
    {
        foreach (string method in new[] { "TwoCallParameters",
                                          "TakesArray",
                                          "TakesRef",
                                          "WideBound",
                                          "ReturnsValueTask" }) {
            MethodInfo info = typeof(AgentToolProbe).GetMethod(method, BindingFlags.Static | BindingFlags.NonPublic) ??
                              throw new InvalidOperationException("Probe method missing: " + method);
            bool rejected = false;

            try {
                _ = new AgentTools.DeclaredTool(info, new AgentToolAttribute("probe.invalid"));
            }
            catch (InvalidOperationException) {
                rejected = true;
            }

            Expect(rejected, "declaration must be rejected: " + method);
        }
    }

    internal static void RegistrationFollowsHostAvailability()
    {
        List<AgentTools.DeclaredTool> tools = AgentTools.CollectDeclaredTools(typeof(AgentToolProbe).Assembly);

        Game.RegisteredAgentTools.Clear();
        Game.AgentAvailable = false;
        AgentTools.RegisterDeclaredTools(tools);
        Expect(Game.RegisteredAgentTools.Count == 0, "nothing registers without a host");

        Game.AgentAvailable = true;
        AgentTools.RegisterDeclaredTools(tools);
        Game.AgentAvailable = false;
        Expect(Game.RegisteredAgentTools.Count == 9 && Game.RegisteredAgentTools.ContainsKey("probe.wait"),
               "every declared tool registers");
    }

    internal static void CallsCompleteTheirOperations()
    {
        Game.CompletedAgentOperations.Clear();
        Game.FailedAgentOperations.Clear();

        Find("probe.add").Run(1, "{\"a\":40}");
        Expect(Game.CompletedAgentOperations[1] == "42", "default argument applies");

        Game.AgentCallInfo =
            "{\"operationId\":2,\"tool\":\"probe.report\",\"arguments\":{},\"actor\":null,\"reason\":\"check\",\"token\":\"dev\",\"dryRun\":false}";
        Find("probe.report").Run(2, "{\"mode\":\"Thorough\",\"verbose\":true}");
        using (JsonDocument report = JsonDocument.Parse(Game.CompletedAgentOperations[2]))
        {
            Expect(report.RootElement.GetProperty("total").GetInt32() == 1 &&
                       report.RootElement.GetProperty("mode").GetString() == "Thorough/check/True",
                   "object results serialize in camelCase with the call context");
        }

        Find("probe.refuse").Run(3, "{\"target\":\"door\"}");
        Expect(Game.FailedAgentOperations[3] == "Refused door", "tool exception fails the operation");

        bool rethrown = false;

        try {
            Find("probe.defect").Run(4, "{}");
        }
        catch (InvalidOperationException) {
            rethrown = true;
        }

        Expect(rethrown && Game.FailedAgentOperations[4] == "Defect",
               "a defect fails the operation and still propagates");
    }

    internal static void TaskResultsCompleteLater()
    {
        Game.CompletedAgentOperations.Clear();
        AgentToolProbe.Pending = new TaskCompletionSource<int>();

        Find("probe.wait").Run(5, "{\"count\":3}");
        Expect(!Game.CompletedAgentOperations.ContainsKey(5), "operation stays running until the task finishes");

        AgentToolProbe.Pending.SetResult(4);
        Expect(Game.CompletedAgentOperations.TryGetValue(5, out string? result) && result == "7", "task result completes the operation");
    }

    internal static void WaitsFollowFramesUntilDoneCancelledOrTimedOut()
    {
        ResetOperations();
        bool ready = false;
        AgentToolProbe.UntilCondition = () => ready;

        Start(10, "probe.until", "{\"timeoutMs\":5000}");
        Expect(!IsEnded(10) && Game.AgentProgress.Count == 1 &&
                   Game.AgentProgress[0].Message == "Waiting for the probe",
               "an unmet condition keeps the operation running and reports progress at once");

        ScriptSynchronizationContext.Pump();
        Expect(!IsEnded(10) && Game.AgentProgress.Count == 1, "progress is reported at most once per second");

        ready = true;
        PumpUntil(() => IsEnded(10));
        Expect(Game.CompletedAgentOperations[10] == "\"ready\"", "a met condition resumes the tool on a later frame");

        ready = false;
        Start(11, "probe.until", "{\"timeoutMs\":5000}");
        ScriptSynchronizationContext.Pump();
        Game.CancelRequestedAgentOperations.Add(11);
        PumpUntil(() => IsEnded(11));
        Expect(Game.CancelledAgentOperations.ContainsKey(11), "a cancel request ends the wait as cancelled");

        Game.AgentProgress.Clear();
        Start(12, "probe.until", "{\"timeoutMs\":1500}");
        Game.PrecisionTimeNs += 1_100_000_000L;
        ScriptSynchronizationContext.Pump();
        Expect(!IsEnded(12) && Game.AgentProgress.Count == 2, "a long wait reports progress again after a second");

        Game.PrecisionTimeNs += 500_000_000L;
        PumpUntil(() => IsEnded(12));
        Expect(Game.FailedAgentOperations.TryGetValue(12, out string? timedOut) && timedOut == "Timed out after 1500 ms: Waiting for the probe",
               "a wait past its timeout fails the operation as an expected outcome");
        Game.AgentAvailable = false;
    }

    internal static void CancellationTokenFollowsCancelRequest()
    {
        ResetOperations();
        AgentToolProbe.Pending = new TaskCompletionSource<int>();

        Start(13, "probe.gate", "{}");
        ScriptSynchronizationContext.Pump();
        Expect(!IsEnded(13), "an awaited event keeps the operation running");

        Game.CancelRequestedAgentOperations.Add(13);
        PumpUntil(() => IsEnded(13));
        Expect(Game.CancelledAgentOperations.ContainsKey(13),
               "the token of a cancelled operation stops the awaited event");

        Start(14, "probe.gate", "{}");
        AgentToolProbe.Pending.SetResult(5);
        PumpUntil(() => IsEnded(14));
        Expect(Game.CompletedAgentOperations[14] == "5", "an event before any cancel request completes the operation");

        bool rethrown = false;

        try {
            Find("probe.abandon").Run(15, "{}");
        }
        catch (OperationCanceledException) {
            rethrown = true;
        }

        Expect(rethrown && Game.FailedAgentOperations[15] == "Abandoned" &&
                   !Game.CancelledAgentOperations.ContainsKey(15),
               "a cancellation nobody requested is a defect");

        int before = ScriptExceptions.GlobalCount;
        AgentToolProbe.Pending = new TaskCompletionSource<int>();
        Start(17, "probe.gate", "{}");
        ScriptSynchronizationContext.Pump();
        Game.AgentAvailable = false;

        for (int frame = 0; frame < 8; frame++) {
            ScriptSynchronizationContext.Pump();
        }

        Expect(!IsEnded(17) && SpinWait.SpinUntil(() => ScriptExceptions.PendingTaskCount == 0, 10000) &&
                   ScriptExceptions.GlobalCount == before,
               "a released host cancels the token without another outcome or script error");
    }

    internal static void DetachedCallsRunWithoutTheHost()
    {
        ResetOperations();
        Game.AgentAvailable = false;
        bool ready = false;
        AgentToolProbe.UntilCondition = () => ready;
        AgentToolCall call = AgentToolCall.CreateDetached(dryRun: true, reason: "test");
        Task<string> task;

        using (ScriptSynchronizationContext.Enter())
        {
            task = AgentToolProbe.Until(call, 5000);
        }

        Expect(call.IsDetached && call.DryRun && call.Reason == "test" && call.OperationId == 0,
               "a detached call carries its own fields");
        Expect(!task.IsCompleted && call.ProgressMessage == "Waiting for the probe" && Game.AgentProgress.Count == 0,
               "a detached call keeps its progress without reporting it to a host");

        ready = true;

        for (int frame = 0; frame < 8 && !task.IsCompleted; frame++) {
            ScriptSynchronizationContext.Pump();
        }

        Expect(task.IsCompletedSuccessfully && task.Result == "ready", "a detached call runs the tool to its result");

        ready = false;
        AgentToolCall cancelled = AgentToolCall.CreateDetached();

        using (ScriptSynchronizationContext.Enter())
        {
            task = AgentToolProbe.Until(cancelled, 5000);
        }

        cancelled.RequestCancel();

        for (int frame = 0; frame < 8 && !task.IsCompleted; frame++) {
            ScriptSynchronizationContext.Pump();
        }

        Expect(task.IsCanceled && cancelled.IsCancelRequested && cancelled.CancellationToken.IsCancellationRequested &&
                   Game.CancelledAgentOperations.Count == 0,
               "RequestCancel stops a detached call as a peer's cancel request stops a host operation");

        bool refused = false;

        try {
            new AgentToolCall(20, "{\"reason\":\"\",\"token\":\"dev\",\"dryRun\":false,\"actor\":null}")
                .RequestCancel();
        }
        catch (InvalidOperationException) {
            refused = true;
        }

        Expect(refused, "only a detached call accepts RequestCancel");
    }

    internal static void ResultSerializationDefectFailsTheOperation()
    {
        ResetOperations();
        int before = ScriptExceptions.GlobalCount;

        using (ScriptExceptions.Scope capture = ScriptExceptions.OpenCaptureScope())
        {
            Start(16, "probe.pointer", "{}");
            PumpUntil(() => IsEnded(16));
            Expect(SpinWait.SpinUntil(() => ScriptExceptions.PendingTaskCount == 0, 10000),
                   "the fault accounting completes");
        }

        Expect(Game.FailedAgentOperations.ContainsKey(16) && !Game.CompletedAgentOperations.ContainsKey(16),
               "a result that cannot be serialized fails the operation");
        Expect(ScriptExceptions.GlobalCount == before + 1, "the serialization defect is reported once");
        Game.AgentAvailable = false;
    }

    private static void ResetOperations()
    {
        Game.CompletedAgentOperations.Clear();
        Game.FailedAgentOperations.Clear();
        Game.CancelledAgentOperations.Clear();
        Game.CancelRequestedAgentOperations.Clear();
        Game.AgentProgress.Clear();
        Game.PrecisionTimeNs = 0;
        Game.AgentAvailable = true;
    }

    // A tool started inside a script context resumes its awaits on later pumps, as in an engine frame
    private static void Start(ulong operationId, string tool, string argumentsJson)
    {
        Game.AgentCallInfo = "{\"operationId\":" + operationId + ",\"tool\":\"" + tool +
                             "\",\"arguments\":{},\"actor\":null,\"reason\":\"\",\"token\":\"dev\",\"dryRun\":false}";

        using (ScriptSynchronizationContext.Enter())
        {
            Find(tool).Run(operationId, argumentsJson);
        }
    }

    private static bool IsEnded(ulong operationId)
    {
        return Game.CompletedAgentOperations.ContainsKey(operationId) ||
               Game.FailedAgentOperations.ContainsKey(operationId) ||
               Game.CancelledAgentOperations.ContainsKey(operationId);
    }

    private static void PumpUntil(Func<bool> condition)
    {
        for (int frame = 0; frame < 8 && !condition(); frame++) {
            ScriptSynchronizationContext.Pump();
        }

        Expect(condition(), "the operation ends within a few frames");
    }

    private static void Expect(bool condition, string message)
    {
        if (!condition) {
            throw new InvalidOperationException(message);
        }
    }
}
