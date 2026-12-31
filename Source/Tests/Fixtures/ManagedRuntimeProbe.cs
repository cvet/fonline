namespace EngineTests;

using System;
using System.Collections;
using System.Collections.Generic;
using System.Threading;
using System.Threading.Tasks;
using FOnline;

public static class ManagedRuntimeProbe
{
    private static TaskCompletionSource<bool>? TimerGate;
    private static int TimerStarts;
    private static int TimerFinishes;
    private static int TimerMode;
    private static long TimerFinishFrame;
    private static long TimerFirstFinishFrame;
    private static long TimerSecondStartFrame;
    private static int TimerErrorsBefore;

#if SERVER
    [CallableFromNative]
    internal static long ReadPackagedSetting() => Settings.PackagedProbe.Value;

    [PropertyMigrator]
    internal static bool RewriteStoredText(ref string value, DatabaseDocument document)
    {
        value = "managed " + value;
        return true;
    }

    [ProtoMigrator]
    internal static bool RewriteStoredProto(ref hstring value, DatabaseDocument document)
    {
        value = new hstring("UnitTestRat");
        return true;
    }
#endif

    [CallableFromNative]
    internal static uint StartAwaitedTimer(int mode)
    {
        TimerGate = new TaskCompletionSource<bool>();
        TimerStarts = 0;
        TimerFinishes = 0;
        TimerMode = mode;
        TimerFinishFrame = 0;
        TimerFirstFinishFrame = 0;
        TimerSecondStartFrame = 0;
        TimerErrorsBefore = ScriptExceptions.GlobalCount;
        return Game.StartTimeEvent(new timespan(1_000_000L),
                                   new timespan(mode == 3 ? 0L : 1_000_000_000L),
                                   AwaitedTimer);
    }

    [CallableFromNative]
    internal static uint QueueAwaitedTimer()
    {
        return Game.StartTimeEvent(new timespan(30_000_000_000L), AwaitedTimer);
    }

    [CallableFromNative]
    internal static void ReleaseAwaitedTimer()
    {
        Invariant.Verify(TimerGate != null, "Timer gate must be initialized");
        TimerGate.SetResult(true);
    }

    [CallableFromNative]
    internal static Task<int> GetCompletedTaskValue() => Task.FromResult(42);

    [CallableFromNative]
    internal static Task<string> GetCompletedTaskText() => Task.FromResult("completed");

    [CallableFromNative]
    internal static int GetTimerStarts() => TimerStarts;

    [CallableFromNative]
    internal static int GetTimerFinishes() => TimerFinishes;

    [CallableFromNative]
    internal static int GetTimerErrors() => ScriptExceptions.GlobalCount - TimerErrorsBefore;

    [CallableFromNative]
    internal static long GetTimerFinishFrame() => TimerFinishFrame;

    [CallableFromNative]
    internal static long GetTimerFirstFinishFrame() => TimerFirstFinishFrame;

    [CallableFromNative]
    internal static long GetTimerSecondStartFrame() => TimerSecondStartFrame;

    [TimeEvent]
    internal static Task AwaitedTimer(TimeEventContext context)
    {
        int waitingById = Game.CountTimeEvent(context.GetId(), excludeExecuting: true);
        int activeById = Game.CountTimeEvent(context.GetId());
        int waitingByCallback = Game.CountTimeEvent(AwaitedTimer, excludeExecuting: true);
        int activeByCallback = Game.CountTimeEvent(AwaitedTimer, excludeExecuting: false);
        Invariant.Verify(waitingById == 0 && waitingByCallback == 0 && activeById == 1 && activeByCallback == 1,
                         "Running timer count must honor excludeExecuting");

        return RunAwaitedTimer(context);
    }

    private static async Task RunAwaitedTimer(TimeEventContext context)
    {
        TimerStarts++;

        if (TimerStarts == 2) {
            TimerSecondStartFrame = Game.FrameTime.value;
        }

        if (TimerMode == 9 || TimerMode == 10) {
            context.SetData("before await");
            context.Repeat(new timespan(5_000_000_000L));
        }

        Invariant.Verify(TimerGate != null, "Timer gate must be initialized");
        await TimerGate.Task;
        TimerFinishes++;
        TimerFinishFrame = Game.FrameTime.value;

        if (TimerFinishes == 1) {
            TimerFirstFinishFrame = TimerFinishFrame;
        }

        if (TimerMode == 1 || TimerMode == 6 || TimerMode == 8) {
            context.SetData("after await");
            context.Repeat(new timespan(5_000_000_000L));
        }
        else if (TimerMode == 2 || TimerMode == 10) {
            context.Stop();
        }

        if (TimerMode == 4 || TimerMode == 8 || TimerMode == 9 || TimerMode == 10) {
            throw new InvalidOperationException("Awaited timer probe failure");
        }
    }

#if SERVER
    [CallableFromNative]
    internal static uint StartAwaitedCritterTimer(Critter owner)
    {
        TimerGate = new TaskCompletionSource<bool>();
        TimerStarts = 0;
        TimerFinishes = 0;
        TimerFinishFrame = 0;
        TimerFirstFinishFrame = 0;
        TimerSecondStartFrame = 0;
        TimerMode = 0;
        return owner.StartTimeEvent(new timespan(1_000_000L), new timespan(1_000_000_000L), AwaitedCritterTimer);
    }

