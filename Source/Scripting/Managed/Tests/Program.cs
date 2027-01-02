using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using System.Threading.Tasks;
using FOnline;

internal static class Program
{
    private static async Task<int> Main(string[] args)
    {
        if (args.Length != 0) {
            return BootstrapScenarios.Run(args[0]);
        }
        var cases = new(string Name, Action Run)[] {
            ("wrapper report distinguishes entity type from name",
             () =>
             {
                 EntityWrapperTracker.EnableDeepWrapperTracking();
                 Critter critter = new Critter();
                 Player player = new Player();
                 long critterId = EntityWrapperTracker.Register(critter, new IntPtr(1));
                 long playerId = EntityWrapperTracker.Register(player, new IntPtr(2));
                 try {
                     string report = EntityWrapperTracker.DumpOutstandingWrappers();
                     Check(report.Contains("Critter (Player id=12)", StringComparison.Ordinal),
                           "The report must identify a critter whose name is Player");
                     Check(report.Contains("Player (Player id=12)", StringComparison.Ordinal),
                           "The report must distinguish an account with the same name and id");
                 }
                 finally {
                     EntityWrapperTracker.Unregister(new IntPtr(1), critterId);
                     EntityWrapperTracker.Unregister(new IntPtr(2), playerId);
                     GC.KeepAlive(critter);
                     GC.KeepAlive(player);
                 }
             }),
            ("wrapper collection releases the client cache",
             () =>
             {
                 WrapperCaches.Slots[0] = new Critter();
                 EntityWrapperTracker.CollectAndWaitForFinalizers(1);
                 Check(WrapperCaches.Slots[0] == null, "Collection left a cached entity rooted");
             }),
            ("bootstrap outside a source tree", () => BootstrapScenarios.RunIsolated("outside-source-tree")),
            ("bootstrap alongside source files", () => BootstrapScenarios.RunIsolated("source-tree")),
            ("static initialization failure stops startup", () => BootstrapScenarios.RunIsolated("static-failure")),
            ("direction constructors normalize both map geometries",
             () =>
             {
                 var samples = new(int Value, int Hex, int Square)[] { (0, 0, 0),
                                                                       (6, 0, 6),
                                                                       (7, 1, 7),
                                                                       (8, 2, 0),
                                                                       (-1, 5, 7),
                                                                       (-7, 5, 1),
                                                                       (int.MinValue, 4, 0),
                                                                       (int.MaxValue, 1, 7) };
                 // The direction count follows the geometry the engine was built for, so the run measures the
                 // one in effect rather than switching between them
                 int count = Game.MapDirCount;
                 Check(count == 6 || count == 8, "Unexpected map direction count " + count);
                 foreach (var sample in samples) {
                     Check(new hdir(sample.Value).value == (count == 6 ? sample.Hex : sample.Square),
                           "Wrong normalized direction for " + sample.Value);
                 }
                 sbyte signedDirection = -1;
                 byte unsignedDirection = 255;
                 Check(new hdir(signedDirection).value == count - 1, "Signed narrow direction bypassed normalization");
                 Check(new hdir(unsignedDirection).value == (count == 6 ? 3 : 7),
                       "Unsigned direction narrowed before normalization");
                 Check(System.Runtime.InteropServices.Marshal.SizeOf<hdir>() == 1, "Direction ABI size changed");
                 Check(typeof(hdir).GetConstructor(new[] { typeof(sbyte) })?.GetParameters()[0].ParameterType ==
                           typeof(sbyte),
                       "Existing narrow direction constructor entrypoint was lost");
             }),
            ("angle constructors normalize narrow and full-width inputs",
             () =>
             {
                 var samples = new(
                     int Value,
                     int Angle)[] { (0, 0), (-1, 359), (360, 0), (721, 1), (int.MinValue, 232), (int.MaxValue, 127) };
                 foreach (var sample in samples) {
                     Check(new mdir(sample.Value).angle == sample.Angle, "Wrong normalized angle for " + sample.Value);
                 }
                 short negativeAngle = -1;
                 short fullTurn = 360;
                 short minimum = short.MinValue;
                 short maximum = short.MaxValue;
                 Check(new mdir(negativeAngle).angle == 359, "Negative short angle bypassed normalization");
                 Check(new mdir(fullTurn).angle == 0, "Full-turn short angle bypassed normalization");
                 Check(new mdir(minimum).angle == 352 && new mdir(maximum).angle == 7,
                       "Narrow angle limits normalized incorrectly");
                 Check(System.Runtime.InteropServices.Marshal.SizeOf<mdir>() == 2, "Angle ABI size changed");
                 Check(typeof(mdir).GetConstructor(new[] { typeof(short) })?.GetParameters()[0].ParameterType ==
                           typeof(short),
                       "Existing narrow angle constructor entrypoint was lost");
             }),
            ("ref result numeric widening",
             () =>
             {
                 long result = 1;
                 ScriptFunc.Invoke("DispatchProbe::WriteInt", ref result);
                 Check(result == 42, "Converted result was lost");
             }),
            ("color packing preserves all bytes in checked code",
             () =>
             {
                 ucolor color = new ucolor(255, 128, 64);
                 Check(color.value == 0xFF4080FFu, "Opaque color lost its packed channels");
                 Check(color.red == 255 && color.green == 128 && color.blue == 64 && color.alpha == 255,
                       "Packed color channels do not read back");
                 Check(new ucolor(-1, 256, 257, -1).value == 0xFF0100FFu,
                       "Color components must retain their low byte");
             }),
            ("checked arithmetic and narrowing reject overflow",
             () =>
             {
                 int maximum = int.MaxValue;
                 int outsideShort = short.MaxValue + 1;
                 ExpectThrows<OverflowException>(() => _ = maximum + 1, "Integer overflow was accepted");
                 ExpectThrows<OverflowException>(() => _ = (short)outsideShort, "Narrowing overflow was accepted");
                 Check(unchecked((short)outsideShort) == short.MinValue, "Explicit unchecked must retain wrapping");
             }),
            ("managed return value populates ref result",
             () =>
             {
                 long result = 1;
                 ScriptFunc.Invoke("DispatchProbe::ReturnInt", ref result);
                 Check(result == 42, "Managed return value was lost");

                 string formatted = "";
                 ScriptFunc.Invoke("DispatchProbe::FormatInt", 7, ref formatted);
                 Check(formatted == "[7]", "Managed return value with an argument was lost");
             }),
            ("ref conversion failure reaches the caller",
             () =>
             {
                 byte result = 1;
                 int before = ScriptExceptions.GlobalCount;
                 ExpectThrows<OverflowException>(() => ScriptFunc.Invoke("DispatchProbe::WriteLargeInt", ref result),
                                                 "Overflow must reach the caller");
                 Check(result == 1, "Failed conversion changed caller result");
                 Check(ScriptExceptions.GlobalCount == before, "A propagated failure must not be counted as handled");
             }),
            ("target exception reaches the caller unwrapped",
             () =>
             {
                 int before = ScriptExceptions.GlobalCount;
                 ExpectThrows<ExampleGame.ProbeFailure>(() => ScriptFunc.Invoke("DispatchProbe::Throws"),
                                                        "The target's own exception must reach the caller");
                 Check(ScriptExceptions.GlobalCount == before, "A propagated failure must not be counted as handled");
             }),
            ("qualified enum argument",
             () =>
             {
                 ScriptFunc.Invoke("DispatchProbe::TakeEnum", "CritterProperty::strength");
                 Check(ExampleGame.DispatchProbe.EnumValue == CritterProperty.Strength, "Wrong enum value");
             }),
            ("agent tool descriptors describe parameters",
             ExampleGame.AgentToolScenarios.DescriptorsDescribeParameters),
            ("agent tool invalid declarations are rejected",
             ExampleGame.AgentToolScenarios.InvalidDeclarationsAreRejected),
            ("agent tool registration follows host availability",
             ExampleGame.AgentToolScenarios.RegistrationFollowsHostAvailability),
            ("agent tool calls complete their operations", ExampleGame.AgentToolScenarios.CallsCompleteTheirOperations),
            ("agent tool task results complete later", ExampleGame.AgentToolScenarios.TaskResultsCompleteLater),
            ("agent tool waits follow frames",
             ExampleGame.AgentToolScenarios.WaitsFollowFramesUntilDoneCancelledOrTimedOut),
            ("agent tool token follows the cancel request",
             ExampleGame.AgentToolScenarios.CancellationTokenFollowsCancelRequest),
            ("agent tool result defects fail the operation",
             ExampleGame.AgentToolScenarios.ResultSerializationDefectFailsTheOperation),
            ("agent tool detached calls run without the host",
             ExampleGame.AgentToolScenarios.DetachedCallsRunWithoutTheHost),
            ("qualified module", () => ScriptFunc.Invoke("ExampleGame.DispatchProbe::NoArgs")),
            ("nested module type",
             () =>
             {
                 ScriptFunc.Invoke("ExampleGame.DispatchProbe+Inner::Mark");
                 Check(ExampleGame.DispatchProbe.Inner.Marked, "Nested invocation did not run");
             }),
            ("overload candidates retain argument matching",
             () =>
             {
                 ScriptFunc.Invoke("DispatchProbe::Overload", new ExampleGame.First());
                 Check(ExampleGame.DispatchProbe.OverloadValue == 1, "Wrong first overload");
                 ScriptFunc.Invoke("DispatchProbe::Overload", new ExampleGame.Second());
                 Check(ExampleGame.DispatchProbe.OverloadValue == 2, "Cache reused an incompatible overload");
             }),
            ("warm dispatch avoids reflection rescans",
             () =>
             {
                 for (int i = 0; i < 100; i++) {
                     ScriptFunc.Invoke("DispatchProbe::NoArgs");
                 }
                 long before = GC.GetAllocatedBytesForCurrentThread();
                 for (int i = 0; i < 1000; i++) {
                     ScriptFunc.Invoke("DispatchProbe::NoArgs");
                 }
                 Check(GC.GetAllocatedBytesForCurrentThread() - before < 128_000,
                       "Warm dispatch repeatedly allocates reflection inventories");
             }),
            ("registered dictionary signatures",
             () =>
             {
                 Check(ScriptFuncRegistration.EngineTypeName(typeof(Dictionary<string, int>)) == "string=>int32",
                       "Wrong dictionary signature");
                 Check(ScriptFuncRegistration.EngineTypeName(typeof(Dictionary<string, List<int>>)) ==
                           "string=>int32[]",
                       "Wrong dictionary-of-array signature");
                 try {
                     ScriptFuncRegistration.EngineTypeName(typeof(HashSet<int>));
                 }
                 catch (NotSupportedException) {
                     return;
                 }
                 throw new CheckFailedException("Unsupported generic signature was accepted");
             }),
            ("unmarked methods are not callable by name",
             () =>
             {
                 int before = Native.FallbackCalls;
                 ExpectThrows<InvalidOperationException>(() => ScriptFunc.Invoke("DispatchProbe::Unmarked"),
                                                         "An unmarked managed method must not resolve by name");
                 Check(Native.FallbackCalls == before + 1, "Unmarked method did not fall through to native lookup");
             }),
            ("admin and internal named calls use separate allowlists",
             () =>
             {
                 int beforeFallback = Native.FallbackCalls;
                 Check(ScriptFunc.TryInvokeAdmin("DispatchProbe::AdminOnly"), "Admin method was not callable by name");
                 Check(ExampleGame.DispatchProbe.AdminCallCount == 1, "Admin method did not run");
                 Check(!ScriptFunc.TryInvokeAdmin("DispatchProbe::NoArgs"),
                       "Internal named method leaked into the admin allowlist");
                 ExpectThrows<InvalidOperationException>(() => ScriptFunc.Invoke("DispatchProbe::AdminOnly"),
                                                         "Admin method leaked into the internal named-call allowlist");
                 Check(ExampleGame.DispatchProbe.AdminCallCount == 1,
                       "Rejected internal invocation still ran the admin method");
                 Check(Native.FallbackCalls == beforeFallback + 1,
                       "Rejected internal invocation did not preserve the native fallback");
             }),
            ("a name that resolves nowhere throws after the native fallback",
             () =>
             {
                 int before = Native.FallbackCalls;
                 ExpectThrows<InvalidOperationException>(() => ScriptFunc.Invoke("Missing::Function"),
                                                         "A missing function must throw");
                 ExpectThrows<InvalidOperationException>(() => ScriptFunc.Invoke("Missing::Function"),
                                                         "A cached missing function must throw");
                 Check(Native.FallbackCalls == before + 2, "Cached miss bypassed native fallback");
             }),
            ("exact enum namespace wins",
             () =>
             {
                 Check(Enums.Parse("FirstEnums::Shared", "Value") == 1, "First exact name was shadowed");
                 Check(Enums.Parse("SecondEnums::Shared", "Value") == 2, "Second exact name was shadowed");
             }),
            ("foreign assembly enums are isolated",
             () =>
             {
                 var assembly = AssemblyBuilder.DefineDynamicAssembly(new AssemblyName("ForeignEngineEnums"),
                                                                      AssemblyBuilderAccess.Run);
                 var type = assembly.DefineDynamicModule("Enums").DefineEnum("ForeignEnum",
                                                                             TypeAttributes.Public,
                                                                             typeof(int));
                 type.DefineLiteral("Value", 1);
                 type.CreateTypeInfo();
                 try {
                     Enums.Parse("ForeignEnum", "Value");
                 }
                 catch (InvalidOperationException) {
                     return;
                 }
                 throw new CheckFailedException("An enum from a foreign assembly was accepted");
             }),
            ("script entries are named the way dispatch by name spells them",
             () =>
             {
                 Check(ScriptEntryNames.Describe((Action)ExampleGame.DispatchProbe.NoArgs) == "DispatchProbe::NoArgs",
                       "A static script method is not named Type::Method");
                 Check(ScriptEntryNames.Describe((Action)ExampleGame.DispatchProbe.Inner.Mark) == "Inner::Mark",
                       "A method of a nested script type is not named after that type");
                 Check(ScriptEntryNames.Describe(ExampleGame.DispatchProbe.MakeLambda()) == "DispatchProbe::MakeLambda",
                       "A lambda is not named after the script method that wrote it");
             }),
            ("a held function is run as an entry named after that function",
             () =>
             {
                 ScriptFunc.InvokeEntry((Action)ExampleGame.DispatchProbe.NoArgs);
                 Check(Native.LastContinuationName == "DispatchProbe::NoArgs",
                       "An entry is not named after the function it runs: " + Native.LastContinuationName);
             }),
            ("an async remote call is named after its own method",
             () =>
             {
                 Native.RegisteredRemoteCalls.Clear();
                 Native.RegisteredRemoteCallHandlers.Clear();
                 Native.RegisteredRemoteCallParameterCounts.Clear();
                 RemoteCallScriptFuncs.RegisterRemoteCalls();
                 int asyncCall = Native.RegisteredRemoteCalls.IndexOf("AsyncRemote");
                 int voidCall = Native.RegisteredRemoteCalls.IndexOf("VoidRemote");
                 Check(asyncCall >= 0 && voidCall >= 0, "The remote call probes were not registered");
                 string asyncName = ScriptEntryNames.Describe(Native.RegisteredRemoteCallHandlers[asyncCall]);
                 string voidName = ScriptEntryNames.Describe(Native.RegisteredRemoteCallHandlers[voidCall]);
                 Check(asyncName == "DispatchProbe::AsyncRemote",
                       "An async remote call is not named after its own method: " + asyncName);
                 Check(voidName == "DispatchProbe::VoidRemote",
                       "A void remote call is not named after its own method: " + voidName);
                 Action callback = ExampleGame.DispatchProbe.NoArgs;
                 string capturingName =
                     ScriptEntryNames.Describe(ExampleGame.DispatchProbe.MakeCapturingLambda(callback));
                 Check(capturingName == "DispatchProbe::MakeCapturingLambda",
                       "A lambda holding a callback beside its own state was renamed after that callback: " +
                           capturingName);
             }),
            ("snapshot work accounting follows task completion and cancellation",
             () =>
             {
                 PropertyInfo? pending =
                     typeof(ScriptExceptions)
                         .GetProperty("PendingTaskCount", BindingFlags.Static | BindingFlags.NonPublic);
                 Check(pending != null, "Snapshot eligibility cannot observe unfinished managed tasks");
                 int ReadPending() => (int)pending!.GetValue(null)!;
                 int before = ReadPending();
                 TaskCompletionSource completion = new TaskCompletionSource();
                 ScriptExceptions.ObserveTask(completion.Task);
                 Check(ReadPending() == before + 1, "An unfinished managed task did not block snapshot capture");
                 completion.SetResult();
                 Check(ReadPending() == before, "A completed managed task left a snapshot blocker");
                 TaskCompletionSource cancelled = new TaskCompletionSource();
                 ScriptExceptions.ObserveTask(cancelled.Task);
                 Check(ReadPending() == before + 1, "A second unfinished task was not observed");
                 cancelled.SetCanceled();
                 Check(ReadPending() == before, "Cancellation left a permanent snapshot blocker");
             }),
            ("snapshot work accounting sees queued continuations",
             () =>
             {
                 PropertyInfo? pending =
                     typeof(ScriptSynchronizationContext)
                         .GetProperty("PendingWorkCount", BindingFlags.Static | BindingFlags.NonPublic);
                 Check(pending != null, "Snapshot eligibility cannot observe queued managed continuations");
                 long ReadPending() => (long)pending!.GetValue(null)!;
                 long before = ReadPending();
                 bool invoked = false;

                 using (ScriptSynchronizationContext context = ScriptSynchronizationContext.Enter())
                 {
                     context.Post(
                         _ => invoked = true,
                         null);
                 }

                 Check(ReadPending() == before + 1, "A queued continuation did not block snapshot capture");
                 ScriptSynchronizationContext.Pump();
                 Check(invoked, "The queued callback was not executed");
                 Check(ReadPending() == before, "A completed continuation left a snapshot blocker");
             }),
            ("remote call registration exposes direct Task and Action handlers", RemoteCallCompletionScenarios.Run),
            ("a resumed await is named after its async method",
             () =>
             {
                 Task task;

                 using (ScriptSynchronizationContext.Enter())
                 {
                     task = ExampleGame.DispatchProbe.YieldOnce();
                 }

                 Native.LastContinuationName = "";
                 ScriptSynchronizationContext.Pump();
                 Check(task.IsCompleted, "The pumped continuation did not resume the async method");
                 Check(Native.LastContinuationName == "DispatchProbe::YieldOnce (continuation)",
                       "A resumed await is not named after its async method: " + Native.LastContinuationName);
             }),
            ("any writes a value in the engine's text form",
             () =>
             {
                 Check(((any) true).ToString() == "true" && ((any) false).ToString() == "false", "Wrong boolean text");
                 Check(((any)(-5)).ToString() == "-5", "Wrong integer text");
                 Check(((any)ulong.MaxValue).ToString() == "18446744073709551615", "Wrong unsigned text");
                 Check(((any)1.5f).ToString() == "1.5", "Wrong floating point text");
                 Check(((any) "text").ToString() == "text", "Wrong string text");
                 Check(((any) new hstring("Name")).ToString() == "Name", "Wrong hashed string text");
                 Check(((any)CritterProperty.Strength).ToString() == "CritterProperty::Strength",
                       "An enum is not written with its type");
                 Check(default(any).ToString().Length == 0, "Default any is not empty");
                 Check((any) "7" == (any)7 && (any) "7" != (any) "07", "Any equality is not the equality of its text");
                 ExpectThrows<InvalidOperationException>(() => _ = (any)(CritterProperty)12345,
                                                         "An enum value with no member was written");
             }),
            ("any reads a value by the engine's rules",
             () =>
             {
                 Check((int)(any) "42" == 42 && (int)(any) " 42 " == 42, "Wrong decimal integer");
                 Check((int)(any) "0x10" == 16 && (int)(any) "-0x10" == -16, "Wrong hexadecimal integer");
                 Check((int)(any) "2.9" == 2, "A fraction is not truncated");
                 Check((int)(any) "true" == 1 && (int)(any) "FALSE" == 0, "A boolean is not an integer");
                 Check((int)(any) "CritterProperty::Strength" == 7, "An enum member is not its value");
                 Check((int)default(any) == 0 && !(bool)default(any) && (double)default(any) == 0.0,
                       "Empty text is not zero");
                 Check((long)(any) long.MinValue == long.MinValue, "Integer bounds do not round-trip");
                 Check((float)(any) float.MaxValue == float.MaxValue, "Float bounds do not round-trip");
                 Check((double)(any) "1.5f" == 1.5, "The float literal suffix is refused");
                 Check((bool)(any) "True" && !(bool)(any) "0" && (bool)(any) "2", "Wrong boolean reading");
                 Check((string)(any) "text" == "text", "Wrong string reading");
                 Check(((hstring)(any) "Name").ToString() == "Name", "Wrong hashed string reading");
                 Check(((any) "CritterProperty::Strength").ToEnum<CritterProperty>() == CritterProperty.Strength &&
                           ((any) "Strength").ToEnum<CritterProperty>() == CritterProperty.Strength &&
                           ((any) "7").ToEnum<CritterProperty>() == CritterProperty.Strength,
                       "Wrong enum reading");
             }),
            ("any refuses text that does not hold the requested type",
             () =>
             {
                 ExpectThrows<InvalidOperationException>(() => _ = (int)(any) "abc", "Text was read as an integer");
                 ExpectThrows<InvalidOperationException>(() => _ = (byte)(any) "300", "An integer overflowed its type");
                 ExpectThrows<InvalidOperationException>(() => _ = (ulong)(any) "-1", "A negative unsigned was read");
                 ExpectThrows<InvalidOperationException>(() => _ = (bool)(any) "maybe", "Text was read as a boolean");
                 ExpectThrows<InvalidOperationException>(() => _ = (double)(any) "nan", "A non-finite number was read");
                 ExpectThrows<InvalidOperationException>(() => _ = (float)(any) "1e300", "A float overflowed");
                 ExpectThrows<InvalidOperationException>(() => _ = ((any) "12345").ToEnum<CritterProperty>(),
                                                         "A number that names no member was read as one");
                 ExpectThrows<InvalidOperationException>(() => _ =
                                                             ((any) "TextPackName::Game").ToEnum<CritterProperty>(),
                                                         "A member of another enum was accepted");
             }),
            ("any refuses enum numbers that overflow their storage",
             () =>
             {
                 foreach (string text in new[] { "4294967303", "-4294967289", "0x100000007" }) {
                     ExpectThrows<InvalidOperationException>(() => _ = ((any)text).ToEnum<CritterProperty>(),
                                                             "An overflowing number aliased an enum member: " + text);
                 }

                 ExpectThrows<InvalidOperationException>(() => _ = ((any) "263").ToEnum<ExampleGame.ByteEnum>(),
                                                         "An overflowing byte aliased an enum member");
                 Check(((any) "7").ToEnum<ExampleGame.ByteEnum>() == ExampleGame.ByteEnum.Value,
                       "A valid narrow enum member was rejected");
             }),
            ("any integer conversions accept the engine float suffix",
             () =>
             {
                 Check((int)(any) "2.9f" == 2 && (int)(any) "-2.9f" == -2,
                       "A suffixed fraction was not truncated toward zero");
                 Check((bool)(any) "1f" && !(bool)(any) "0f", "A suffixed boolean number was refused");
             }),
            ("any carries a value type field by field",
             () =>
             {
                 any fields = any.FromFields(new[] { any.FieldText(-3), any.FieldText(new hstring("Key")) });
                 Check(fields.ToString() == "-3 Key", "Wrong field text");
                 string[] split = fields.SplitFields(2, "Probe");
                 Check(any.FieldInt32(split[0]) == -3 && any.FieldHash(split[1]).ToString() == "Key",
                       "Fields do not read back");
                 ExpectThrows<InvalidOperationException>(() => fields.SplitFields(3, "Probe"),
                                                         "A field count mismatch was accepted");
                 any emptyField = any.FromFields(new[] { any.FieldText(new hstring("Game")),
                                                         any.FieldText(new hstring("")),
                                                         any.FieldText(new hstring("Key")) });
                 string[] emptySplit = emptyField.SplitFields(3, "Probe");
                 Check(emptySplit[0] == "Game" && emptySplit[1].Length == 0 && emptySplit[2] == "Key",
                       "A field with empty text lost its place");
                 Check(((any) "10   20").SplitFields(2, "Probe")[1] == "20",
                       "Typed text with repeated spaces was refused");
             }),
            ("script signatures name any and refuse object",
             () =>
             {
                 Check(ScriptFuncRegistration.EngineTypeName(typeof(any)) == "any", "Wrong any signature");
                 Check(ScriptFuncRegistration.EngineTypeName(typeof(List<any>)) == "any[]",
                       "Wrong any array signature");
                 ExpectThrows<NotSupportedException>(() => ScriptFuncRegistration.EngineTypeName(typeof(object)),
                                                     "object was accepted as an engine type");
             }),
            ("name dispatch converts arguments to and from any",
             () =>
             {
                 ScriptFunc.Invoke("DispatchProbe::TakeAny", 5);
                 Check(ExampleGame.DispatchProbe.AnyValue.ToString() == "5",
                       "An integer did not reach an any parameter");
                 ScriptFunc.Invoke("DispatchProbe::TakeAny", CritterProperty.Strength);
                 Check(ExampleGame.DispatchProbe.AnyValue.ToString() == "CritterProperty::Strength",
                       "An enum did not reach an any parameter in its engine form");
                 ScriptFunc.Invoke("DispatchProbe::TakeInt", (any) "7");
                 Check(ExampleGame.DispatchProbe.IntValue == 7, "An any argument did not reach an integer parameter");
                 ScriptFunc.Invoke("DispatchProbe::TakeEnum", (any) "CritterProperty::Strength");
                 Check(ExampleGame.DispatchProbe.EnumValue == CritterProperty.Strength,
                       "An any argument did not reach an enum parameter");
             }),
            ("engine delay retains typed duration and synchronous callback guard",
             () =>
             {
                 var delay = ScriptTask.Delay(new timespan(1));
                 Check(Game.LastTimerDuration.nanoseconds == 1 && !delay.IsCompleted,
                       "A typed delay was rounded or completed before the engine callback");
                 Game.LastTimerCallback!();
                 Check(delay.IsCompletedSuccessfully, "The engine callback did not complete the delay");
                 var millisecondDelay = ScriptTask.Delay(17);
                 Check(Game.LastTimerDuration.nanoseconds == 17_000_000, "The integer overload lost millisecond units");
                 Game.LastTimerCallback!();
                 Check(millisecondDelay.IsCompletedSuccessfully, "The millisecond adapter lost completion");
                 using (ScriptSynchronizationContext.Enter(synchronous: true))
                 {
                     ExpectThrows<InvalidOperationException>(() => _ = ScriptTask.Delay(new timespan(1)),
                                                             "A synchronous callback yielded a typed timer");
                 }
             }),
            ("time constructors reject overflow at unit boundaries",
             () =>
             {
                 Check(new timespan(long.MaxValue / 1000, 1).nanoseconds == long.MaxValue / 1000 * 1000,
                       "A valid large microsecond duration was narrowed");
                 Check(new synctime(long.MaxValue, 2).milliseconds == long.MaxValue,
                       "A valid millisecond clock value was scaled again");
                 Check(new synctime(long.MinValue, 0).milliseconds == long.MinValue / 1_000_000,
                       "Sub-millisecond clock conversion did not truncate toward zero");
                 ExpectThrows<OverflowException>(() => _ = new timespan(long.MaxValue, 1),
                                                 "Microsecond overflow was accepted");
                 ExpectThrows<OverflowException>(() => _ = new timespan(long.MinValue, 2),
                                                 "Millisecond underflow was accepted");
                 ExpectThrows<OverflowException>(() => _ = new timespan(long.MaxValue, 3),
                                                 "Second overflow was accepted");
                 ExpectThrows<OverflowException>(() => _ = new synctime(long.MaxValue, 3),
                                                 "Clock second overflow was accepted");
                 ExpectThrows<ArgumentException>(() => _ = new timespan(1, 99),
                                                 "An invalid duration unit was accepted");
             }),
            ("duration formatting across signs and extremes",
             () =>
             {
                 var samples = new(long Value, string Text)[] { (0, "0.000 us"),
                                                                (-1, "-0.001 us"),
                                                                (1500, "1.500 us"),
                                                                (-1500, "-1.500 us"),
                                                                (-250000000, "-250.000 ms"),
                                                                (-1000000000, "-1.000 sec"),
                                                                (-90000000000, "-00:01:30 sec"),
                                                                (-86400000000000, "-1 day 00:00:00 sec"),
                                                                (-172800000000000, "-2 days 00:00:00 sec"),
                                                                (long.MinValue, "-106751 days 23:47:16 sec"),
                                                                (long.MaxValue, "106751 days 23:47:16 sec") };
                 foreach (var sample in samples) {
                     Check(new timespan(sample.Value).ToString() == sample.Text, "Wrong format for " + sample.Value);
                 }
             }),
        };
        int failures = 0;

        foreach (var test in cases) {
            try {
                test.Run();
                Console.WriteLine("PASS " + test.Name);
            }
            catch (Exception ex) {
                failures++;
                Console.WriteLine("FAIL " + test.Name + ": " + ex.Message);
            }
        }

        try {
            await ScriptFunc.InvokeAsync("DispatchProbe::AsyncCall");
            Check(ExampleGame.DispatchProbe.AsyncFinished, "Async invocation returned before completion");
            Console.WriteLine("PASS awaited invocation");
        }
        catch (Exception ex) {
            failures++;
            Console.WriteLine("FAIL awaited invocation: " + ex.Message);
        }

        try {
            Check(await ExceptionScopeFollowsItsFlow(), "An exception scope lost or borrowed a fault across threads");
            Console.WriteLine("PASS exception scope follows its logical flow");
        }
        catch (Exception ex) {
            failures++;
            Console.WriteLine("FAIL exception scope follows its logical flow: " + ex.Message);
        }

        try {
            await ExceptionReportCaptureIsBounded();
            Console.WriteLine("PASS exception report capture is bounded to its logical flow");
        }
        catch (Exception ex) {
            failures++;
            Console.WriteLine("FAIL exception report capture is bounded to its logical flow: " + ex.Message);
        }

        Console.WriteLine($"{cases.Length + 3 - failures}/{cases.Length + 3} passed");
        return failures == 0 ? 0 : 1;
    }

