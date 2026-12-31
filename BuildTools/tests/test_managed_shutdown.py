"""Exercise the production static cleanup and wrapper tracker in isolated managed processes."""

from pathlib import Path
import os
import shutil
import subprocess

import pytest


CORE = Path(__file__).resolve().parents[2] / "Source/Scripting/Managed/CoreScripts"
PROJECT = """<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework><OutputType>Exe</OutputType>
    <Nullable>enable</Nullable><ImplicitUsings>disable</ImplicitUsings>
    <TreatWarningsAsErrors>true</TreatWarningsAsErrors>
    <Features>experimental-data-section-string-literals=20</Features>
  </PropertyGroup>
</Project>
"""
PROBE = r"""
namespace FOnline;

using System;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;

internal sealed class CallableByEngineAttribute : Attribute { }

internal class Entity
{
    private readonly long TrackerId;
    internal Entity() { TrackerId = EntityWrapperTracker.Register(this, new IntPtr(1)); }
    ~Entity()
    {
        EntityWrapperTracker.Unregister(new IntPtr(1), TrackerId);
    }
}

internal static class Native
{
    internal static bool CollectDuringDescription;
    internal static int References;
    internal static bool Released => Volatile.Read(ref References) == 0;
    internal static ManualResetEventSlim? ReleaseEntered;
    internal static ManualResetEventSlim? ReleaseGate;
    internal static void AcquireEntityReference(IntPtr entity) => Interlocked.Increment(ref References);

    internal static void ReleaseEntityReference(IntPtr entity)
    {
        ReleaseEntered?.Set();
        ReleaseGate?.Wait();
        Interlocked.Decrement(ref References);
    }

    internal static string GetEntityName(IntPtr entity)
    {
        if (CollectDuringDescription) {
            Fixtures.State.Held = null;
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }

        return "Probe";
    }

    internal static int GetEntityId(IntPtr entity)
    {
        if (Released) {
            throw new InvalidOperationException("Report dereferenced an entity after its final release");
        }

        return 1;
    }
}

// The probe does not load the native interop, so the client's wrapper slots are reduced to the root they form
internal static class WrapperCaches
{
    internal static readonly Entity?[] Slots = new Entity?[1];
    internal static void Clear() { Array.Clear(Slots); }
}

internal static class Program
{
    private static readonly ManualResetEventSlim FinalizerStarted = new();
    private static readonly ManualResetEventSlim ReleaseFinalizer = new();

    private sealed class BlockingFinalizer
    {
        ~BlockingFinalizer()
        {
            FinalizerStarted.Set();
            ReleaseFinalizer.Wait();
        }
    }

    private static object? Invoke(Type type, string name, params object[] args)
    {
        return (type.GetMethod(name, BindingFlags.Static | BindingFlags.NonPublic)
            ?? throw new InvalidOperationException("Missing method " + name)).Invoke(null, args);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void Seed() { Fixtures.State.Held = new Entity(); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void SeedUnrooted() { _ = new Entity(); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void SeedCached() { WrapperCaches.Slots[0] = new Entity(); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void SeedBlocker() { _ = new BlockingFinalizer(); }

    private static int Main(string[] args)
    {
        if (args[0] == "blocked") {
            SeedBlocker();
            GC.Collect();

            if (!FinalizerStarted.Wait(5000)) {
                throw new InvalidOperationException("Finalizer did not start");
            }

            try {
                Invoke(typeof(EntityWrapperTracker), "CollectAndWaitForFinalizers", 8);
                throw new InvalidOperationException("Blocked finalizer wait was reported as success");
            }
            catch (TargetInvocationException ex) when (ex.InnerException is TimeoutException) {
                Console.WriteLine("Finalizer timeout reported");
            }
            finally {
                ReleaseFinalizer.Set();
            }

            GC.WaitForPendingFinalizers();
            return 0;
        }

        if (args[0] == "literals") {
            // The probe's own messages are long enough for the data section, so the compiler made storage types
            Assembly assembly = typeof(Program).Assembly;
            Type[] literals = Array.FindAll(assembly.GetTypes(), type => type.Name.StartsWith("<S>", StringComparison.Ordinal));
            Type[] scripts = ScriptTypes.GetAll(assembly);

            if (literals.Length == 0 || Array.Exists(literals, type => Array.IndexOf(scripts, type) >= 0) ||
                Array.IndexOf(scripts, typeof(BlockingFinalizer)) < 0) {
                throw new InvalidOperationException("Script types do not leave out exactly the literal storage");
            }
        }

        if (args[0] == "deep" || args[0] == "literals" || args[0] == "report-lifetime") {
            Invoke(typeof(EntityWrapperTracker), "EnableDeepWrapperTracking");
        }

        Seed();

        if (args[0] == "cached") {
            SeedCached();
        }

        if (args[0] == "stopped-release") {
            // A release already in flight holds the stop until it returns
            Native.ReleaseEntered = new ManualResetEventSlim();
            Native.ReleaseGate = new ManualResetEventSlim();
            Fixtures.State.Held = null;
            GC.Collect();

            if (!Native.ReleaseEntered.Wait(5000)) {
                throw new InvalidOperationException("Finalizer release did not start");
            }

            Task stop = Task.Run(() => Invoke(typeof(EntityWrapperTracker), "StopFinalizerReleases"));

            if (stop.Wait(200)) {
                throw new InvalidOperationException("Stop returned while a finalizer release was still in flight");
            }

            Native.ReleaseGate.Set();
            stop.Wait();
            GC.WaitForPendingFinalizers();

            if (!Native.Released) {
                throw new InvalidOperationException("The in-flight release did not complete");
            }

            // After the stop a finish callback still builds wrappers, and their finalizers keep the references
            Native.ReleaseEntered = null;
            Native.ReleaseGate = null;
            SeedUnrooted();
            int stoppedLive = (int)(Invoke(typeof(EntityWrapperTracker), "CollectAndWaitForFinalizers", 8)
                ?? throw new InvalidOperationException("Missing wrapper count"));

            if (stoppedLive != 0 || Volatile.Read(ref Native.References) != 1) {
                throw new InvalidOperationException("A stopped finalizer gave its reference back: " + Native.References);
            }

            return 0;
        }

        if (args[0] == "rooted") {
            // A wrapper a root keeps holds the count above zero: one pass frees the rest, the next has nothing left
            SeedUnrooted();
            int collections = GC.CollectionCount(GC.MaxGeneration);
            int rootedLive = (int)(Invoke(typeof(EntityWrapperTracker), "CollectAndWaitForFinalizers", 8)
                ?? throw new InvalidOperationException("Missing wrapper count"));
            int passes = GC.CollectionCount(GC.MaxGeneration) - collections;

            if (rootedLive != 1 || passes != 2) {
                throw new InvalidOperationException("A rooted wrapper kept the collection going: " + rootedLive +
                                                    " live after " + passes + " collections");
            }

            return 0;
        }

        if (args[0] == "count-only") {
            int collections = GC.CollectionCount(GC.MaxGeneration);
            int before = (int)(Invoke(typeof(EntityWrapperTracker), "CollectAndWaitForFinalizers", 0)
                ?? throw new InvalidOperationException("Missing wrapper count"));

            if (before != 1 || Native.Released || GC.CollectionCount(GC.MaxGeneration) != collections) {
                throw new InvalidOperationException("Zero-pass lookup collected or lost a live wrapper");
            }
        }

        if (args[0] == "report-lifetime") {
            SeedUnrooted();
            Native.CollectDuringDescription = true;
            Console.WriteLine(Invoke(typeof(EntityWrapperTracker), "DumpOutstandingWrappers"));
        }

        string report = (string)(Invoke(typeof(ScriptStaticCleanup), "ClearScriptStatics")
            ?? throw new InvalidOperationException("Missing cleanup report"));
        Console.WriteLine(report);
        Fixtures.State.Check(args[0]);
        int live = (int)(Invoke(typeof(EntityWrapperTracker), "CollectAndWaitForFinalizers", 8)
            ?? throw new InvalidOperationException("Missing wrapper count"));

        if (live != 0) {
            throw new InvalidOperationException("Wrapper is still rooted after cleanup: " + live);
        }

        return 0;
    }
}
"""
FIXTURES = r"""
namespace Fixtures;

using System;
using System.Collections.Generic;
using FOnline;

internal static class State
{
    internal static Entity? Held;
    private static readonly object?[] Array = { new object() };
    private static readonly object?[,] Matrix = { { new object() } };
    private static readonly Queue<object> Queue = new(new[] { new object() });
    private static readonly Stack<object> Stack = new(new[] { new object() });
    private static readonly List<object> List = new() { new object() };
    private static readonly HashSet<object> Set = new() { new object() };
    private static readonly Dictionary<int, object> Dictionary = new() { { 1, new object() } };
    private static readonly Trap Unrelated = new();

    private sealed class Trap
    {
        internal bool Called;
        public void Clear() { Called = true; }
    }

    internal static void Check(string kind)
    {
        if (Held != null || List.Count != 0 || Set.Count != 0 || Dictionary.Count != 0 || Unrelated.Called) {
            throw new InvalidOperationException("Ordinary static cleanup failed or invoked an unrelated Clear");
        }

        if (kind == "array" && (Array[0] != null || Matrix[0, 0] != null)) {
            throw new InvalidOperationException("Readonly arrays still hold references");
        }

        if (kind == "queue" && (Queue.Count != 0 || Stack.Count != 0)) {
            throw new InvalidOperationException("Readonly queue/stack still hold references");
        }
    }
}
"""