    [TimeEvent]
    internal static Task AwaitedCritterTimer(Critter owner, TimeEventContext context)
    {
        int waitingById = owner.CountTimeEvent(context.GetId(), excludeExecuting: true);
        int activeById = owner.CountTimeEvent(context.GetId());
        int waitingByCallback = owner.CountTimeEvent(AwaitedCritterTimer, excludeExecuting: true);
        int activeByCallback = owner.CountTimeEvent(AwaitedCritterTimer, excludeExecuting: false);
        Invariant.Verify(waitingById == 0 && waitingByCallback == 0 && activeById == 1 && activeByCallback == 1,
                         "Running entity timer count must honor excludeExecuting");

        return RunAwaitedTimer(context);
    }
#endif

    private static int InitCalls;
#if SERVER
    private static int CritterInitCalls;
    private static long LastCritterId;
    private static TaskCompletionSource? SnapshotGate;
    private static int SnapshotResumed;
    private static int SnapshotTimerCalls;
    private static TaskCompletionSource? PendingRemoteCall;

    [ServerRemoteCall]
    internal static Task UnitTestRuntimeRpc(Player player)
    {
        // An ownerless nested RPC must not inherit or release this invocation's completion
        RemoteCall.Loopback(null, "UnitTestRuntimeGenericRpc");
        PendingRemoteCall = new TaskCompletionSource();
        return PendingRemoteCall.Task;
    }

    [CallableFromNative]
    internal static void FinishRuntimeRpc(int outcome)
    {
        TaskCompletionSource pending =
            PendingRemoteCall ?? throw new InvalidOperationException("No pending runtime RPC probe");
        PendingRemoteCall = null;

        if (outcome == 0) {
            pending.SetResult();
        }
        else if (outcome == 1) {
            pending.SetCanceled();
        }
        else {
            pending.SetException(new InvalidOperationException("Deferred runtime RPC probe failure"));
        }
    }

    [CallableFromNative]
    internal static void FinishRuntimeRpcOffThread(int outcome)
    {
        Task.Run(() => FinishRuntimeRpc(outcome)).GetAwaiter().GetResult();
    }

    [CallableFromNative]
    internal static void RaceRuntimeRpcCompletionWithTeardown()
    {
        using ManualResetEventSlim start = new();
        Task worker = Task.Run(() =>
                               {
                                   start.Wait();
                                   FinishRuntimeRpc(0);
                               });
        start.Set();
        Native.BeginBackendTeardown();
        worker.GetAwaiter().GetResult();
    }

    [CallableFromNative]
    internal static int GetRuntimeScriptErrors() => ScriptExceptions.GlobalCount;

    private static int GenericRpcFinishes;

    [ServerRemoteCall]
    internal static async Task<int> UnitTestRuntimeGenericRpc(Player player)
    {
        await Task.Yield();
        GenericRpcFinishes++;
        return 73;
    }

    [CallableFromNative]
    internal static int GetGenericRpcFinishes() => GenericRpcFinishes;

    [ServerRemoteCall]
    internal static Task
    UnitTestRuntimeImmediateCanceledRpc(Player player) => Task.FromCanceled(new CancellationToken(true));

    [ServerRemoteCall]
    internal static Task UnitTestRuntimeImmediateSuccessRpc(Player player) => Task.CompletedTask;

    [CallableFromNative]
    internal static long MeasureRuntimeRpcMetadataLookups()
    {
        RemoteCall.Loopback(null, "UnitTestRuntimeRpc");
        FinishRuntimeRpc(0);
        InteropProbe.Counters start = InteropProbe.Counters.Read(true);

        try {
            RemoteCall.Loopback(null, "UnitTestRuntimeRpc");
            FinishRuntimeRpc(0);
            return InteropProbe.Counters.Read(true).Since(start).MetadataLookups;
        }
        finally {
            _ = InteropProbe.Counters.Read(false);
        }
    }

