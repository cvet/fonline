namespace FOnline;

using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

// Counts wrappers and, on request, names them. The backend counts each wrapper's native reference and returns any
// left at shutdown; deep tracking holds only weak wrapper references so it does not change their lifetime
internal static class EntityWrapperTracker
{
    private static readonly ConcurrentDictionary<long, TrackedWrapper> Tracked =
        new ConcurrentDictionary<long, TrackedWrapper>();
    private static long LiveWrappers;
    private static long LastTrackerId;
    private static bool DeepTrackingEnabled;

    // A finalizer release announces itself before it reads the stop flag, so a stop that sees no release in flight
    // has no release left that could still reach the backend
    private static int FinalizerReleasesStopped;
    private static int ReleasesInFlight;

    private sealed class TrackedWrapper
    {
        internal TrackedWrapper(Entity wrapper, IntPtr entityPtr)
        {
            Wrapper = new WeakReference<Entity>(wrapper);
            EntityPtr = entityPtr;
        }

        internal WeakReference<Entity> Wrapper { get; }
        internal IntPtr EntityPtr { get; }
    }

    // Whether this run can name what it counts: the static cleanup says more when it can
    internal static bool IsDeepTracking => DeepTrackingEnabled;

    // Switched on by the engine, which reads ManagedScript.DeepTrackEntityWrappers once while it loads the assemblies
    [CallableByEngine]
    internal static void EnableDeepWrapperTracking()
    {
        DeepTrackingEnabled = true;
    }

    // Acquire the native reference before publishing the wrapper; roll back optional diagnostics on failure
    internal static long Register(Entity wrapper, IntPtr entityPtr)
    {
        if (entityPtr == IntPtr.Zero) {
            throw new ArgumentException("Entity reference pointer must not be null", nameof(entityPtr));
        }

        long trackerId = 0;

        Native.AcquireEntityReference(entityPtr);
        try {
            if (DeepTrackingEnabled) {
                trackerId = Interlocked.Increment(ref LastTrackerId);
                Tracked[trackerId] = new TrackedWrapper(wrapper, entityPtr);
            }
        }
        catch {
            ReleaseReference(entityPtr);
            throw;
        }

        Interlocked.Increment(ref LiveWrappers);
        return trackerId;
    }

    internal static void Unregister(IntPtr entityPtr, long trackerId)
    {
        ReleaseReference(entityPtr);
        Interlocked.Decrement(ref LiveWrappers);

        if (trackerId != 0) {
            Tracked.TryRemove(trackerId, out TrackedWrapper? _);
        }
    }

    // Finish callbacks may still build wrappers after this; the backend returns their references once unbound
    [CallableByEngine]
    internal static void StopFinalizerReleases()
    {
        Interlocked.Exchange(ref FinalizerReleasesStopped, 1);
        SpinWait wait = new SpinWait();

        while (Volatile.Read(ref ReleasesInFlight) != 0) {
            wait.SpinOnce();
        }
    }

    // Collecting from managed code rather than through the embedding API: GC.WaitForPendingFinalizers is the
    // supported way to wait for the finalizer thread, and it is the runtime's own business how that is done.
    // Passes alternate because a finalized wrapper can drop the last reference to another one. What a pass
    // leaves behind is held by a root or waits for the collector, so a pass that finalizes nothing ends the
    // loop. No pass starts once the budget is spent, and a wait is never cut short by its own collection
    [CallableByEngine]
    internal static int CollectAndWaitForFinalizers(int passLimit)
    {
        const int waitBudgetMilliseconds = 5000;
        long deadline = Environment.TickCount64 + waitBudgetMilliseconds;

#if !SERVER
        WrapperCaches.Clear();
#endif

        for (int pass = 0; pass < passLimit; pass++) {
            long liveBefore = Interlocked.Read(ref LiveWrappers);

            GC.Collect();

            // Browser finalizers are main-thread jobs; native teardown pumps them between managed collection calls
            if (OperatingSystem.IsBrowser()) {
                GC.WaitForPendingFinalizers();
                break;
            }

            // The runtime wait has no timeout; keep it off the engine teardown thread
            if (!Task.Run(GC.WaitForPendingFinalizers).Wait(waitBudgetMilliseconds)) {
                throw new TimeoutException("Managed finalizer queue did not drain within the shutdown budget");
            }

            long liveAfter = Interlocked.Read(ref LiveWrappers);

            // A pass that finalized nothing leaves only what a root holds or the collector has not reached yet
            if (liveAfter == 0 || liveAfter == liveBefore) {
                break;
            }
            if (Environment.TickCount64 >= deadline) {
                break;
            }
        }

        return LiveWrapperCount();
    }

    // The count is the always-on half and comes first; below it, deep tracking separates the two states that
    // matter, because they need opposite answers: a reachable wrapper is held by something (a static, a closure,
    // a captured async state machine) and will never finalize itself, while an unreachable one is simply waiting
    // for the collector and needs no action but patience
    [CallableByEngine]
    internal static string DumpOutstandingWrappers()
    {
        int live = LiveWrapperCount();

        // With the counter alone, silence is the normal answer and the engine keeps its shutdown log clean; a
        // non-zero count is the whole reason for counting, and it names the setting that turns the hunt on
        if (!DeepTrackingEnabled) {
            return live == 0 ? string.Empty
                             : "outstanding entity wrappers: " + live +
                                   " (set ManagedScript.DeepTrackEntityWrappers to name them)";
        }

        StringBuilder report = new StringBuilder();
        report.Append("outstanding entity wrappers: ").Append(live);
        report.Append(", registered over the run: ").Append(Interlocked.Read(ref LastTrackerId));

        if (Tracked.IsEmpty) {
            return report.ToString();
        }

        Dictionary<string, int> reachable = new Dictionary<string, int>();
        int pending = 0;

        foreach (KeyValuePair<long, TrackedWrapper> entry in Tracked) {
            if (!entry.Value.Wrapper.TryGetTarget(out Entity? wrapper)) {
                pending++;
                continue;
            }

            string description = wrapper.GetType().Name + " (" + Describe(entry.Value.EntityPtr) + ")";
            GC.KeepAlive(wrapper);
            reachable.TryGetValue(description, out int count);
            reachable[description] = count + 1;
        }

        if (pending != 0) {
            report.Append(", waiting for the collector: ").Append(pending);
        }

        foreach (KeyValuePair<string, int> held in reachable) {
            report.Append("\n- still reachable: ").Append(held.Key);

            if (held.Value > 1) {
                report.Append(" x").Append(held.Value);
            }
        }

        return report.ToString();
    }

    // Once stopped, a finalized wrapper keeps its reference, which the backend returns with the rest at shutdown
    private static void ReleaseReference(IntPtr entityPtr)
    {
        Interlocked.Increment(ref ReleasesInFlight);
        try {
            if (Volatile.Read(ref FinalizerReleasesStopped) == 0) {
                Native.ReleaseEntityReference(entityPtr);
            }
        }
        finally {
            Interlocked.Decrement(ref ReleasesInFlight);
        }
    }

    // The live wrapper being described holds a native reference, so the entity can name itself
    private static string Describe(IntPtr entityPtr)
    {
        return Native.GetEntityName(entityPtr) + " id=" + Native.GetEntityId(entityPtr);
    }

    // A count too large for the engine's int32 is not a count any more, it is a defect measuring itself, so the
    // report saturates instead of wrapping into a negative number
    private static int LiveWrapperCount()
    {
        long live = Interlocked.Read(ref LiveWrappers);
        return live > int.MaxValue ? int.MaxValue : (int)live;
    }
}
