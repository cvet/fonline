namespace FOnline;

using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Threading;
using System.Threading.Tasks;

public enum AgentToolScope
{
    Observe,
    Control,
    Develop,
    Operate,
}

// Declares a static method as a tool of the agent host of the role it is compiled into. The parameters become the
// input schema and the return value, or the result of a returned task, becomes the operation result
[AttributeUsage(AttributeTargets.Method)]
public sealed class AgentToolAttribute : Attribute
{
    public AgentToolAttribute(string name, AgentToolScope scope = AgentToolScope.Observe)
    {
        Name = name;
        Scope = scope;
    }

    public string Name { get; }

    public AgentToolScope Scope { get; }

    public string Title { get; set; } = "";

    public string Description { get; set; } = "";

    public string Group { get; set; } = "";

    public bool ReadOnly { get; set; }

    public bool Destructive { get; set; }

    public bool Idempotent { get; set; }

    public bool SupportsDryRun { get; set; }
}

// Describes one argument of an [AgentTool] method; a NaN bound leaves the range of the parameter type
[AttributeUsage(AttributeTargets.Parameter)]
public sealed class AgentToolArgAttribute : Attribute
{
    public AgentToolArgAttribute(string description)
    {
        Description = description;
    }

    public string Description { get; }

    public double Minimum { get; set; } = double.NaN;

    public double Maximum { get; set; } = double.NaN;
}

// Fails the operation with its message as an expected outcome; an OperationCanceledException after a cancel request
// cancels it, and any other exception fails it too and is reported as a script error
public sealed class AgentToolException : Exception
{
    public AgentToolException(string message) : base(message)
    {
    }
}

// The call an [AgentTool] method serves, passed to a parameter of this type instead of a tool argument
public sealed class AgentToolCall
{
    // Progress of a wait reaches the event journal, so a wait of many frames reports it at most this often
    private static readonly timespan WaitProgressInterval = new timespan(1, TimePlace.Seconds);

    private readonly CancellationTokenSource Cancellation = new CancellationTokenSource();

    // A detached call serves no host operation, so its cancel request and progress stay on the call itself
    private readonly bool Detached;
    private bool DetachedCancelRequested;

    internal AgentToolCall(ulong operationId, string infoJson)
    {
        using JsonDocument info = JsonDocument.Parse(infoJson);
        JsonElement root = info.RootElement;
        JsonElement actor = root.GetProperty("actor");

        OperationId = operationId;
        Reason = AgentTools.ReadString(root.GetProperty("reason"));
        TokenLabel = AgentTools.ReadString(root.GetProperty("token"));
        DryRun = root.GetProperty("dryRun").GetBoolean();
        ActorJson = actor.ValueKind == JsonValueKind.Null ? null : actor.GetRawText();
    }

    private AgentToolCall(bool dryRun, string reason)
    {
        Detached = true;
        Reason = reason;
        TokenLabel = "";
        DryRun = dryRun;
    }

    // A call for running a tool method in-process, without the agent host: a gameplay test or a tool that composes
    // other tools passes it, cancels it with RequestCancel and reads the last progress it reported
    public static AgentToolCall CreateDetached(bool dryRun = false, string reason = "") => new AgentToolCall(dryRun,
                                                                                                             reason);

    public ulong OperationId { get; }

    public string Reason { get; }

    public string TokenLabel { get; }

    public bool DryRun { get; }

    public string? ActorJson { get; }

    public bool IsDetached => Detached;

    public bool IsCancelRequested => Detached ? DetachedCancelRequested : Game.AgentIsCancelRequested(OperationId);

    // Signalled on the script pump of the frame that sees the cancel request, so an awaited engine event can stop with it
    public CancellationToken CancellationToken => Cancellation.Token;

    public float Progress { get; private set; }

    public string ProgressMessage { get; private set; } = "";

    public void ReportProgress(float progress, string message)
    {
        Progress = progress;
        ProgressMessage = message;

        if (!Detached) {
            Game.AgentReportProgress(OperationId, progress, message);
        }
    }

    // Asks a detached call to stop, as a peer's cancel request does for a host operation; the token is signalled at once
    public void RequestCancel()
    {
        if (!Detached) {
            throw new InvalidOperationException("Only the peer of a host operation requests its cancellation");
        }

        DetachedCancelRequested = true;
        SignalCancellation();
    }