    private const int PropertyCallbackSlots = 22;
    private static readonly int[] PropertyCalls = new int[PropertyCallbackSlots];
    private static readonly int[] PropertyValues = new int[PropertyCallbackSlots];
    private static readonly int[] PropertyCompletions = new int[PropertyCallbackSlots];
    private static readonly int[] PropertyReverseIndices = new int[PropertyCallbackSlots];
    private static readonly int[] PropertyReverseIdentities = new int[PropertyCallbackSlots];
    private static readonly long[] PropertyOwners = new long[PropertyCallbackSlots];
    private static readonly string?[] PropertyFailures = new string?[PropertyCallbackSlots];
#endif

    [ModuleInit]
    internal static void Init()
    {
        InitCalls++;
#if SERVER
        Game.OnCritterInit.Subscribe(OnCritterInit);
        Game.AddPropertySetter(CritterProperty.RuntimeStoredText,
                               (Critter owner, ref string value) =>
                               {
                                   PropertySetterCalls++;
                                   value = "set:" + value;
                               });
        Game.SetPropertyGetter(CritterProperty.RuntimeVirtualText,
                               (Critter owner) =>
                               {
                                   PropertyGetterCalls++;
                                   return "get:" + owner.RuntimeStoredText;
                               });

        // The first result already exceeds the raw reader's buffer. Each extra evaluation changes its length
        List<int> steps = new List<int>(new int[128]);
        Game.SetPropertyGetter(CritterProperty.RuntimeVirtualSteps,
                               (Critter owner) =>
                               {
                                   steps.Add(steps.Count);
                                   return steps;
                               });
#endif
    }

#if SERVER
    [CallableFromNative]
    internal static async Task WaitForSnapshotGate()
    {
        SnapshotGate = new TaskCompletionSource();
        await SnapshotGate.Task;
        SnapshotResumed++;
    }

    [CallableFromNative]
    internal static void ReleaseSnapshotGate()
    {
        TaskCompletionSource completion =
            SnapshotGate ?? throw new InvalidOperationException("Snapshot gate was not started");
        completion.SetResult();
    }

    [CallableFromNative]
    internal static void CancelSnapshotGate()
    {
        TaskCompletionSource completion =
            SnapshotGate ?? throw new InvalidOperationException("Snapshot gate was not started");
        completion.SetCanceled();
    }

    [CallableFromNative]
    internal static int GetSnapshotResumed() => SnapshotResumed;

    [TimeEvent]
    internal static void OnSnapshotTimer() => SnapshotTimerCalls++;

    [TimeEvent]
    internal static void OnSnapshotCritterTimer(Critter critter)
    {
        if (critter.IsDestroyed) {
            throw new InvalidOperationException("Restored timer owner is destroyed");
        }
        SnapshotTimerCalls++;
    }

    [CallableFromNative]
    internal static int GetSnapshotTimerCalls() => SnapshotTimerCalls;

    private static int PropertySetterCalls;
    private static int PropertyGetterCalls;

    [CallableFromNative]
    internal static string ProbePropertyBridge(Critter owner)
    {
        int setters = PropertySetterCalls;
        int getters = PropertyGetterCalls;
        owner.RuntimeStoredText = "probe";
        string result = owner.RuntimeStoredText + "|" + owner.RuntimeVirtualText;
        return result + "|" + (PropertySetterCalls - setters) + "|" + (PropertyGetterCalls - getters);
    }

    [Event]
    internal static void OnCritterInit(Critter critter, bool firstTime)
    {
        CritterInitCalls++;
        LastCritterId = critter.Id.value;
    }

    [Event]
    internal static EventResult StopStartChain() => EventResult.StopChain;

    // Exercise both bridge entries directly. The generated view only exposes subscriptions
    [CallableFromNative]
    internal static bool RejectScriptStart(int eventId, int frameSize, bool indexed)
    {
        try {
            if (indexed) {
                ScalarCallFrame frame = default;
                Native.FireEventIndexed(eventId, IntPtr.Zero, ref frame[0], frameSize);
            }
            else {
                Native.FireEventBoxed(eventId, IntPtr.Zero, Array.Empty<object?>());
            }
        }
        catch (NativeCallException ex)
            when (ex.Message.Contains("Only the engine can fire an exported event", StringComparison.Ordinal)) {
            return true;
        }

        return false;
    }

    [CallableFromNative]
    internal static void SubscribeStartGate() => Game.OnStart.Subscribe(StopStartChain);

    [CallableFromNative]
    internal static void UnsubscribeStartGate(bool all)
    {
        if (all) {
            Game.OnStart.UnsubscribeAll();
        }
        else {
            Game.OnStart.Unsubscribe(StopStartChain);
        }
    }

