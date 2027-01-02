from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess

import pytest


ENGINE = Path(__file__).resolve().parents[2]
CORE = ENGINE / "Source/Scripting/Managed/CoreScripts"
PROJECT = """<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net10.0</TargetFramework><OutputType>Exe</OutputType><Nullable>enable</Nullable><ImplicitUsings>disable</ImplicitUsings><TreatWarningsAsErrors>true</TreatWarningsAsErrors><NoWarn>$(NoWarn);CS8981</NoWarn></PropertyGroup>
</Project>
"""

PROBE_SOURCE = r"""
using System;
using System.Reflection;
using System.Threading;
using System.Threading.Tasks;
using FOnline;

internal static class Program
{
    private static readonly TaskCompletionSource<bool> Resume = new();
    private static int stage;
    private static int returned;
    private static readonly TaskCompletionSource<bool> Second = new();
    private static int ownerThread;
    private static int resumedThread;
    private static int unrelatedStage;
    private static bool runModule;
    private static readonly ManualResetEventSlim NestedReturned = new();


    private static int Main(string[] args)
    {
        AppDomain.CurrentDomain.UnhandledException += (_, e) => Console.WriteLine("UNHANDLED terminating=" + e.IsTerminating + " recorded=" + ScriptExceptions.GlobalCount + " " + e.ExceptionObject);
        string boundary = args[0];
        string kind = args[1];
        ownerThread = Environment.CurrentManagedThreadId;
        if (kind.StartsWith("tracked-")) return TrackedCallback(kind);
        if (kind.StartsWith("guard-")) return CheckInitializationGuard(kind == "guard-reject");
        if (kind == "literal-int") return LiteralDelay(ScriptTask.Delay(7), 7, 2);
        if (kind == "literal-raw") return LiteralDelay(ScriptTask.Delay(new timespan(7)), 7, 0);
        if (kind == "nested-result-yield") return NestedResultYield();
        if (kind == "nested-result-external") return NestedResultExternal();
        if (kind == "nested-sync-in-async") return NestedSyncInAsync();
        if (kind == "detached-child") return DetachedChild();
        if (kind == "sync-shutdown") return SynchronousShutdown();
        if (kind == "late-result") return LateResult(boundary);
        if (kind == "nested") return Nested();
        if (kind == "shutdown") return Shutdown();
        if (kind == "late-yield") return LateYield();
        if (kind == "reject-yield") return RejectYield(boundary);

        if (kind == "identity")
        {
            var first = new CallbackOwner();
            var second = new CallbackOwner();
            Func<Task> firstDelegate = first.Run;
            Func<Task> firstAgain = first.Run;
            Func<Task> secondDelegate = second.Run;
            Func<Task<int>> withResult = first.Run;
            string key = Native.GetDelegateKey(firstDelegate);
            bool stable = key == Native.GetDelegateKey(firstAgain);
            bool distinct = key != Native.GetDelegateKey(secondDelegate);
            bool covariant = key == Native.GetDelegateKey(withResult);
            Console.WriteLine("IDENTITY stable=" + stable + " distinct=" + distinct + " covariant=" + covariant);
            return stable && distinct && covariant ? 0 : 26;
        }
        if (kind == "held-entry") return HeldEntry();
        if (kind == "generic-result")
        {
            object? result = Native.InvokeCallback((Func<Task<int>>)(() => Task.FromResult(42)), Array.Empty<object>());
            Console.WriteLine("GENERIC_RESULT " + result);
            return result is int value && value == 42 ? 0 : 25;
        }
        bool returnsTask = kind != "void";
        Delegate callback = kind == "covariant-task" ? (Func<Task>)RunGenericTask : returnsTask ? (Func<Task>)RunTask : (Action)RunVoid;
        if (kind == "covariant-task")
        {
            _ = Task.Run(() =>
            {
                Thread.Sleep(2000);
                if (Volatile.Read(ref returned) == 0)
                {
                    Console.WriteLine("CALLBACK_BLOCKED_BEFORE_RESUME");
                    Environment.Exit(24);
                }
            });
        }
        Console.WriteLine("CONTEXT " + (SynchronizationContext.Current == null ? "null" : "present"));
        if (boundary == "event")
        {
            Console.WriteLine("EVENT_RESULT " + Native.InvokeEvent(callback, false, Array.Empty<object>()));
        }
        else
        {
            Console.WriteLine("CALLBACK_RESULT " + (Native.InvokeCallback(callback, Array.Empty<object>()) == null ? "null" : "value"));
        }
        Volatile.Write(ref returned, 1);
        Console.WriteLine("RETURNED stage=" + stage + " recorded=" + ScriptExceptions.GlobalCount);
        if (stage != 1 || Resume.Task.IsCompleted) return 20;
        Resume.SetResult(true);
        if (returnsTask || kind == "void")
        {
            if (!PumpUntil(() => ScriptExceptions.GlobalCount == 1)) return 21;
            Console.WriteLine("TASK_OBSERVED stage=" + stage + " recorded=" + ScriptExceptions.GlobalCount);
            return stage == 2 && resumedThread == ownerThread ? 0 : 22;
        }
        Thread.Sleep(5000);
        Console.WriteLine("VOID_UNEXPECTEDLY_SURVIVED");
        return 23;
    }


    private static int TrackedCallback(string kind)
    {
        MethodInfo? invoke = typeof(Native).GetMethod("InvokeTrackedCallback", BindingFlags.NonPublic | BindingFlags.Static);
        if (invoke == null) { Console.WriteLine("TRACKED_MISSING"); return 50; }
        using ScriptExceptions.Scope scope = ScriptExceptions.OpenScope();
        TaskCompletionSource<bool> gate = new(kind == "tracked-async" ? TaskCreationOptions.RunContinuationsAsynchronously : TaskCreationOptions.None);
        async Task Callback()
        {
            stage = 1;
            await gate.Task;
            stage = 2;
            if (kind == "tracked-fault") throw new InvalidOperationException("tracked-deferred-fault");
        }
        if (kind == "tracked-shutdown" || kind == "tracked-async") stage = 1;
        Func<Task> callback = kind switch {
            "tracked-sync" => () => Task.CompletedTask,
            "tracked-shutdown" => () => gate.Task,
            "tracked-async" => () => gate.Task,
            "tracked-sync-fault" => () => Task.FromException(new InvalidOperationException("tracked-sync-fault")),
            "tracked-sync-cancel" => () => Task.FromCanceled(new CancellationToken(true)),
            "tracked-sync-throw" => () => throw new InvalidOperationException("tracked-sync-throw"),
            _ => Callback,
        };
        object? result;
        bool detached = kind.StartsWith("tracked-detached-", StringComparison.Ordinal);
        if (detached) {
            Native.BindBackend(new IntPtr(1)); // Only the substituted native completion boundary uses this token.
            stage = 1;
            callback = () => gate.Task;
        }
        try { result = invoke.Invoke(null, new object[] { callback, Array.Empty<object>(), 42UL, detached, detached }); }
        catch (TargetInvocationException) when (kind.StartsWith("tracked-sync-", StringComparison.Ordinal)) {
            Console.WriteLine("TRACKED_SYNC_FAILURE global=" + ScriptExceptions.GlobalCount + " scope=" + scope.Count);
            return ScriptExceptions.GlobalCount == 1 && scope.Count == 1 && TrackedCompletion.Count == 0 ? 0 : 57;
        }
        if (result is not int pending) return 51;
        if (kind == "tracked-sync") return pending == 0 && TrackedCompletion.Count == 0 ? 0 : 52;
        if (pending != 1 || stage != 1 || TrackedCompletion.Count != 0) return 53;
        if (kind == "tracked-shutdown") {
            Native.ShutdownContinuations();
            gate.SetException(new InvalidOperationException("tracked-shutdown-fault"));
            Native.PumpContinuations();
            return PumpUntil(() => ScriptExceptions.GlobalCount == 1) && TrackedCompletion.Count == 0 && scope.Count == 0 ? 0 : 58;
        }
        if (detached) {
            if (kind == "tracked-detached-quiescence") {
                TaskCompletionSource<bool> late = new();
                Native.InvokeTrackedCallback(() => late.Task, Array.Empty<object>(), 43UL, true, true);
                TrackedCompletion.Block = true;
                Thread blockedFinisher = new(() => gate.SetResult(true));
                using ManualResetEventSlim closing = new();
                using ManualResetEventSlim closed = new();
                Thread closer = new(() => { closing.Set(); Native.BeginBackendTeardown(); closed.Set(); });
                blockedFinisher.Start();
                bool entered = TrackedCompletion.Entered.Wait(5000);
                bool blocked = false;
                try {
                    closer.Start();
                    if (entered && closing.Wait(5000)) {
                        // Inspect actual monitor blocking, not a timing window before the closer was scheduled.
                        bool settled = SpinWait.SpinUntil(() => closed.IsSet ||
                            (closer.ThreadState & ThreadState.WaitSleepJoin) != 0, 5000);
                        blocked = settled && !closed.IsSet;
                    }
                }
                finally {
                    TrackedCompletion.Release.Set();
                    blockedFinisher.Join();
                    closer.Join();
                }
                late.SetResult(true);
                Console.WriteLine("QUIESCENCE entered=" + entered + " blocked=" + blocked + " closed=" + closed.IsSet + " count=" + TrackedCompletion.Count);
                return entered && blocked && closed.IsSet && TrackedCompletion.Count == 1 ? 0 : 60;
            }
            bool shutdown = kind == "tracked-detached-shutdown";
            if (shutdown) Native.BeginBackendTeardown();
            Thread finisher = new(() => {
                if (kind == "tracked-detached-cancel") gate.SetCanceled();
                else if (kind == "tracked-detached-fault") gate.SetException(new InvalidOperationException("detached-fault"));
                else gate.SetResult(true);
            });
            finisher.Start(); finisher.Join();
            // No PumpContinuations: a terminal detached task must release accounting independently.
            int expected = shutdown ? 0 : 1;
            int errors = kind == "tracked-detached-fault" ? 1 : 0;
            bool ok = TrackedCompletion.Count == expected && ScriptExceptions.GlobalCount == errors;
            Console.WriteLine("DETACHED count=" + TrackedCompletion.Count + " success=" + TrackedCompletion.Success);
            return ok && (shutdown || TrackedCompletion.Success == (kind == "tracked-detached-success")) ? 0 : 59;
        }
        if (kind == "tracked-cancel") gate.SetCanceled(); else gate.SetResult(true);
        if (!PumpUntil(() => TrackedCompletion.Count == 1)) return 54;
        bool success = kind == "tracked-success" || kind == "tracked-async";
        int faults = kind == "tracked-fault" ? 1 : 0;
        if (!PumpUntil(() => ScriptExceptions.GlobalCount == faults)) return 55;
        Native.PumpContinuations();
        Console.WriteLine("TRACKED count=" + TrackedCompletion.Count + " success=" + TrackedCompletion.Success + " global=" + ScriptExceptions.GlobalCount + " scope=" + scope.Count);
        return TrackedCompletion.Count == 1 && TrackedCompletion.Id == 42UL && TrackedCompletion.Success == success && ScriptExceptions.GlobalCount == faults && scope.Count == 0 ? 0 : 56;
    }

    private static async Task YieldChild()
    {
        await ScriptTask.Delay(0);
    }

    private static async Task<int> CaptureYieldChild()
    {
        Task child = Task.CompletedTask;
        try
        {
            Native.InvokeCallback((Func<Task>)(() => child = YieldChild()), Array.Empty<object>());
            Console.WriteLine("NESTED_YIELD_REGISTERED timers=" + Game.TimerCount);
            await child;
        }
        catch (Exception ex)
        {
            if (ex.ToString().Contains("A synchronous script callback cannot yield an engine timer")) return 42;
            throw;
        }
        return -1;
    }

    private static int NestedResultYield()
    {
        object? result = Native.InvokeCallback((Func<Task<int>>)CaptureYieldChild, Array.Empty<object>());
        Console.WriteLine("NESTED_RESULT_YIELD result=" + result + " timers=" + Game.TimerCount);
        return result is int value && value == 42 && Game.TimerCount == 0 ? 0 : 40;
    }

    private static async Task<int> CaptureExternalChild()
    {
        Task child = Task.CompletedTask;
        Native.InvokeCallback((Func<Task>)(() => child = DelayedResult()), Array.Empty<object>());
        if (child.IsCompleted) throw new Exception("nested child completed before release");
        NestedReturned.Set();
        await child;
        return 42;
    }

    private static int NestedResultExternal()
    {
        Thread worker = new(() =>
        {
            if (!NestedReturned.Wait(5000)) return;
            Resume.SetResult(true);
            Console.WriteLine("NESTED_EXTERNAL_COMPLETED");
        });
        worker.Start();
        object? result = Native.InvokeCallback((Func<Task<int>>)CaptureExternalChild, Array.Empty<object>());
        worker.Join();
        Console.WriteLine("NESTED_RESULT_EXTERNAL result=" + result + " owner=" + (resumedThread == ownerThread));
        return result is int value && value == 42 && resumedThread == ownerThread && ScriptExceptions.GlobalCount == 0 ? 0 : 41;
    }

    private static async Task OuterAsynchronousCallback()
    {
        object? result = Native.InvokeCallback((Func<Task<int>>)DelayedResult, Array.Empty<object>());
        if (result is not int value || value != 42) throw new Exception("nested synchronous result lost");
        await Second.Task;
        stage = 3;
        resumedThread = Environment.CurrentManagedThreadId;
    }

    private static int NestedSyncInAsync()
    {
        Thread worker = new(() =>
        {
            if (SpinWait.SpinUntil(() => Volatile.Read(ref stage) == 1, 5000)) Resume.SetResult(true);
        });
        worker.Start();
        Native.InvokeCallback((Func<Task>)OuterAsynchronousCallback, Array.Empty<object>());
        worker.Join();
        bool returnedAfterSync = stage == 2;
        Second.SetResult(true);
        if (!PumpUntil(() => stage == 3)) return 42;
        Console.WriteLine("NESTED_SYNC_IN_ASYNC returned=" + returnedAfterSync + " owner=" + (resumedThread == ownerThread));
        return returnedAfterSync && resumedThread == ownerThread && ScriptExceptions.GlobalCount == 0 ? 0 : 43;
    }

    private static async Task DeferredChild()
    {
        stage = 1;
        await Resume.Task;
        await ScriptTask.Delay(0);
        stage = 2;
        resumedThread = Environment.CurrentManagedThreadId;
    }

    private static Task<int> DetachFromResult()
    {
        Native.InvokeCallback((Func<Task>)DeferredChild, Array.Empty<object>());
        return Task.FromResult(42);
    }

    private static int DetachedChild()
    {
        object? result = Native.InvokeCallback((Func<Task<int>>)DetachFromResult, Array.Empty<object>());
        Thread worker = new(() => Resume.SetResult(true));
        worker.Start(); worker.Join();
        bool deferred = stage == 1 && Game.TimerCount == 0;
        Native.PumpContinuations();
        if (Game.TimerCount != 1) return 44;
        Game.FireTimer();
        if (!PumpUntil(() => stage == 2)) return 45;
        Console.WriteLine("DETACHED_CHILD result=" + result + " deferred=" + deferred + " owner=" + (resumedThread == ownerThread) + " timers=" + Game.TimerCount);
        return result is int value && value == 42 && deferred && resumedThread == ownerThread && ScriptExceptions.GlobalCount == 0 ? 0 : 46;
    }

    private static int SynchronousShutdown()
    {
        Thread worker = new(() =>
        {
            if (SpinWait.SpinUntil(() => Volatile.Read(ref stage) == 1, 5000)) Native.ShutdownContinuations();
        });
        worker.Start();
        bool rejected = false;
        try
        {
            Native.InvokeCallback((Func<Task<int>>)DelayedResult, Array.Empty<object>());
        }
        catch (ObjectDisposedException)
        {
            rejected = true;
        }
        worker.Join();
        Console.WriteLine("SYNC_SHUTDOWN rejected=" + rejected + " stage=" + stage);
        return rejected && stage == 1 ? 0 : 47;
    }

    private static int CheckInitializationGuard(bool expectRejection)
    {
        bool rejected = false;
        try
        {
            typeof(Initializator).GetMethod("InitializeEarly", BindingFlags.NonPublic | BindingFlags.Static)!.Invoke(null, null);
        }
        catch (TargetInvocationException ex)
        {
            Console.WriteLine("GUARD_DIAGNOSTIC " + ex.InnerException?.Message);
            rejected = ex.InnerException is InvalidOperationException && ex.InnerException.Message.StartsWith("Async void script methods are not supported; return Task:");
        }
        int registered = ScriptFuncRegistration.Calls + RemoteCallScriptFuncs.Calls;
        Console.WriteLine("GUARD rejected=" + rejected + " registrations=" + registered);
        return rejected == expectRejection && registered == (expectRejection ? 0 : 2) ? 0 : 38;
    }

    private static int LiteralDelay(Task task, long value, int place)
    {
        bool deferred = !task.IsCompleted && Game.TimerCount == 1;
        bool transported = Game.DurationValue == value && Game.DurationPlace == place;

        Game.FireTimer();

        bool completed = PumpUntil(() => task.IsCompletedSuccessfully);
        Console.WriteLine("LITERAL_DELAY value=" + Game.DurationValue + " place=" + Game.DurationPlace + " deferred=" + deferred + " completed=" + completed);
        return transported && deferred && completed ? 0 : 48;
    }

    private static bool PumpUntil(Func<bool> condition)
    {
        return SpinWait.SpinUntil(() => { Native.PumpContinuations(); return condition(); }, 5000);
    }

    private static async Task MarkUnrelated()
    {
        await Second.Task;
        unrelatedStage = 1;
    }

    private static async Task<int> DelayedResult()
    {
        stage = 1;
        await Resume.Task;
        resumedThread = Environment.CurrentManagedThreadId;
        stage = 2;
        return 42;
    }

    private static async Task<EventResult> DelayedEventResult()
    {
        await DelayedResult();
        return EventResult.StopChain;
    }

    private static int LateResult(string boundary)
    {
        Native.InvokeCallback((Func<Task>)MarkUnrelated, Array.Empty<object>());
        Second.SetResult(true);
        Thread worker = new(() =>
        {
            if (!SpinWait.SpinUntil(() => Volatile.Read(ref stage) == 1, 5000)) return;
            Resume.SetResult(true);
        });
        worker.Start();
        object? result = boundary == "event"
            ? Native.InvokeEvent((Func<Task<EventResult>>)DelayedEventResult, true, Array.Empty<object>())
            : Native.InvokeCallback((Func<Task<int>>)DelayedResult, Array.Empty<object>());
        worker.Join();
        bool correctResult = boundary == "event" ? result is EventResult.StopChain : result is int value && value == 42;
        bool isolated = unrelatedStage == 0;
        bool owner = resumedThread == ownerThread;
        Native.PumpContinuations();
        Console.WriteLine("LATE_RESULT correct=" + correctResult + " owner=" + owner + " isolated=" + isolated + " unrelated=" + unrelatedStage);
        return correctResult && owner && isolated && unrelatedStage == 1 ? 0 : 30;
    }

    private static async Task NestedTask()
    {
        stage = 1;
        await Resume.Task;
        if (Environment.CurrentManagedThreadId != ownerThread) throw new Exception("first continuation left owner");
        stage = 2;
        await Second.Task;
        resumedThread = Environment.CurrentManagedThreadId;
        stage = 3;
        throw new InvalidOperationException("nested-delayed-fault");
    }

    private static int Nested()
    {
        Native.InvokeCallback((Func<Task>)NestedTask, Array.Empty<object>());
        Thread first = new(() => Resume.SetResult(true));
        first.Start(); first.Join();
        bool deferred = stage == 1;
        if (!PumpUntil(() => stage == 2)) return 31;
        Thread second = new(() => Second.SetResult(true));
        second.Start(); second.Join();
        deferred &= stage == 2;
        if (!PumpUntil(() => ScriptExceptions.GlobalCount == 1)) return 32;
        Console.WriteLine("NESTED deferred=" + deferred + " stage=" + stage + " owner=" + (resumedThread == ownerThread));
        return deferred && stage == 3 && resumedThread == ownerThread ? 0 : 33;
    }

    private static async Task WaitForShutdown(Task task)
    {
        await task;
        stage++;
    }

    private static int Shutdown()
    {
        Native.InvokeCallback((Func<Task>)(() => WaitForShutdown(Resume.Task)), Array.Empty<object>());
        Native.InvokeCallback((Func<Task>)(() => WaitForShutdown(Second.Task)), Array.Empty<object>());
        Resume.SetResult(true);
        Native.ShutdownContinuations();
        Second.SetResult(true);
        Native.PumpContinuations();
        Console.WriteLine("SHUTDOWN stage=" + stage + " recorded=" + ScriptExceptions.GlobalCount);
        return stage == 0 && ScriptExceptions.GlobalCount == 0 ? 0 : 34;
    }

    private static Task RegisterLateYield()
    {
        var awaiter = ScriptTask.Delay(1).GetAwaiter();
        if (awaiter.IsCompleted) throw new Exception("timer completed before explicit fire");
        Game.FireTimer();
        stage = 1;
        awaiter.UnsafeOnCompleted(() => { resumedThread = Environment.CurrentManagedThreadId; stage = 2; });
        return Task.CompletedTask;
    }

    private static int LateYield()
    {
        Native.InvokeCallback((Func<Task>)RegisterLateYield, Array.Empty<object>());
        bool deferred = stage == 1;
        if (!PumpUntil(() => stage == 2)) return 35;
        Console.WriteLine("LATE_YIELD deferred=" + deferred + " owner=" + (resumedThread == ownerThread) + " timers=" + Game.TimerCount);
        return deferred && resumedThread == ownerThread && Game.TimerCount == 1 ? 0 : 36;
    }

    private static async Task<int> YieldResult()
    {
        await ScriptTask.Delay(1);
        return 42;
    }

    private static async Task<EventResult> YieldEventResult()
    {
        await ScriptTask.Delay(1);
        return EventResult.ContinueChain;
    }

    [ModuleInit]
    public static void ModuleYield()
    {
        if (runModule) ScriptTask.Delay(1);
    }

    private static int RejectYield(string boundary)
    {
        bool rejected = false;
        try
        {
            if (boundary == "event")
            {
                rejected = Native.InvokeEvent((Func<Task<EventResult>>)YieldEventResult, true, Array.Empty<object>()) == EventResult.StopChain;
            }
            else if (boundary == "module")
            {
                runModule = true;
                typeof(Initializator).GetMethod("Initialize", BindingFlags.NonPublic | BindingFlags.Static)!.Invoke(null, null);
            }
            else Native.InvokeCallback((Func<Task<int>>)YieldResult, Array.Empty<object>());
        }
        catch (Exception ex)
        {
            rejected = ex.ToString().Contains("A synchronous script callback cannot yield an engine timer");
        }
        Console.WriteLine("YIELD_REJECTED " + rejected + " timers=" + Game.TimerCount);
        return rejected && Game.TimerCount == 0 ? 0 : 37;
    }

    private static bool AnswerHeld(int left, string? right) => left == 7 && right == null;
    private static async Task<int> AnswerHeldAsync(int value) { await Task.Yield(); return value + 1; }
    private static void FailHeld() => throw new ArgumentException("held-entry-probe");

    private static string HeldFailure(Delegate func)
    {
        try { ScriptFunc.InvokeEntry(func); return "none"; }
        catch (Exception ex) { return ex.GetType().Name + ":" + ex.Message; }
    }

    private static int HeldEntry()
    {
        object? answer = ScriptFunc.InvokeEntry((Func<int, string?, bool>)AnswerHeld, 7, null);
        object? awaited = ScriptFunc.InvokeEntry((Func<int, Task<int>>)AnswerHeldAsync, 41);
        string thrown = HeldFailure((Action)FailHeld);
        string faulted = HeldFailure((Func<Task>)(() => Task.FromException(new ArgumentException("held-task-probe"))));
        int immediate = ScriptExceptions.GlobalCount;
        object? continued = ScriptFunc.InvokeEntry((Func<Task>)RunTask);
        bool deferred = stage == 1;
        Resume.SetResult(true);
        bool observed = PumpUntil(() => ScriptExceptions.GlobalCount == immediate + 1);
        Console.WriteLine("HELD_ENTRY answer=" + answer + " awaited=" + awaited + " thrown=" + thrown + " faulted=" + faulted);
        Console.WriteLine("HELD_TASK continued=" + (continued ?? "null") + " deferred=" + deferred + " observed=" + observed + " stage=" + stage + " context=" + (SynchronizationContext.Current == null ? "null" : "present"));
        return 0;
    }

    private sealed class CallbackOwner
    {
        public Task<int> Run() => Task.FromResult(42);
    }

    private static async void RunVoid()
    {
        stage = 1;
        await Resume.Task;
        stage = 2;
        resumedThread = Environment.CurrentManagedThreadId;
        throw new InvalidOperationException("delayed-async-void-probe");
    }

    private static async Task<int> RunGenericTask()
    {
        stage = 1;
        await Resume.Task;
        stage = 2;
        resumedThread = Environment.CurrentManagedThreadId;
        throw new InvalidOperationException("delayed-covariant-task-probe");
    }

    private static async Task RunTask()
    {
        stage = 1;
        await Resume.Task;
        stage = 2;
        resumedThread = Environment.CurrentManagedThreadId;
        throw new InvalidOperationException("delayed-task-probe");
    }
}

namespace FOnline
{
    public class Entity
    {
        internal IntPtr EntityPtr => IntPtr.Zero;
        internal bool IsWrapperOf(IntPtr entityPtr) => entityPtr == IntPtr.Zero;
    }
    public readonly struct timespan
    {
        public readonly long value;
        public readonly int place;
        public timespan(long value) { this.value = value; place = 0; }
        public timespan(long value, int place) { this.value = value; this.place = place; }
    }
    public static partial class Game
    {
        private static Action? timer;
        public static int TimerCount;
        public static long DurationValue;
        public static int DurationPlace;
        public static void StartTimeEvent(timespan duration, Action callback)
        {
            TimerCount++;
            DurationValue = duration.value;
            DurationPlace = duration.place;
            timer = callback;
        }
        public static void FireTimer() => (timer ?? throw new Exception("timer missing"))();
    }
    public static class ScriptFuncRegistration { public static int Calls; public static void RegisterEngineAttributeFuncs() { Calls++; } }
    public static class RemoteCallScriptFuncs { public static int Calls; public static void RegisterRemoteCalls() { Calls++; } }
    public static class AgentTools
    {
        public sealed class DeclaredTool { }
        internal static System.Collections.Generic.List<DeclaredTool> CollectDeclaredTools(System.Reflection.Assembly assembly) => new();
        internal static void RegisterDeclaredTools(System.Collections.Generic.List<DeclaredTool> tools) { }
    }

    public enum EventResult { ContinueChain, StopChain }
    public readonly struct hstring
    {
        private readonly string value;
        public hstring(string value) { this.value = value; }
        public static hstring FromString(string value) => new(value);
        public override string ToString() => value;
    }
}
"""