    // A fault recorded by another flow must not reach a scope, and the scope's own faults must follow it wherever an
    // await resumes the flow; a nested scope sees only what happened while it was open
    private static async Task<bool> ExceptionScopeFollowsItsFlow()
    {
        using ScriptExceptions.Scope outer = ScriptExceptions.OpenScope();
        var foreign = new System.Threading.Thread(
            () => ScriptExceptions.RecordCaught(new InvalidOperationException("foreign flow")));

        using (System.Threading.ExecutionContext.SuppressFlow())
        {
            foreign.Start();
        }

        foreign.Join();
        await Task.Yield();
        ScriptExceptions.RecordCaught(new InvalidOperationException("own flow"));
        int innerCount;

        using (ScriptExceptions.Scope inner = ScriptExceptions.OpenScope())
        {
            await Task.Delay(1);
            ScriptExceptions.RecordCaught(new InvalidOperationException("nested flow"));
            innerCount = inner.Count;
        }

        return innerCount == 1 && outer.Count == 2;
    }

    private static async Task ExceptionReportCaptureIsBounded()
    {
        int globalBefore = ScriptExceptions.GlobalCount;
        int reportsBefore = Native.ReportedExceptions;
        using ScriptExceptions.Scope outer = ScriptExceptions.OpenScope();
        ScriptExceptions.Report(new InvalidOperationException("ordinary report"));
        Check(Native.ReportedExceptions == reportsBefore + 1, "Ordinary reports must reach native notification");

        using ScriptExceptions.Scope capture = ScriptExceptions.OpenCaptureScope();
        await Task.Yield();
        ScriptExceptions.Report(new InvalidOperationException("captured report"));
        Check(Native.ReportedExceptions == reportsBefore + 1,
              "Captured reports must not request native error handling");
        Check(Native.LastLog.Contains("System.InvalidOperationException: captured report", StringComparison.Ordinal),
              "Capture must preserve the reported exception's type and message in the text log");
        using (ScriptExceptions.Scope nested = ScriptExceptions.OpenScope())
        {
            ScriptExceptions.Report(new InvalidOperationException("nested report"));
            Check(nested.Count == 1, "An ordinary nested scope must retain its own count");
        }
        Check(capture.Count == 2 && outer.Count == 3, "Captured reports must remain in all accounting scopes");

        var foreign =
            new System.Threading.Thread(() => ScriptExceptions.Report(new InvalidOperationException("foreign report")));
        using (System.Threading.ExecutionContext.SuppressFlow())
        {
            foreign.Start();
        }
        foreign.Join();
        Check(Native.ReportedExceptions == reportsBefore + 2 && capture.Count == 2,
              "Capturing one flow must not hide an unrelated flow's report");

        TaskCompletionSource release = new(TaskCreationOptions.RunContinuationsAsynchronously);
        Task lateReport =
            Task.Run(async () =>
                     {
                         await release.Task;
                         ScriptExceptions.Report(new InvalidOperationException("report after capture disposal"));
                     });
        capture.Dispose();
        release.SetResult();
        await lateReport;
        ScriptExceptions.Report(new InvalidOperationException("ordinary report after capture"));
        Check(Native.ReportedExceptions == reportsBefore + 4,
              "Disposed captures must not suppress parent or retained child-flow reports");

        using (ScriptExceptions.Scope deferredCapture = ScriptExceptions.OpenCaptureScope())
        {
            TaskCompletionSource pending = new(TaskCreationOptions.RunContinuationsAsynchronously);
            ScriptExceptions.ObserveTask(pending.Task, deferred: true);
            pending.SetException(new InvalidOperationException("deferred report"));
            Check(System.Threading.SpinWait.SpinUntil(() => ScriptExceptions.PendingTaskCount == 0, 10000),
                  "Deferred failure accounting must complete");
            Check(deferredCapture.Count == 0 && Native.ReportedExceptions == reportsBefore + 5,
                  "Deferred faults must retain global-only accounting and native notification");
        }
        Check(ScriptExceptions.GlobalCount == globalBefore + 7, "Capture must not remove any global fault");
    }