    [CallableFromNative]
    internal static int RegistryAnyUncovered(long playerId, long npcId, long otherNpcId)
    {
        Critter? player = Game.GetCritter(new ident(playerId));
        Critter? npc = Game.GetCritter(new ident(npcId));
        Critter? otherNpc = Game.GetCritter(new ident(otherNpcId));
        if (player == null || npc == null || otherNpc == null) {
            return -1;
        }
        if (Game.IsEntityLocked(player) || Game.IsEntityLocked(npc) || Game.IsEntityLocked(otherNpc)) {
            return -2;
        }

        List<Critter> values = Game.GetCritters(CritterFindType.Any);
        if (values.Count != 3 || !values.Contains(player) || !values.Contains(npc) || !values.Contains(otherNpc)) {
            return -3;
        }
        if (Game.IsEntityLocked(player) || Game.IsEntityLocked(npc) || Game.IsEntityLocked(otherNpc)) {
            return -4;
        }
        return 0;
    }

    [CallableFromNative]
    internal static string RegistryUncoveredFailure(int query, long npcId)
    {
        Critter? npc = Game.GetCritter(new ident(npcId));
        if (npc == null || Game.IsEntityLocked(npc)) {
            return "INVALID_FIXTURE_COVER";
        }
        try {
            if (query == 10) {
                return "NO_EXCEPTION:" + npc.ControlledByPlayer;
            }
            return "NO_EXCEPTION:" + RegistrySelectedCritters(query).Count;
        }
        catch (InvalidOperationException exception) {
            return exception.GetType().Name + "|" + exception.Message;
        }
    }

    [CallableFromNative]
    internal static List<long> RegistryCoveredIds(int query)
    {
        List<long> result = new List<long>();
        foreach (Critter critter in RegistrySelectedCritters(query)) {
            result.Add(critter.Id.value);
        }
        return result;
    }

    private static List<Critter> RegistrySelectedCritters(int query) => query switch {
        0 => Game.GetCritters(CritterFindType.Any),
        1 => Game.GetCritters(CritterFindType.Players),
        2 => Game.GetCritters(CritterFindType.NonPlayers),
        3 => Game.GetAllNpc(),
        4 => Game.GetAllNpc("UnitTestRat".hstr()),
        5 => Game.GetAllNpc(Game.GetProtoCritter("UnitTestRat".hstr())),
        _ => throw new InvalidOperationException("Unknown registry fixture query"),
    };

    [CallableFromNative]
    internal static int TestConditionalDatabaseRecords()
    {
        hstring collection = "test_collection".hstr();
        ident id = new ident(1234511);
        Dictionary<string, string> first = new Dictionary<string, string> { { "Name", "First" }, { "Probe", "Other" } };
        Dictionary<string, string> second = new Dictionary<string, string> { { "Name", "Second" } };
        SinglePassDictionary<string, string> record = new SinglePassDictionary<string, string>(first);

        if (!Game.DbTryInsertRecord(collection, id, record)) {
            return -1;
        }
        if (record.Enumerations != 1 || Game.DbGetRecord(collection, id)["Probe"] != "Other") {
            return -12;
        }
        if (Game.DbTryInsertRecord(collection, id, second)) {
            return -2;
        }
        if (Game.DbGetRecord(collection, id)["Name"] != "First") {
            return -3;
        }
        if (!Game.DbCompareExchangeRecordString(collection, id, "Name", "First", "Advanced")) {
            return -4;
        }
        if (Game.DbCompareExchangeRecordString(collection, id, "Name", "First", "Wrong")) {
            return -5;
        }
        if (Game.DbCompareExchangeRecordString(collection, id, "Missing", "", "Wrong")) {
            return -6;
        }

        collection = "test_strings".hstr();
        string key = "conditional-key";

        if (!Game.DbTryInsertRecord(collection, key, first)) {
            return -7;
        }
        if (Game.DbTryInsertRecord(collection, key, second)) {
            return -8;
        }
        if (!Game.DbCompareExchangeRecordString(collection, key, "Name", "First", "Advanced")) {
            return -9;
        }
        if (Game.DbCompareExchangeRecordString(collection, key, "Name", "First", "Wrong")) {
            return -10;
        }
        if (Game.DbGetRecord(collection, key)["Name"] != "Advanced") {
            return -11;
        }

        if (!Game.DbCompareExchangeStoredString(collection, "stored-key", "Owner", "", "First")) {
            return -12;
        }
        if (Game.DbCompareExchangeStoredString(collection, "stored-key", "Owner", "", "Second")) {
            return -13;
        }
        if (Game.DbGetRecord(collection, "stored-key")["Owner"] != "First") {
            return -14;
        }
        if (!Game.DbCompareExchangeStoredString("test_collection".hstr(), id, "Name", "Advanced", "Stored")) {
            return -15;
        }
        if (Game.DbGetRecord("test_collection".hstr(), id)["Name"] != "Stored") {
            return -16;
        }

        return 0;
    }

