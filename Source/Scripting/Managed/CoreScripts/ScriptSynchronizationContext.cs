namespace FOnline;

using System;
using System.Collections.Generic;
using System.Threading;
using System.Threading.Tasks;

internal sealed class ScriptSynchronizationContext : SynchronizationContext, IDisposable
{
    // Core scripts belong to one backend's collectible entry assembly, including this scheduler state
    private static readonly object SchedulerGate = new object();
    private static readonly Queue<ScriptSynchronizationContext> ReadyContexts =
        new Queue<ScriptSynchronizationContext>();
    // Contexts of synchronous entries still running, linked through themselves: an entry adds and removes one every time
    private static ScriptSynchronizationContext? FirstSynchronous;
    private static int SynchronousCount;
    private static volatile bool Closed;

    internal static long PendingWorkCount
    {
        get {
            lock (SchedulerGate)
            {
                return Closed ? 0 : ReadyContexts.Count + SynchronousCount;
            }
        }
    }

    // Created on the first post: most entries finish without an await and never need it
    private Queue<PostedContinuation>? Continuations;

    private readonly SynchronizationContext? Previous;
    private readonly ScriptSynchronizationContext? SynchronousOwner;
    private ScriptSynchronizationContext? PreviousSynchronous;
    private ScriptSynchronizationContext? NextSynchronous;
    private bool Synchronous;

    private ScriptSynchronizationContext(bool synchronous)
    {
        Previous = Current;
        Synchronous = synchronous;

        if (synchronous) {
            lock (SchedulerGate)
            {
                ObjectDisposedException.ThrowIf(Closed, typeof(ScriptSynchronizationContext));
                LinkSynchronous();
            }
        }
        else {
            ObjectDisposedException.ThrowIf(Closed, typeof(ScriptSynchronizationContext));

            // An owner only ever stops being synchronous, and every use of it checks that again under the gate
            if (Previous is ScriptSynchronizationContext parent) {
                SynchronousOwner = parent.GetSynchronousOwner();
            }
        }

        SetSynchronizationContext(this);
    }

    internal static ScriptSynchronizationContext Enter(bool synchronous = false)
    {
        return new ScriptSynchronizationContext(synchronous);
    }

    internal static void VerifyCanYield()
    {
        if (Current is ScriptSynchronizationContext context) {
            lock (SchedulerGate)
            {
                if (context.GetSynchronousOwner() != null) {
                    throw new InvalidOperationException("A synchronous script callback cannot yield an engine timer");
                }
            }
        }
    }

    public override void Post(SendOrPostCallback callback, object? state)
    {
        lock (SchedulerGate)
        {
            if (Closed) {
                return;
            }

            ScriptSynchronizationContext? owner = GetSynchronousOwner();

            if (owner != null) {
                owner.EnqueueContinuation(new PostedContinuation(this, callback, state));
            }
            else {
                EnqueueContinuation(new PostedContinuation(this, callback, state));
                MarkReady(this);
            }

            Monitor.PulseAll(SchedulerGate);
        }
    }

    public override SynchronizationContext CreateCopy()
    {
        return this;
    }

    public override void Send(SendOrPostCallback callback, object? state)
    {
        throw new NotSupportedException("Synchronous cross-thread script dispatch is not supported");
    }

    public void Dispose()
    {
        SetSynchronizationContext(Previous);

        if (Synchronous) {
            lock (SchedulerGate)
            {
                UnlinkSynchronous();
                Synchronous = false;

                if (!Closed) {
                    for (int i = 0; i < ContinuationCount; i++) {
                        MarkReady(this);
                    }
                }
            }
        }
    }

    internal void Wait(Task task)
    {
        if (!task.IsCompleted) {
            _ = task.ContinueWith(
                static
                _ =>
                {
                    lock (SchedulerGate)
                    {
                        Monitor.PulseAll(SchedulerGate);
                    }
                },
                CancellationToken.None,
                TaskContinuationOptions.ExecuteSynchronously,
                TaskScheduler.Default);
        }

        while (!task.IsCompleted) {
            PostedContinuation? continuation;

            lock (SchedulerGate)
            {
                while (!Closed && !task.IsCompleted && ContinuationCount == 0) {
                    Monitor.Wait(SchedulerGate);
                }

                ObjectDisposedException.ThrowIf(Closed, typeof(ScriptSynchronizationContext));

                continuation = ContinuationCount != 0 ? DequeueContinuation() : null;
            }

            if (continuation != null) {
                Native.RunScriptContinuation(continuation.Run);
            }
        }

        task.GetAwaiter().GetResult();
    }