    private static void Check(bool condition, string message)
    {
        if (!condition) {
            throw new CheckFailedException(message);
        }
    }

    private static void ExpectThrows<TException>(Action action, string message)
        where TException : Exception
    {
        try {
            action();
        }
        catch (TException exception) when (exception.GetType() == typeof(TException)) {
            return;
        }

        throw new CheckFailedException(message);
    }
}

// A failed check, typed apart so a case that expects an engine exception cannot swallow it
internal sealed class CheckFailedException : Exception
{
    public CheckFailedException(string message) : base(message)
    {
    }
}

namespace ExampleGame
{
public enum ByteEnum : byte
{
    Value = 7
}

public sealed class First
{
}
public sealed class Second
{
}
public sealed class ProbeFailure : Exception
{
    public ProbeFailure() : base("Dispatch probe failure")
    {
    }
}
public static class DispatchProbe
{
    internal static CritterProperty EnumValue;
    internal static int OverloadValue;
    internal static int AdminCallCount;
    internal static bool AsyncFinished;
    [CallableByName]
    public static void WriteInt(ref int value)
    {
        value = 42;
    }
    [CallableByName]
    public static void WriteLargeInt(ref int value)
    {
        value = 300;
    }
    [CallableByName]
    public static int ReturnInt()
    {
        return 42;
    }
    [CallableByName]
    public static string FormatInt(int value)
    {
        return "[" + value + "]";
    }
    [CallableByName]
    public static void TakeEnum(CritterProperty value)
    {
        EnumValue = value;
    }
    internal static any AnyValue;
    internal static int IntValue;
    [CallableByName]
    public static void TakeAny(any value)
    {
        AnyValue = value;
    }
    [CallableByName]
    public static void TakeInt(int value)
    {
        IntValue = value;
    }
    [CallableByName]
    public static void NoArgs()
    {
    }
    [CallableByName]
    public static void Throws()
    {
        throw new ProbeFailure();
    }
    [CallableByName]
    public static void Overload(First value)
    {
        OverloadValue = 1;
    }
    [CallableByName]
    public static void Overload(Second value)
    {
        OverloadValue = 2;
    }
    public static Action MakeLambda()
    {
        return () => NoArgs();
    }
    public static async Task YieldOnce()
    {
        await Task.Yield();
    }
    [CallableByName]
    public static async Task AsyncCall()
    {
        await Task.Yield();
        AsyncFinished = true;
    }
    [ServerRemoteCall]
    public static void VoidRemote()
    {
    }
    public static TaskCompletionSource? RemoteCompletionSource { get; set; }