    [CallableFromNative]
    internal static int GetCritterInitCalls() => CritterInitCalls;

    [CallableFromNative]
    internal static long GetLastCritterId() => LastCritterId;

    [CallableFromNative]
    internal static long GetCritterId(Critter critter) => critter.Id.value;

    [CallableFromNative]
    internal static Critter? EchoCritter(Critter? critter, bool fail)
    {
        if (fail) {
            throw new InvalidOperationException("Expected entity-return failure");
        }

        return critter;
    }

    [CallableFromNative]
    internal static Critter EchoNonNullCritter(Critter critter) => critter;

    [CallableFromNative]
    internal static bool IsItemNull(Item? item) => item == null;

    [CallableFromNative]
    internal static void UpdateString(Critter first, Critter second, ref string value)
    {
        value = first.Id == second.Id ? "same:" + value : "different:" + value;
    }

    [CallableFromNative]
    internal static List<int> GetCallbackPropertyIndices() => new List<int> {
        (int)CritterProperty.Callback_Probe_Getter_Value,
        (int)CritterProperty.Callback_Probe_Deferred_Action,
        (int)CritterProperty.Callback_Probe_Alias_Action,
        (int)CritterProperty.Callback_Probe_Deferred_Task,
        (int)CritterProperty.Callback_Probe_Alias_Task,
        (int)CritterProperty.Callback_Probe_Transform_Value,
        (int)CritterProperty.Callback_Probe_With_Property,
        (int)CritterProperty.RuntimeGetter,
        (int)CritterProperty.RuntimeDeferredAction,
        (int)CritterProperty.RuntimeAliasAction,
        (int)CritterProperty.RuntimeDeferredTask,
        (int)CritterProperty.RuntimeAliasTask,
        (int)CritterProperty.RuntimeTransform,
        (int)CritterProperty.RuntimeWithProperty,
        (int)CritterProperty.RuntimeRecoveryGetter,
        (int)CritterProperty.RuntimeRecoveryDeferredAction,
        (int)CritterProperty.RuntimeRecoveryAliasAction,
        (int)CritterProperty.RuntimeRecoveryDeferredTask,
        (int)CritterProperty.RuntimeRecoveryAliasTask,
        (int)CritterProperty.RuntimeRecoveryTransform,
        (int)CritterProperty.RuntimeRecoveryWithProperty,
        (int)CritterProperty.Runtime_Plain_Underscore,
    };

    [CallableFromNative]
    internal static bool HasCallbackComponent(Critter critter) => critter.HasCallback_Probe
                                                               && critter.Callback_Probe.Deferred_Action == 0;

    [CallableFromNative]
    internal static List<int> GetPropertyCallbackState(int slot) => new List<int> {
        PropertyCalls[slot],
        PropertyValues[slot],
        PropertyCompletions[slot],
        PropertyReverseIndices[slot],
        PropertyReverseIdentities[slot],
    };

    [CallableFromNative]
    internal static long GetPropertyCallbackOwner(int slot) => PropertyOwners[slot];

    [CallableFromNative]
    internal static string GetPropertyCallbackFailure(int slot) => PropertyFailures[slot] ?? string.Empty;

    [CallableFromNative]
    internal static string RegisterPropertyCallback(int slot, int form, int propertyIndex)
    {
        CritterProperty property = (CritterProperty)propertyIndex;

        try {
            switch (form) {
            case 0:
                Game.SetPropertyGetter<int>(property,
                                            critter =>
                                            {
                                                int value = 731 + slot;
                                                RecordPropertyCallback(critter, slot, value);
                                                return value;
                                            });
                break;
            case 1:
                Action<Critter> deferredAction = critter =>
                    RecordPropertyCallback(critter, slot, ReadCallbackProperty(critter, property));
                Game.AddPropertyDeferredSetter(property, deferredAction);
                break;
            case 2:
                Action<Critter> aliasAction = critter =>
                    RecordPropertyCallback(critter, slot, ReadCallbackProperty(critter, property));
                Game.AddPropertySetter(property, aliasAction);
                break;
            case 3:
                Func<Critter, Task> deferredTask = critter => RunAsyncPropertyCallback(critter, slot, property);
                Game.AddPropertyDeferredSetter(property, deferredTask);
                break;
            case 4:
                Func<Critter, Task> aliasTask = critter => RunAsyncPropertyCallback(critter, slot, property);
                Game.AddPropertySetter(property, aliasTask);
                break;
            case 5:
                PropertySetter<Critter, int> valueSetter = (Critter critter, ref int value) =>
                {
                    value += 10;
                    RecordPropertyCallback(critter, slot, value);
                };
                Game.AddPropertySetter(property, valueSetter);
                break;
            case 6:
                PropertySetterWithProperty<Critter, CritterProperty, int> propertySetter =
                    (Critter critter, CritterProperty actualProperty, ref int value) =>
                {
                    value += 20;
                    PropertyReverseIndices[slot] = (int)actualProperty;
                    PropertyReverseIdentities[slot] = actualProperty == property ? 1 : 0;
                    RecordPropertyCallback(critter, slot, value);
                };
                Game.AddPropertySetter(property, propertySetter);
                break;
            default:
                throw new ArgumentOutOfRangeException(nameof(form));
            }

            return string.Empty;
        }
        catch (Exception exception) {
            // The test distinguishes the published native rejection from acceptance or a different failure
            return exception.GetType().Name + "|" + exception.Message;
        }
    }

