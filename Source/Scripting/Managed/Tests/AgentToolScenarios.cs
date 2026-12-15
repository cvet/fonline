namespace ExampleGame;

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Text.Json;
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
        Expect(Game.RegisteredAgentTools.Count == 5 && Game.RegisteredAgentTools.ContainsKey("probe.wait"),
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

    private static void Expect(bool condition, string message)
    {
        if (!condition) {
            throw new InvalidOperationException(message);
        }
    }
}