    [ServerRemoteCall]
    public static async Task AsyncRemote()
    {
        TaskCompletionSource? source = RemoteCompletionSource;

        if (source != null) {
            await source.Task;
            return;
        }

        await Task.Yield();
    }
    internal static TaskCompletionSource? ZeroParameterRemoteSource;
    [ServerRemoteCall]
    public static Task ZeroParameterRemote() => ZeroParameterRemoteSource!.Task;

    internal static TaskCompletionSource? TwoParameterRemoteSource;
    internal static int RemoteNumber;
    internal static string RemoteText = "";
    [ServerRemoteCall]
    public static Task TwoParameterRemote(int number, string text)
    {
        RemoteNumber = number;
        RemoteText = text;
        return TwoParameterRemoteSource!.Task;
    }

    internal static TaskCompletionSource? SixteenParameterRemoteSource;
    internal static int RemoteWideValue;
    [ServerRemoteCall]
    public static Task SixteenParameterRemote(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j,
                                              int k, int l, int m, int n, int o, int p)
    {
        RemoteWideValue = a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + 11 * k + 12 * l +
                          13 * m + 14 * n + 15 * o + 16 * p;
        return SixteenParameterRemoteSource!.Task;
    }

    internal static TaskCompletionSource<int>? GenericRemoteSource;
    [ServerRemoteCall]
    public static Task<int> GenericRemote() => GenericRemoteSource!.Task;