    // Checks the condition at once and then once per script frame. Throws OperationCanceledException when the agent
    // cancels the operation and AgentToolException when the time runs out; a message reports progress while it waits
    public async Task WaitUntilAsync(Func<bool> condition, int timeoutMs, string? progressMessage = null)
    {
        ArgumentNullException.ThrowIfNull(condition);
        ArgumentOutOfRangeException.ThrowIfNegative(timeoutMs);
        ScriptSynchronizationContext.VerifyCanYield();

        timespan timeout = new timespan(timeoutMs, TimePlace.Milliseconds);
        nanotime start = Game.GetPrecisionTime();
        nanotime nextProgress = start;

        while (true) {
            ThrowIfCancelRequested();

            if (condition()) {
                return;
            }

            nanotime now = Game.GetPrecisionTime();
            timespan elapsed = now - start;

            if (elapsed >= timeout) {
                throw new AgentToolException(progressMessage == null
                                                 ? "Timed out after " + timeoutMs + " ms"
                                                 : "Timed out after " + timeoutMs + " ms: " + progressMessage);
            }

            if (progressMessage != null && now >= nextProgress) {
                ReportProgress(timeoutMs == 0 ? 0.0f : (float)elapsed.milliseconds / timeoutMs, progressMessage);
                nextProgress = now + WaitProgressInterval;
            }

            // A continuation posted to the script context runs on the next engine frame
            await Task.Yield();
        }
    }

    // Throws OperationCanceledException once the agent asked to cancel, which ends the operation as cancelled
    public void ThrowIfCancelRequested()
    {
        if (!Cancellation.IsCancellationRequested && IsCancelRequested) {
            SignalCancellation();
        }

        Cancellation.Token.ThrowIfCancellationRequested();
    }

    // Polls the host once per frame for as long as the tool task runs, because the host only records the request
    internal async Task WatchCancellation(Task task)
    {
        while (!task.IsCompleted && !Cancellation.IsCancellationRequested) {
            await Task.Yield();

            // A released host has already ended every operation it held
            if (!task.IsCompleted && (!Game.AgentAvailable || IsCancelRequested)) {
                SignalCancellation();
            }
        }
    }

    // Token callbacks run here on the script thread, so the awaits they release resume in the script context rather
    // than on a pool thread
    private void SignalCancellation() => Cancellation.Cancel();
}

// Turns [AgentTool] methods into agent host tools. Declarations are validated on every start, so a wrong signature
// fails in a build without the agent interface too; registration happens only where the host runs
public static class AgentTools
{
    private const BindingFlags ToolMethodFlags = BindingFlags.Static | BindingFlags.Instance | BindingFlags.Public |
                                                 BindingFlags.NonPublic | BindingFlags.DeclaredOnly;

    internal static void RegisterDeclaredTools(List<DeclaredTool> tools)
    {
        if (!Game.AgentAvailable) {
            return;
        }

        foreach (DeclaredTool tool in tools) {
            Game.AgentRegisterTool(tool.Name, tool.DescriptorJson, tool.Run);
        }
    }

    internal static List<DeclaredTool> CollectDeclaredTools(Assembly assembly)
    {
        List<DeclaredTool> tools = new List<DeclaredTool>();
        HashSet<string> names = new HashSet<string>(StringComparer.Ordinal);

        foreach (Type type in ScriptTypes.GetAll(assembly)) {
            foreach (MethodInfo method in type.GetMethods(ToolMethodFlags)) {
                AgentToolAttribute? attr = method.GetCustomAttribute<AgentToolAttribute>();

                if (attr == null) {
                    continue;
                }

                DeclaredTool tool = new DeclaredTool(method, attr);

                if (!names.Add(tool.Name)) {
                    throw new InvalidOperationException("AgentTool name is declared more than once: " + tool.Name);
                }

                tools.Add(tool);
            }
        }

        return tools;
    }

    internal static string ReadString(JsonElement value)
    {
        return value.GetString() ?? throw new InvalidOperationException("Agent call field is not a string");
    }

    internal sealed class DeclaredTool
    {
        private readonly MethodInfo Method;
        private readonly ParameterInfo[] Parameters;
        private readonly PropertyInfo? TaskResult;

