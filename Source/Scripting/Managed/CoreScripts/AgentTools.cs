namespace FOnline;

using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Nodes;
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

// Fails the operation with its message as an expected outcome; any other exception fails it too and is reported as a
// script error
public sealed class AgentToolException : Exception
{
    public AgentToolException(string message) : base(message)
    {
    }
}

// The call an [AgentTool] method serves, passed to a parameter of this type instead of a tool argument
public sealed class AgentToolCall
{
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

    public ulong OperationId { get; }

    public string Reason { get; }

    public string TokenLabel { get; }

    public bool DryRun { get; }

    public string? ActorJson { get; }

    public bool IsCancelRequested => Game.AgentIsCancelRequested(OperationId);

    public void ReportProgress(float progress, string message) => Game.AgentReportProgress(OperationId, progress,
                                                                                           message);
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

        foreach (Type type in assembly.GetTypes()) {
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

        // The host has validated the arguments against the schema before this runs
        internal void Run(ulong operationId, string argumentsJson)
        {
            object ? result;

            try {
                object?[] args = DecodeArguments(operationId, argumentsJson);
                result =
                    Method.Invoke(null, BindingFlags.DoNotWrapExceptions, null, args, CultureInfo.InvariantCulture);
            }
            catch (AgentToolException ex) {
                Game.AgentFailOperation(operationId, ex.Message);
                return;
            }
            catch (Exception ex) {
                Game.AgentFailOperation(operationId, ex.Message);
                throw;
            }

            if (result is Task task) {
                ScriptExceptions.ObserveTask(CompleteWhenDone(operationId, task));
                return;
            }

            Game.AgentCompleteOperation(operationId,
                                        SerializeResult(Method.ReturnType == typeof(void) ? null : result));
        }

        private async Task CompleteWhenDone(ulong operationId, Task task)
        {
            try {
                await task;
            }
            catch (AgentToolException ex) {
                Game.AgentFailOperation(operationId, ex.Message);
                return;
            }
            catch (Exception ex) {
                Game.AgentFailOperation(operationId, ex.Message);
                throw;
            }

            Game.AgentCompleteOperation(operationId, SerializeResult(TaskResult?.GetValue(task)));
        }

        private object?[] DecodeArguments(ulong operationId, string argumentsJson)
        {
            using JsonDocument document = JsonDocument.Parse(argumentsJson);
            JsonElement arguments = document.RootElement;
            object?[] values = new object?[Parameters.Length];

            for (int i = 0; i < Parameters.Length; i++) {
                ParameterInfo parameter = Parameters[i];

                if (parameter.ParameterType == typeof(AgentToolCall)) {
                    values[i] = new AgentToolCall(operationId, Game.AgentGetCallInfo(operationId));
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