    [ServerRemoteCall]
    public static void VoidTwoRemote(int number, string text)
    {
        RemoteNumber = number;
        RemoteText = text;
    }

    internal static void ResetRemoteCallProbes()
    {
        ZeroParameterRemoteSource?.TrySetResult();
        ZeroParameterRemoteSource = null;
        TwoParameterRemoteSource?.TrySetResult();
        TwoParameterRemoteSource = null;
        SixteenParameterRemoteSource?.TrySetResult();
        SixteenParameterRemoteSource = null;
        GenericRemoteSource?.TrySetResult(0);
        GenericRemoteSource = null;
        RemoteCompletionSource?.TrySetResult();
        RemoteCompletionSource = null;
        RemoteNumber = 0;
        RemoteText = "";
        RemoteWideValue = 0;
    }
    public static Action MakeCapturingLambda(Action callback)
    {
        int marker = OverloadValue;
        return () =>
        {
            callback();
            OverloadValue = marker;
        };
    }
    [AdminRemoteCall]
    public static void AdminOnly()
    {
        AdminCallCount++;
    }
    public static class Inner
    {
        internal static bool Marked;
        [CallableByName]
        public static void Mark()
        {
            Marked = true;
        }
    }
    public static void Unmarked()
    {
    }
}
}

namespace FirstEnums
{
public enum Shared
{
    Value = 1
}
}
namespace SecondEnums
{
public enum Shared
{
    Value = 2
}
}