        internal DeclaredTool(MethodInfo method, AgentToolAttribute attr)
        {
            string methodName = method.DeclaringType?.FullName + "." + method.Name;
            Type returnType = method.ReturnType;

            if (!method.IsStatic || method.IsGenericMethodDefinition) {
                throw new InvalidOperationException("AgentTool method must be static and not generic: " + methodName);
            }

            Type? genericReturn = returnType.IsGenericType ? returnType.GetGenericTypeDefinition() : null;
            bool returnsValueTask = returnType == typeof(ValueTask) || genericReturn == typeof(ValueTask<>);
            bool returnsOtherTask = typeof(Task).IsAssignableFrom(returnType) && returnType != typeof(Task) &&
                                    genericReturn != typeof(Task<>);

            if (returnsValueTask || returnsOtherTask) {
                throw new InvalidOperationException("AgentTool method must return a value, void, Task or Task<T>: " +
                                                    methodName);
            }

            Method = method;
            Parameters = method.GetParameters();
            TaskResult = genericReturn == typeof(Task<>) ? returnType.GetProperty("Result") : null;
            Name = attr.Name;

            JsonObject properties = new JsonObject();
            JsonArray required = new JsonArray();
            bool hasCallParameter = false;

            foreach (ParameterInfo parameter in Parameters) {
                if (parameter.ParameterType == typeof(AgentToolCall)) {
                    if (hasCallParameter) {
                        throw new InvalidOperationException(
                            "AgentTool method takes at most one AgentToolCall parameter: " + methodName);
                    }

                    hasCallParameter = true;
                    continue;
                }

                string name = GetParameterName(parameter, methodName);

                if (parameter.ParameterType.IsByRef) {
                    throw new InvalidOperationException("AgentTool parameter must be passed by value: " + methodName +
                                                        " " + name);
                }

                properties[name] = MakeParameterSchema(parameter, methodName + " " + name);

                if (!parameter.HasDefaultValue) {
                    required.Add(name);
                }
            }

            JsonObject schema = new JsonObject {
                ["type"] = "object",
                ["properties"] = properties,
                ["additionalProperties"] = false,
            };

            if (required.Count != 0) {
                schema["required"] = required;
            }

            JsonObject descriptor = new JsonObject {
                ["title"] = attr.Title,
                ["description"] = attr.Description,
                ["group"] = attr.Group,
                ["scope"] = attr.Scope.ToString().ToLowerInvariant(),
                ["readOnly"] = attr.ReadOnly,
                ["destructive"] = attr.Destructive,
                ["idempotent"] = attr.Idempotent,
                ["supportsDryRun"] = attr.SupportsDryRun,
                ["inputSchema"] = schema,
            };

            DescriptorJson = descriptor.ToJsonString();
        }

        internal string Name { get; }

        internal string DescriptorJson { get; }

        // The host has validated the arguments against the schema before this runs. Every outcome ends the operation
        // exactly once, the serialization of the result included, so a defect never leaves it running
        internal void Run(ulong operationId, string argumentsJson)
        {
            try {
                object?[] args = DecodeArguments(operationId, argumentsJson, out AgentToolCall? call);
                object? result =
                    Method.Invoke(null, BindingFlags.DoNotWrapExceptions, null, args, CultureInfo.InvariantCulture);

                if (result is not Task task) {
                    Game.AgentCompleteOperation(operationId,
                                                SerializeResult(Method.ReturnType == typeof(void) ? null : result));
                    return;
                }

                if (call != null && !task.IsCompleted) {
                    ScriptExceptions.ObserveTask(call.WatchCancellation(task));
                }

                ScriptExceptions.ObserveTask(CompleteWhenDone(operationId, task));
            }
            catch (Exception ex) {
                if (!EndOperation(operationId, ex)) {
                    throw;
                }
            }
        }

        private async Task CompleteWhenDone(ulong operationId, Task task)
        {
            try {
                await task;
                Game.AgentCompleteOperation(operationId, SerializeResult(TaskResult?.GetValue(task)));
            }
            catch (Exception ex) {
                if (!EndOperation(operationId, ex)) {
                    throw;
                }
            }
        }

        // Returns true for an expected outcome, which ends here; a defect also fails the operation and then propagates
        // to the script error report
        private static bool EndOperation(ulong operationId, Exception ex)
        {
            if (ex is AgentToolException) {
                Game.AgentFailOperation(operationId, ex.Message);
                return true;
            }

            if (ex is OperationCanceledException) {
                // A released host has already ended every operation it held and cancelled the watched tokens
                if (!Game.AgentAvailable) {
                    return true;
                }

                if (Game.AgentIsCancelRequested(operationId)) {
                    Game.AgentCancelOperation(operationId, ex.Message);
                    return true;
                }
            }

            Game.AgentFailOperation(operationId, ex.Message);
            return false;
        }

        private object?[] DecodeArguments(ulong operationId, string argumentsJson, out AgentToolCall? call)
        {
            using JsonDocument document = JsonDocument.Parse(argumentsJson);
            JsonElement arguments = document.RootElement;
            object?[] values = new object?[Parameters.Length];

            call = null;

            for (int i = 0; i < Parameters.Length; i++) {
                ParameterInfo parameter = Parameters[i];

                if (parameter.ParameterType == typeof(AgentToolCall)) {
                    call = new AgentToolCall(operationId, Game.AgentGetCallInfo(operationId));
                    values[i] = call;
                }
                else if (arguments.TryGetProperty(GetParameterName(parameter, Name), out JsonElement value)) {
                    values[i] = DecodeValue(value, parameter.ParameterType);
                }
                else {
                    values[i] = parameter.DefaultValue;
                }
            }