    private static void RecordPropertyCallback(Critter critter, int slot, int value)
    {
        PropertyCalls[slot]++;
        PropertyValues[slot] = value;
        PropertyOwners[slot] = critter.Id.value;
        PropertyCompletions[slot]++;
    }

    private static async Task RunAsyncPropertyCallback(Critter critter, int slot, CritterProperty property)
    {
        try {
            PropertyCalls[slot]++;
            PropertyOwners[slot] = critter.Id.value;
            await ScriptTask.Delay(20);

            if (!await Sync.Lock(critter)) {
                PropertyFailures[slot] = "Callback entity became unavailable";
                return;
            }

            PropertyValues[slot] = ReadCallbackProperty(critter, property);
            PropertyCompletions[slot]++;
        }
        catch (Exception exception) {
            PropertyFailures[slot] = exception.ToString();
        }
    }

    private static int ReadCallbackProperty(Critter critter, CritterProperty property) => property switch {
        CritterProperty.Callback_Probe_Deferred_Action => critter.Callback_Probe.Deferred_Action,
        CritterProperty.Callback_Probe_Alias_Action => critter.Callback_Probe.Alias_Action,
        CritterProperty.Callback_Probe_Deferred_Task => critter.Callback_Probe.Deferred_Task,
        CritterProperty.Callback_Probe_Alias_Task => critter.Callback_Probe.Alias_Task,
        CritterProperty.RuntimeDeferredAction => critter.RuntimeDeferredAction,
        CritterProperty.RuntimeAliasAction => critter.RuntimeAliasAction,
        CritterProperty.RuntimeDeferredTask => critter.RuntimeDeferredTask,
        CritterProperty.RuntimeAliasTask => critter.RuntimeAliasTask,
        CritterProperty.RuntimeRecoveryDeferredAction => critter.RuntimeRecoveryDeferredAction,
        CritterProperty.RuntimeRecoveryAliasAction => critter.RuntimeRecoveryAliasAction,
        CritterProperty.RuntimeRecoveryDeferredTask => critter.RuntimeRecoveryDeferredTask,
        CritterProperty.RuntimeRecoveryAliasTask => critter.RuntimeRecoveryAliasTask,
        _ => throw new InvalidOperationException("Property has no entity-only callback fixture"),
    };
#endif

    [CallableFromNative]
    internal static int GetInitCalls() => InitCalls;

    [CallableFromNative]
    internal static int SumArray(List<int> values)
    {
        int sum = 0;

        foreach (int value in values) {
            sum += value;
        }

        return sum;
    }

    [CallableFromNative]
    internal static List<int> TransformArray(List<int> values)
    {
        values[0] += 10;
        values.Add(77);
        return values;
    }

    [CallableFromNative]
    internal static List<byte> EchoRawBytesWithCollection(List<byte> values)
    {
        GC.Collect();

        return new List<byte>(values);
    }

    // Both halves of every pair must cross in one pass
    private sealed class SinglePassDictionary<TKey, TValue> : Dictionary<TKey, TValue>, IDictionary
        where TKey : notnull
    {
        internal SinglePassDictionary(Dictionary<TKey, TValue> source) : base(source)
        {
        }

        internal int Enumerations { get; private set; }

        IDictionaryEnumerator IDictionary.GetEnumerator()
        {
            Enumerations++;

            if (Enumerations != 1) {
                throw new InvalidOperationException("Dictionary enumerated more than once");
            }

            return ((IDictionary) new Dictionary<TKey, TValue>(this)).GetEnumerator();
        }
    }