    internal static void Pump()
    {
        int count;

        lock (SchedulerGate)
        {
            count = ReadyContexts.Count;
        }

        // Newly posted work waits for the next engine frame; a yielding loop cannot monopolize this frame
        for (int i = 0; i < count; i++) {
            PostedContinuation continuation;

            lock (SchedulerGate)
            {
                if (Closed || ReadyContexts.Count == 0) {
                    return;
                }

                continuation = ReadyContexts.Dequeue().DequeueContinuation();
            }

            Native.RunScriptContinuation(continuation.Run);
        }
    }

    internal static void Shutdown()
    {
        lock (SchedulerGate)
        {
            Closed = true;

            foreach (ScriptSynchronizationContext context in ReadyContexts) {
                context.Continuations?.Clear();
            }

            ReadyContexts.Clear();

            for (ScriptSynchronizationContext? context = FirstSynchronous; context != null;
                 context = context.NextSynchronous) {
                context.Continuations?.Clear();
            }

            Monitor.PulseAll(SchedulerGate);
        }
    }

    // Callers hold SchedulerGate
    private void LinkSynchronous()
    {
        NextSynchronous = FirstSynchronous;

        if (FirstSynchronous != null) {
            FirstSynchronous.PreviousSynchronous = this;
        }

        FirstSynchronous = this;
        SynchronousCount++;
    }

    // Callers hold SchedulerGate
    private void UnlinkSynchronous()
    {
        if (PreviousSynchronous != null) {
            PreviousSynchronous.NextSynchronous = NextSynchronous;
        }
        else {
            FirstSynchronous = NextSynchronous;
        }

        if (NextSynchronous != null) {
            NextSynchronous.PreviousSynchronous = PreviousSynchronous;
        }

        PreviousSynchronous = null;
        NextSynchronous = null;
        SynchronousCount--;
    }

    // Callers hold SchedulerGate
    private int ContinuationCount => Continuations?.Count ?? 0;

    // The engine pumps only after a signal, so a frame with nothing ready never enters managed code. Callers hold
    // SchedulerGate
    private static void MarkReady(ScriptSynchronizationContext context)
    {
        ReadyContexts.Enqueue(context);
        Native.SignalContinuationsReady();
    }

    private void EnqueueContinuation(PostedContinuation continuation)
    {
        Continuations ??= new Queue<PostedContinuation>();
        Continuations.Enqueue(continuation);
    }

    private PostedContinuation DequeueContinuation()
    {
        Invariant.Verify(Continuations != null, "A context with a ready continuation must hold its queue");
        return Continuations.Dequeue();
    }

    private ScriptSynchronizationContext? GetSynchronousOwner()
    {
        if (Synchronous) {
            return this;
        }

        return SynchronousOwner != null && SynchronousOwner.Synchronous ? SynchronousOwner : null;
    }

    // A posted callback kept with the context it was posted to. The pump runs it through a delegate bound to this
    // object, so engine diagnostics can name the script code it resumes (ScriptEntryNames)
    internal sealed class PostedContinuation
    {
        internal PostedContinuation(ScriptSynchronizationContext context, SendOrPostCallback callback, object? state)
        {
            Context = context;
            Callback = callback;
            State = state;
        }

        internal ScriptSynchronizationContext Context { get; }

        internal SendOrPostCallback Callback { get; }

        internal object? State { get; }

        internal void Run()
        {
            Context.Run(Callback, State);
        }
    }

    private void Run(SendOrPostCallback callback, object? state)
    {
        lock (SchedulerGate)
        {
            if (Closed) {
                return;
            }
        }

        SynchronizationContext? previous = Current;
        SetSynchronizationContext(this);

        try {
            callback(state);
        }
        catch (Exception ex) {
            ScriptExceptions.Record(ex, true);
        }
        finally {
            SetSynchronizationContext(previous);
        }
    }
}