@pytest.fixture(scope="module")
def callback_probe(tmp_path_factory):
    dotnet = shutil.which("dotnet")
    if dotnet is None:
        pytest.skip("dotnet SDK is required for actual managed callback dispatch")
    output = tmp_path_factory.mktemp("managed-callback-dispatch")
    return build_probe(dotnet, output, PROBE_SOURCE)


def replace_internal_call(source, declaration, replacement):
    pattern = re.compile(
        r"(?m)^(?P<indent>[ \t]*)\[MethodImpl\(MethodImplOptions\.InternalCall\)\]\r?\n"
        + r"(?P=indent)" + re.escape(declaration) + r"$"
    )
    source, count = pattern.subn(lambda match: match.group("indent") + replacement, source)
    assert count == 1
    return source


def build_probe(dotnet, output, probe_source, *, project_source=PROJECT):
    (output / ".editorconfig").write_text("root = true\n", encoding="utf-8")
    for name in ("Native.cs", "Any.cs", "ScriptFunc.cs", "ScriptExceptions.cs", "Enums.cs", "Attributes.cs", "Invariant.cs", "ScriptTask.cs", "TimePlace.cs", "ScriptSynchronizationContext.cs", "ScriptEntryNames.cs", "ScriptTypes.cs", "Initializator.cs"):
        source = (CORE / name).read_text(encoding="utf-8")
        if name == "Native.cs":
            # External reporting and native continuation entry are the only substituted boundaries
            source = replace_internal_call(source, "internal static extern void Log(string text);",
                                           'internal static void Log(string text) => Console.WriteLine("ENGINE_RECORDED " + text);')
            source = replace_internal_call(source, "private static extern void ReportExceptionInternal(string summary, string? nativeError, long[] frames);",
                                           'private static void ReportExceptionInternal(string summary, string? nativeError, long[] frames) => Log(summary);')
            source = replace_internal_call(source, "private static extern string? RunScriptContinuationInternal(IntPtr backend, Action continuation);",
                                           "private static string? RunScriptContinuationInternal(IntPtr backend, Action continuation) { continuation(); return null; }")
            source = replace_internal_call(source, "private static extern void SignalContinuationsReadyInternal(IntPtr backend);",
                                           "private static void SignalContinuationsReadyInternal(IntPtr backend) { }")
            if "CompleteScriptCallInternal" in source:
                source = replace_internal_call(source, "private static extern string? CompleteScriptCallInternal(IntPtr backend, ulong id, bool success);",
                                               "private static string? CompleteScriptCallInternal(IntPtr backend, ulong id, bool success) { if (TrackedCompletion.Block) { TrackedCompletion.Entered.Set(); TrackedCompletion.Release.Wait(); } TrackedCompletion.Count++; TrackedCompletion.Id = id; TrackedCompletion.Success = success; return null; }")
        (output / name).write_text(source, encoding="utf-8")
    (output / "Probe.csproj").write_text(project_source, encoding="utf-8")
    (output / "Program.cs").write_text(probe_source, encoding="utf-8")
    (output / "TrackedCompletion.cs").write_text("namespace FOnline; internal static class TrackedCompletion { internal static int Count { get; set; } internal static ulong Id { get; set; } internal static bool Success { get; set; } internal static bool Block { get; set; } internal static readonly System.Threading.ManualResetEventSlim Entered = new(); internal static readonly System.Threading.ManualResetEventSlim Release = new(); }", encoding="utf-8")
    result = subprocess.run([dotnet, "build", "Probe.csproj", "--nologo", "-v:minimal", "-p:ImportDirectoryBuildProps=false", "-p:ImportDirectoryBuildTargets=false", "-p:UseSharedCompilation=false"], cwd=output, capture_output=True, text=True, timeout=120)
    (output / "build.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, result.stdout + result.stderr
    return dotnet, output


def disable_core_dump():
    if os.name == "posix":
        import resource
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def run_probe(callback_probe, boundary, kind):
    dotnet, output = callback_probe
    command = [dotnet, str(output / "bin/Debug/net10.0/Probe.dll"), boundary, kind]
    result = subprocess.run(command, cwd=output, capture_output=True, text=True, timeout=15,
                            preexec_fn=disable_core_dump if os.name == "posix" else None)
    (output / (boundary + "-" + kind + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
    return result


@pytest.mark.parametrize("boundary", ["event", "callback"])
def test_context_accounts_for_delayed_void_fault(callback_probe, boundary):
    result = run_probe(callback_probe, boundary, "void")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "RETURNED stage=1 recorded=0" in result.stdout
    assert "TASK_OBSERVED stage=2 recorded=1" in result.stdout
    assert "delayed-async-void-probe" in result.stdout
    assert "UNHANDLED" not in result.stdout


@pytest.mark.parametrize("boundary", ["event", "callback"])
def test_task_delayed_fault_is_recorded_after_dispatch_returns(callback_probe, boundary):
    result = run_probe(callback_probe, boundary, "task")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "RETURNED stage=1 recorded=0" in result.stdout
    assert "TASK_OBSERVED stage=2 recorded=1" in result.stdout
    assert "UNHANDLED" not in result.stdout


def test_task_delegate_covariance_does_not_block_callback(callback_probe):
    result = run_probe(callback_probe, "callback", "covariant-task")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "RETURNED stage=1 recorded=0" in result.stdout
    assert "TASK_OBSERVED stage=2 recorded=1" in result.stdout


def test_generic_task_delegate_preserves_callback_result(callback_probe):
    result = run_probe(callback_probe, "callback", "generic-result")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "GENERIC_RESULT 42" in result.stdout


def test_held_function_runs_as_an_entry_and_keeps_its_result_and_failure(callback_probe):
    result = run_probe(callback_probe, "callback", "held-entry")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "HELD_ENTRY answer=True awaited=42 thrown=ArgumentException:held-entry-probe faulted=ArgumentException:held-task-probe" in result.stdout
    assert "HELD_TASK continued=null deferred=True observed=True stage=2 context=null" in result.stdout


def test_callback_identity_preserves_target_and_covariant_bindings(callback_probe):
    result = run_probe(callback_probe, "callback", "identity")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "IDENTITY stable=True distinct=True covariant=True" in result.stdout


@pytest.mark.parametrize("boundary", ["event", "callback"])
def test_late_result_wait_keeps_owner_and_does_not_drain_other_callbacks(callback_probe, boundary):
    result = run_probe(callback_probe, boundary, "late-result")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "LATE_RESULT correct=True owner=True isolated=True unrelated=1" in result.stdout


def test_nested_awaits_return_to_owner_and_record_one_fault(callback_probe):
    result = run_probe(callback_probe, "callback", "nested")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "NESTED deferred=True stage=3 owner=True" in result.stdout


def test_shutdown_discards_queued_work_and_late_posts(callback_probe):
    result = run_probe(callback_probe, "callback", "shutdown")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "SHUTDOWN stage=0 recorded=0" in result.stdout


def test_yield_completed_before_awaiter_registration_still_returns_to_owner(callback_probe):
    result = run_probe(callback_probe, "callback", "late-yield")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "LATE_YIELD deferred=True owner=True timers=1" in result.stdout


@pytest.mark.parametrize("kind, marker", [
    ("literal-int", "LITERAL_DELAY value=7 place=2 deferred=True completed=True"),
    ("literal-raw", "LITERAL_DELAY value=7 place=0 deferred=True completed=True"),
])
def test_literal_delay_preserves_declared_unit_and_fake_timer_completion(callback_probe, kind, marker):
    result = run_probe(callback_probe, "callback", kind)
    assert result.returncode == 0, result.stdout + result.stderr
    assert marker in result.stdout


@pytest.mark.parametrize("boundary", ["event", "callback", "module"])
def test_synchronous_callback_rejects_yield_before_registering_timer(callback_probe, boundary):
    result = run_probe(callback_probe, boundary, "reject-yield")
    assert result.returncode == 0, result.stdout + result.stderr
    assert "YIELD_REJECTED True timers=0" in result.stdout


@pytest.mark.parametrize("kind", ["static", "instance", "lambda", "task-control"])
def test_initialize_early_rejects_async_void_before_registration(callback_probe, tmp_path, kind):
    dotnet, _ = callback_probe
    source = PROBE_SOURCE
    if kind != "static":
        begin = source.index("    private static async void RunVoid()")
        end = source.index("    private static async Task<int> RunGenericTask()", begin)
        source = source[:begin] + "    private static void RunVoid() { }\n\n" + source[end:]
    if kind == "instance":
        source += "\npublic class InstanceCallback { public async void Handler() { await Task.Yield(); } }\n"
    elif kind == "lambda":
        source += "\npublic class LambdaCallback { public Action Create() => async () => { await Task.Yield(); }; }\n"
    probe = build_probe(dotnet, tmp_path, source)
    reject = kind != "task-control"
    result = run_probe(probe, "callback", "guard-reject" if reject else "guard-allow")
    assert result.returncode == 0, result.stdout + result.stderr
    expected = "GUARD rejected=True registrations=0" if reject else "GUARD rejected=False registrations=2"
    assert expected in result.stdout


@pytest.mark.parametrize("kind, marker", [
    ("nested-result-yield", "NESTED_RESULT_YIELD result=42 timers=0"),
    ("nested-result-external", "NESTED_RESULT_EXTERNAL result=42 owner=True"),
    ("nested-sync-in-async", "NESTED_SYNC_IN_ASYNC returned=True owner=True"),
    ("detached-child", "DETACHED_CHILD result=42 deferred=True owner=True timers=1"),
    ("sync-shutdown", "SYNC_SHUTDOWN rejected=True stage=1"),
])
def test_nested_invocation_preserves_synchronous_owner(callback_probe, kind, marker):
    result = run_probe(callback_probe, "callback", kind)
    assert result.returncode == 0, result.stdout + result.stderr
    assert marker in result.stdout


@pytest.mark.parametrize("kind", ["tracked-sync", "tracked-success", "tracked-async", "tracked-fault", "tracked-cancel", "tracked-sync-fault", "tracked-sync-cancel", "tracked-sync-throw", "tracked-shutdown", "tracked-detached-success", "tracked-detached-cancel", "tracked-detached-fault", "tracked-detached-shutdown", "tracked-detached-quiescence"])
def test_tracked_callback_completes_once_without_charging_deferred_fault_to_scope(callback_probe, kind):
    result = run_probe(callback_probe, "callback", kind)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "UNHANDLED" not in result.stdout