    [CallableFromNative]
    internal static int SumDictionary(Dictionary<int, int> values)
    {
        int sum = 0;

        foreach (KeyValuePair<int, int> value in values) {
            sum += value.Key + value.Value;
        }

        return sum;
    }

    [CallableFromNative]
    internal static Dictionary<int, int> TransformDictionary(Dictionary<int, int> values)
    {
        values[1] += 5;
        values[3] = 30;
        return new SinglePassDictionary<int, int>(values);
    }

    [CallableFromNative]
    internal static string EchoString(string value) => value;

    // Engine methods with strings beside their packed frame: a string argument with a by-ref number, a string result
    [CallableFromNative]
    internal static string ProbeTextCalls(string text)
    {
        string result = "";

        while (text.Length != 0) {
            int length = 0;
            uint symbol = Game.DecodeUtf8(text, ref length);
            result += Game.EncodeUtf8(symbol) + ":" + length + " ";
            text = text.Substring(symbol > 0xFFFF ? 2 : 1);
        }

        return result;
    }

#if SERVER
    // Collect after the snapshot has crossed into native code, before it reads the next pair
    private sealed class CollectingList : List<string>, ICollection
    {
        internal bool Collected { get; private set; }

        int ICollection.Count
        {
            get {
                GC.Collect();
                Collected = true;
                return Count;
            }
        }
    }

    private static T ReadCounted<T>(Func<T> read, List<long> crossings)
    {
        Native.GetAndResetListItemCrossings();
        T value = read();
        crossings.Add(Native.GetAndResetListItemCrossings());
        return value;
    }

    // Every collection property of text or fixed-size values keeps its contents and comes back in one crossing
    [CallableFromNative]
    internal static string ProbePropertyCollections(Critter owner)
    {
        List<int> steps = owner.RuntimeVirtualSteps;

        if (steps.Count != 129 || steps[128] != 128) {
            return "first virtual snapshot";
        }

        steps.Clear();
        List<int> nextSteps = owner.RuntimeVirtualSteps;

        if (nextSteps.Count != 130 || nextSteps[128] != 128 || nextSteps[129] != 129) {
            return "second virtual snapshot";
        }

        hstring first = "RuntimeFirst".hstr();
        hstring second = "RuntimeSecond".hstr();

        owner.RuntimeTexts = new List<string> { "one", "", "\u20AC \U0001F600" };
        owner.RuntimeAnyValues = new List<any> { "text", 42, first, "" };
        owner.RuntimeAnyGroups = new Dictionary<int, List<any>> {
            { 7, new List<any> { "a", 1 } },
            { -3, new List<any>() },
            { 0, new List<any> { "last" } },
        };
        CollectingList textsWithCollection = new CollectingList { "x", "", "z" };
        Dictionary<hstring, List<string>> groups = new Dictionary<hstring, List<string>> {
            { second, textsWithCollection },
            { first, new List<string>() },
        };
        SinglePassDictionary<hstring, List<string>> source = new SinglePassDictionary<hstring, List<string>>(groups);

        owner.RuntimeTextGroups = source;

        if (source.Enumerations != 1 || !textsWithCollection.Collected) {
            return "dictionary traversal";
        }

        textsWithCollection.Clear();

        owner.RuntimeHashGroups = new Dictionary<hstring, List<hstring>> {
            { first, new List<hstring> { second, first } },
            { second, new List<hstring>() },
        };
        owner.RuntimeNumbers = new Dictionary<sbyte, long> { { -1, long.MinValue }, { 5, long.MaxValue }, { 6, 0 } };
        owner.RuntimeHashes = new Dictionary<ident, hstring> { { owner.Id, second }, { new ident(1), first } };
        owner.RuntimeEnumGroups = new Dictionary<CritterProperty, List<any>> {
            { CritterProperty.RuntimeTexts, new List<any> { first, 5 } },
            { CritterProperty.RuntimeHashes, new List<any> { "end" } },
        };

        List<long> crossings = new List<long>();
        List<string> texts = ReadCounted(() => owner.RuntimeTexts, crossings);
        List<any> anyValues = ReadCounted(() => owner.RuntimeAnyValues, crossings);
        Dictionary<int, List<any>> anyGroups = ReadCounted(() => owner.RuntimeAnyGroups, crossings);
        Dictionary<hstring, List<string>> textGroups = ReadCounted(() => owner.RuntimeTextGroups, crossings);
        Dictionary<hstring, List<hstring>> hashGroups = ReadCounted(() => owner.RuntimeHashGroups, crossings);
        Dictionary<sbyte, long> numbers = ReadCounted(() => owner.RuntimeNumbers, crossings);
        Dictionary<ident, hstring> hashes = ReadCounted(() => owner.RuntimeHashes, crossings);
        Dictionary<CritterProperty, List<any>> enumGroups = ReadCounted(() => owner.RuntimeEnumGroups, crossings);

        if (string.Join("|", texts) != "one||\u20AC \U0001F600") {
            return "texts: " + string.Join("|", texts);
        }
        if (anyValues.Count != 4 || (string)anyValues[0] != "text" || (int)anyValues[1] != 42 ||
            (hstring)anyValues[2] != first || !anyValues[3].IsEmpty) {
            return "any values: " + string.Join("|", anyValues);
        }
        if (anyGroups.Count != 3 || string.Join("|", anyGroups[7]) != "a|1" || anyGroups[-3].Count != 0 ||
            string.Join("|", anyGroups[0]) != "last") {
            return "any groups";
        }
        if (textGroups.Count != 2 || string.Join("|", textGroups[second]) != "x||z" || textGroups[first].Count != 0) {
            return "text groups";
        }
        if (hashGroups.Count != 2 || hashGroups[first].Count != 2 || hashGroups[first][0] != second ||
            hashGroups[first][1] != first || hashGroups[second].Count != 0) {
            return "hash groups";
        }
        if (numbers.Count != 3 || numbers[-1] != long.MinValue || numbers[5] != long.MaxValue || numbers[6] != 0) {
            return "numbers";
        }
        if (hashes.Count != 2 || hashes[owner.Id] != second || hashes[new ident(1)] != first) {
            return "hashes";
        }
        if (enumGroups.Count != 2 || (hstring)enumGroups[CritterProperty.RuntimeTexts][0] != first ||
            (int)enumGroups[CritterProperty.RuntimeTexts][1] != 5 ||
            string.Join("|", enumGroups[CritterProperty.RuntimeHashes]) != "end") {
            return "enum groups";
        }
        if (string.Join("|", crossings) != "1|1|1|1|1|1|1|1") {
            return "crossings: " + string.Join("|", crossings);
        }

        // A read collection is detached: changing it never reaches the property
        anyGroups[7].Add("more");
        texts.Clear();

        if (owner.RuntimeAnyGroups[7].Count != 2 || owner.RuntimeTexts.Count != 3) {
            return "detached";
        }

        owner.RuntimeTextGroups = groups;

        if (owner.RuntimeTextGroups[second].Count != 0) {
            return "replacement";
        }

        owner.RuntimeAnyGroups = new Dictionary<int, List<any>>();
        owner.RuntimeTexts = new List<string>();
        return owner.RuntimeAnyGroups.Count == 0 && owner.RuntimeTexts.Count == 0 ? "ok" : "empty";
    }

