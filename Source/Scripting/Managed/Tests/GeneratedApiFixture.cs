namespace FOnline;

using System;

// The fixture records registration and fallback calls; unrelated native operations fail explicitly
internal static class Native
{
    public static readonly System.Collections.Generic.List<string> RegisteredFunctions = new();
    public static readonly System.Collections.Generic.List<string> RegisteredRemoteCalls = new();
    public static void RegisterGlobalScriptFunc(string name, string attribute, string[] parameters, string result,
                                                Delegate handler) => RegisteredFunctions.Add(name + ":" + attribute);
    public static readonly System.Collections.Generic.List<Delegate> RegisteredRemoteCallHandlers = new();
    public static readonly System.Collections.Generic.List<int> RegisteredRemoteCallParameterCounts = new();
    public static void RegisterRemoteCallHandler(string name, int parameters, Delegate handler)
    {
        RegisteredRemoteCalls.Add(name);
        RegisteredRemoteCallHandlers.Add(handler);
        RegisteredRemoteCallParameterCounts.Add(parameters);
    }
    public static string GetEntityName(IntPtr entity) => "Player";
    public static long GetEntityId(IntPtr entity) => 12;
    public static void AcquireEntityReference(IntPtr entity)
    {
    }
    public static void ReleaseEntityReference(IntPtr entity)
    {
    }
    public static int FallbackCalls;
    public static bool InvokeScriptFunc(string name, object?[] args)
    {
        FallbackCalls++;
        return false;
    }
    public static string LastLog = "";
    public static void Log(string text)
    {
        LastLog = text;
    }
    public static int ReportedExceptions;
    public static void ReportException(Exception exception)
    {
        System.Threading.Interlocked.Increment(ref ReportedExceptions);
    }
    public static int ContinuationSignals;
    public static void SignalContinuationsReady() => ContinuationSignals++;
    public static string LastContinuationName = "";
    public static void RunScriptContinuation(Action continuation)
    {
        LastContinuationName = ScriptEntryNames.Describe(continuation);
        continuation();
    }
    public static object? InvokeCallback(Delegate handler, object?[] args) => handler.DynamicInvoke(args);
    public static short HdirToMdir(sbyte value) => throw new NotSupportedException();
    public static sbyte MdirHex(short value) => throw new NotSupportedException();
    public static short MdirRotateHex(short value, int steps) => throw new NotSupportedException();
    public static short MdirReverse(short value) => throw new NotSupportedException();
}

public class Entity
{
}
public class Critter : Entity
{
}
public class Player : Entity
{
}

// Model the strong root held by a client cache slot without loading the native interop
internal static class WrapperCaches
{
    internal static readonly Entity?[] Slots = new Entity?[1];
    internal static void Clear() => Array.Clear(Slots);
}

public static partial class Game
{
    public static void Log(string text) => Native.Log(text);
    internal static timespan LastTimerDuration;
    internal static System.Action? LastTimerCallback;

    public static void StartTimeEvent(timespan duration, System.Action callback)
    {
        LastTimerDuration = duration;
        LastTimerCallback = callback;
    }
}

public enum CritterProperty
{
    Strength = 7
}
public enum TextPackName
{
    Game
}
public readonly struct hstring
{
    private readonly string text;
    public hstring(string text)
    {
        this.text = text;
    }
    public static hstring FromString(string text) => new hstring(text);
    public override string ToString() => text;
}

public partial struct timespan
{
    public long value;
    public timespan(long value)
    {
        this.value = value;
    }
}
public partial struct synctime
{
    public long value;
    public synctime(long value)
    {
        this.value = value;
    }
}
public partial struct nanotime
{
    public long value;
    public nanotime(long value)
    {
        this.value = value;
    }
}
public partial struct ident
{
    public long value;
}
public partial struct ucolor
{
    public uint value;
}
public static partial class Game
{
    public static int MapDirCount { get; set; } = 6;
}
public partial struct hdir
{
    public sbyte value;
}
public partial struct mdir
{
    public short angle;
}
public partial struct ipos8
{
    public sbyte x, y;
}
public partial struct ipos16
{
    public short x, y;
}
public partial struct frect
{
    public float x, y, width, height;
}
public partial struct ipos
{
    public int x, y;
    public ipos(int x, int y)
    {
        this.x = x;
        this.y = y;
    }
}
public partial struct fpos
{
    public float x, y;
    public fpos(float x, float y)
    {
        this.x = x;
        this.y = y;
    }
}
public partial struct isize
{
    public int width, height;
}
public partial struct fsize
{
    public float width, height;
}
public partial struct irect
{
    public int x, y, width, height;
}
public partial struct mpos
{
    public short x, y;
    public mpos(int x, int y)
    {
        this.x = (short)x;
        this.y = (short)y;
    }
}
public partial struct msize
{
    public short width, height;
}
public partial struct TextPackKey
{
    public TextPackName Collection;
    public hstring Key1, Key2, Key3;
    public TextPackKey(TextPackName collection, hstring key1, hstring key2, hstring key3)
    {
        Collection = collection;
        Key1 = key1;
        Key2 = key2;
        Key3 = key3;
    }
}
public delegate void Callback_void_ulong_string(ulong arg0, string arg1);
public static partial class Game
{
    public static bool AgentAvailable { get; set; }
    public static readonly System.Collections.Generic
        .Dictionary<string, (string Descriptor, Callback_void_ulong_string? Handler)> RegisteredAgentTools = new();
    public static readonly System.Collections.Generic.Dictionary<ulong, string> CompletedAgentOperations = new();
    public static readonly System.Collections.Generic.Dictionary<ulong, string> FailedAgentOperations = new();
    internal static string AgentCallInfo = "";
    public static void AgentRegisterTool(string name, string descriptorJson, Callback_void_ulong_string? handler) =>
        RegisteredAgentTools.Add(name, (descriptorJson, handler));
    public static void AgentCompleteOperation(ulong operationId,
                                              string resultJson) => CompletedAgentOperations.Add(operationId,
                                                                                                 resultJson);
    public static void AgentFailOperation(ulong operationId, string error) => FailedAgentOperations.Add(operationId,
                                                                                                        error);
    public static readonly System.Collections.Generic.Dictionary<ulong, string> CancelledAgentOperations = new();
    public static readonly System.Collections.Generic.HashSet<ulong> CancelRequestedAgentOperations = new();
    public static readonly System.Collections.Generic
        .List<(ulong OperationId, float Progress, string Message)> AgentProgress = new();
    internal static long PrecisionTimeNs;
    public static void AgentCancelOperation(ulong operationId,
                                            string message) => CancelledAgentOperations.Add(operationId, message);
    public static string AgentGetCallInfo(ulong operationId) => AgentCallInfo;
    public static bool
    AgentIsCancelRequested(ulong operationId) => CancelRequestedAgentOperations.Contains(operationId);
    public static nanotime GetPrecisionTime() => new nanotime(PrecisionTimeNs);
    public static void AgentReportProgress(ulong operationId, float progress,
                                           string message) => AgentProgress.Add((operationId, progress, message));
}