            return values;
        }
    }

    private static string GetParameterName(ParameterInfo parameter, string methodName)
    {
        return parameter.Name ?? throw new InvalidOperationException("AgentTool parameter has no name: " + methodName);
    }

    private static JsonObject MakeParameterSchema(ParameterInfo parameter, string context)
    {
        Type type = parameter.ParameterType;
        (double Minimum, double Maximum)? integerRange = GetIntegerRange(type);
        JsonObject schema;

        if (type == typeof(bool)) {
            schema = new JsonObject { ["type"] = "boolean" };
        }
        else if (type == typeof(string)) {
            schema = new JsonObject { ["type"] = "string" };
        }
        else if (type.IsEnum) {
            JsonArray names = new JsonArray();

            foreach (string name in Enum.GetNames(type)) {
                names.Add(name);
            }

            schema = new JsonObject { ["type"] = "string", ["enum"] = names };
        }
        else if (type == typeof(float) || type == typeof(double)) {
            schema = new JsonObject { ["type"] = "number" };
        }
        else if (integerRange is(double minimum, double maximum)) {
            schema = new JsonObject { ["type"] = "integer", ["minimum"] = minimum, ["maximum"] = maximum };
        }
        else {
            throw new InvalidOperationException("AgentTool parameter type is not supported: " + context + " " +
                                                type.FullName);
        }

        AgentToolArgAttribute? arg = parameter.GetCustomAttribute<AgentToolArgAttribute>();

        if (arg == null) {
            return schema;
        }

        schema["description"] = arg.Description;

        if (!double.IsNaN(arg.Minimum) || !double.IsNaN(arg.Maximum)) {
            if (integerRange == null && type != typeof(float) && type != typeof(double)) {
                throw new InvalidOperationException("AgentToolArg bounds apply to numeric parameters only: " + context);
            }

            double lower = integerRange?.Minimum ?? double.NegativeInfinity;
            double upper = integerRange?.Maximum ?? double.PositiveInfinity;

            // Bounds narrow the parameter type, so every admitted value still converts to it
            if (!double.IsNaN(arg.Minimum)) {
                if (arg.Minimum < lower || arg.Minimum > upper) {
                    throw new InvalidOperationException("AgentToolArg minimum is outside the parameter type: " +
                                                        context);
                }

                schema["minimum"] = arg.Minimum;
            }

            if (!double.IsNaN(arg.Maximum)) {
                if (arg.Maximum < lower || arg.Maximum > upper) {
                    throw new InvalidOperationException("AgentToolArg maximum is outside the parameter type: " +
                                                        context);
                }

                schema["maximum"] = arg.Maximum;
            }
        }

        return schema;
    }

    // JSON numbers beyond 2^53 lose precision in many agent clients, so 64-bit ranges stop there
    private static (double Minimum, double Maximum)? GetIntegerRange(Type type)
    {
        const double maxSafeInteger = 9007199254740991.0;

        if (type == typeof(sbyte)) {
            return (sbyte.MinValue, sbyte.MaxValue);
        }

        if (type == typeof(byte)) {
            return (byte.MinValue, byte.MaxValue);
        }

        if (type == typeof(short)) {
            return (short.MinValue, short.MaxValue);
        }

        if (type == typeof(ushort)) {
            return (ushort.MinValue, ushort.MaxValue);
        }

        if (type == typeof(int)) {
            return (int.MinValue, int.MaxValue);
        }

        if (type == typeof(uint)) {
            return (uint.MinValue, uint.MaxValue);
        }

        if (type == typeof(long)) {
            return (-maxSafeInteger, maxSafeInteger);
        }

        if (type == typeof(ulong)) {
            return (0, maxSafeInteger);
        }

        return null;
    }

    private static object DecodeValue(JsonElement value, Type type)
    {
        if (type == typeof(bool)) {
            return value.GetBoolean();
        }

        if (type == typeof(string)) {
            return ReadString(value);
        }

        if (type.IsEnum) {
            return Enum.Parse(type, ReadString(value), false);
        }

        if (type == typeof(float)) {
            return (float)value.GetDouble();
        }

        if (type == typeof(double)) {
            return value.GetDouble();
        }

        return Convert.ChangeType(value.GetInt64(), type, CultureInfo.InvariantCulture);
    }

    // Results follow the protocol's camelCase member names, whatever the C# property names are
    private static readonly JsonSerializerOptions ResultOptions =
        new JsonSerializerOptions { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };

    private static string SerializeResult(object? value)
    {
        return value == null ? "null" : JsonSerializer.Serialize(value, value.GetType(), ResultOptions);
    }
}