    private static string PlacementEdit = "";

    [CallableFromNative]
    internal static void SubscribePlacementEdits() => Game.OnMapGenerate.Subscribe(EditPlacements);

    [CallableFromNative]
    internal static void ChoosePlacementEdit(string edit) => PlacementEdit = edit;

    [CallableFromNative]
    internal static long TakeListCrossings() => Native.GetAndResetListItemCrossings();

    [CallableFromNative]
    internal static void SubscribeFailingSpeedEdit() =>
        Game.OnPlayerMoveCritter.Subscribe(new GameOnPlayerMoveCritterEventHandlerAsyncResult(FailAfterSpeedEdit));

    [Event]
    internal static Task<EventResult> FailAfterSpeedEdit(Player player, Critter critter, ref int speed)
    {
        speed = 0;
        return Task.FromException<EventResult>(new InvalidOperationException("Expected failure after an edit"));
    }

    // Every edit begins with a valid change, which must not outlive a failure that follows it
    [Event]
    internal static void EditPlacements(Map map, ref List<StaticItem> staticItems, ref List<StaticItem> dynamicItems)
    {
        if (PlacementEdit.Length == 0) {
            return;
        }

        staticItems.RemoveAt(0);

        switch (PlacementEdit) {
        case "replace":
            dynamicItems = new List<StaticItem> { dynamicItems[1], dynamicItems[0] };
            break;
        case "fault":
            dynamicItems.Clear();
            throw new InvalidOperationException("Expected failure halfway through an edit");
        case "null entry":
            // An untouched array cell is null without a word from the compiler
            dynamicItems.Add((new StaticItem[1])[0]);
            break;
        case "null list":
            dynamicItems = (new List<StaticItem>[1])[0];
            break;
        case "write":
            dynamicItems[0].NoBlock = !dynamicItems[0].NoBlock;
            break;
        }
    }
#endif

    [CallableFromNative]
    internal static hstring EchoHash(hstring value) => value;

    [CallableFromNative]
    internal static void ThrowFromScript() => throw new InvalidOperationException("Managed runtime probe failure");
}