@pytest.fixture(scope="module")
def shutdown_probe(tmp_path_factory):
    dotnet = shutil.which("dotnet")
    if dotnet is None:
        pytest.skip("dotnet SDK is required for managed shutdown tests")
    output = tmp_path_factory.mktemp("managed-shutdown")
    for name in ("ScriptStaticCleanup.cs", "ScriptTypes.cs", "EntityWrapperTracker.cs"):
        shutil.copyfile(CORE / name, output / name)
    (output / "Probe.csproj").write_text(PROJECT, encoding="utf-8")
    (output / "Program.cs").write_text(PROBE, encoding="utf-8")
    (output / "Fixtures.cs").write_text(FIXTURES, encoding="utf-8")
    result = subprocess.run([dotnet, "build", "Probe.csproj", "-c", "Release", "--nologo", "-v:q"],
                            cwd=output, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    return dotnet, output / "bin/Release/net10.0/Probe.dll"


@pytest.mark.parametrize("kind", ["ordinary", "deep", "array", "queue", "blocked", "report-lifetime", "count-only",
                                 "stopped-release", "rooted", "cached", "literals"])
def test_managed_shutdown(shutdown_probe, kind):
    dotnet, assembly = shutdown_probe
    # Tier-zero JIT keeps dead locals alive and hides an absent KeepAlive during the diagnostic lookup
    env = {**os.environ, "DOTNET_TieredCompilation": "0"}
    result = subprocess.run([dotnet, str(assembly), kind], env=env, capture_output=True, text=True, timeout=12)
    assert result.returncode == 0, result.stdout + result.stderr
    # Deep tracking names every root out of reach, and literal storage must not be among them
    assert "<PrivateImplementationDetails>" not in result.stdout
