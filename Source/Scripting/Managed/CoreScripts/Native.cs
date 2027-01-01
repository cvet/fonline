namespace FOnline;

using System;
using System.Collections;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;

// Invoked by the engine when a virtual property with a managed setter is written; the setter may
// mutate value, and the engine stores the result. Registered via Game.AddPropertySetter
public delegate void PropertySetter<TEntity, TValue>(TEntity entity, ref TValue value);
public delegate void PropertySetterWithProperty<TEntity, TProperty, TValue>(TEntity entity, TProperty property,
                                                                            ref TValue value);

// An engine failure an internal call handed to script as a message; the engine keeps the native exception behind it
internal sealed class NativeCallException : InvalidOperationException
{
    public NativeCallException(string message) : base(message)
    {
    }
}

[System.Runtime.CompilerServices.InlineArray(256)]
internal struct ScalarCallFrame
{
    private byte Element0;
}

// Strings of an indexed engine call: tracked references, which the packed frame beside them cannot carry
[StructLayout(LayoutKind.Sequential)]
internal struct NativeCallTexts
{
    public string? Arg0;
    public string? Arg1;
    public string Result;
}

[System.Runtime.CompilerServices.InlineArray(256)]
internal struct InnerEntityFillFrame
{
    private IntPtr Element0;
}

// A generated wrapper class registers its factory at InitializeEarly, so wrapping a native pointer is one delegate
// call instead of a reflection-driven Activator.CreateInstance. A class no generator registered keeps the reflection
// path. The slot holds a delegate to a static lambda and never an entity, so backend teardown has nothing to clear
internal static class WrapperFactory<T>
    where T : class
{
    internal static Func<IntPtr, T>? Create;
}

#if !SERVER
// Wrappers of the entities a frame keeps coming back to. A client script reads the same few entities hundreds of times a
// frame, and every fresh wrapper costs two native calls, a registration and a finalizer. A slot holds its wrapper
// strongly, so the native reference behind it keeps the pointer from being reused while the slot names it; the next
// entity that hashes there replaces it. The server keeps a wrapper per access: its workers would share the slots
internal static class WrapperCache<T>
    where T : Entity
{
    internal static readonly T?[] Slots = WrapperCaches.Register(new T?[WrapperCaches.SlotCount]);
}

internal static class WrapperCaches
{
    // A power of two: the slot index is masked out of the pointer
    internal const int SlotCount = 256;
    private static readonly List<Array> AllSlots = new List<Array>();

    internal static T?[] Register<T>(T?[] slots)
        where T : Entity
    {
        lock (AllSlots)
        {
            AllSlots.Add(slots);
        }

        return slots;
    }

    // Entities are heap objects, so the low bits of a pointer carry no information
    internal static int SlotOf(IntPtr entityPtr)
    {
        return unchecked((int)(entityPtr >> 4) ^ (int)(entityPtr >> 12)) & (SlotCount - 1);
    }

    // The slots are roots, so the wrappers they hold are released before teardown counts what is still alive
    internal static void Clear()
    {
        lock (AllSlots)
        {
            foreach (Array slots in AllSlots) {
                Array.Clear(slots);
            }
        }
    }
}
#endif

internal static partial class Native
{
    static partial void ClearPropertyMigrators();

    // Every backend loads its own copy of the core scripts, so this names the engine behind this assembly on any
    // thread; internal calls that reach an engine pass it, and zero means the engine is gone
    private static volatile IntPtr BoundBackend;

    // A finalizer may run after the engine is destroyed, and whatever outlives its engine must not reach it
    internal static bool IsBackendAlive => BoundBackend != IntPtr.Zero;

    // Called by the engine before any other code of this assembly runs, so type initializers already see it
    [CallableByEngine]
    internal static void BindBackend(IntPtr backend)
    {
        Invariant.Verify(backend != IntPtr.Zero, "Managed backend binding requires an engine");
        Invariant.Verify(BoundBackend == IntPtr.Zero, "Managed entry assembly is bound to one backend only");
        BoundBackend = backend;
    }

    [CallableByEngine]
    internal static void UnbindBackend()
    {
        ClearPropertyMigrators();
        BoundBackend = IntPtr.Zero;
    }

    // An orderly teardown clears the script statics and collects while the backend is still bound, so a finalizer
    // running in that window cannot tell a dropped resource from one its owner held until the engine stopped
    private static volatile bool BackendTearingDown;
    private static readonly object CallCompletionGate = new object();
    private static readonly object ContinuationSignalGate = new object();
    private static bool ContinuationSignalsClosed;

    internal static bool IsBackendTearingDown => BackendTearingDown;

    // Called by the engine as the first step of backend teardown, before the statics are cleared
    [CallableByEngine]
    internal static void BeginBackendTeardown()
    {
        // Detached completion holds this gate through its native call; teardown waits before closing entry
        lock (CallCompletionGate)
        {
            BackendTearingDown = true;
        }

        // A signal that already read the backend must return before native teardown can destroy it
        lock (ContinuationSignalGate)
        {
            ContinuationSignalsClosed = true;
        }
    }

    // A frame carries a native pointer as a zero-extended 64-bit value on every pointer width. A 32-bit process
    // may use addresses above 2 GB, which a checked conversion to the signed IntPtr rejects, so both directions
    // go through the unsigned pointer
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static IntPtr ReadHandleSlot(ref byte slot)
    {
        return unchecked((nint)(nuint)Unsafe.ReadUnaligned<ulong>(ref slot));
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static long MakeHandleSlot(IntPtr handle)
    {
        return unchecked((long)(ulong)(nuint)handle);
    }

    // The generated non-nullable members prove the pointer before they wrap it -- a property that reads a
    // component the entity has, an element of a list built from live pointers. A null here would mean the
    // native side broke that contract, so it is an invariant failure rather than a value to hand back
    internal static T WrapEntityNotNull<T>(IntPtr entityPtr)
        where T : Entity
    {
        T? entity = WrapEntity<T>(entityPtr);
        Invariant.Verify(entity != null, "Entity pointer must not be null");
        return entity;
    }

    // A mutable argument is read back out of the array the native call just wrote into, so the slot holds the
    // value the callee produced; an empty one would mean the call did not run to the end
    internal static T UnboxArg<T>(object? value)
    {
        Invariant.Verify(value != null, "Mutable argument must be written by the call");
        return (T)value;
    }

    // Wrapper constructions, counted only while the interop probe measures; a measurement sees every thread of the
    // backend, so it is taken on a quiet scene
    private static bool CountWrappers;
    private static long WrappersCreated;

    // Switches wrapper counting on or off and returns the constructions counted so far
    internal static long ReadWrapperCount(bool enable)
    {
        CountWrappers = enable;
        return Interlocked.Read(ref WrappersCreated);
    }

    internal static T? WrapEntity<T>(IntPtr entityPtr)
        where T : Entity
    {
        if (entityPtr == IntPtr.Zero) {
            return null;
        }

#if SERVER
        return CreateEntityWrapper<T>(entityPtr);
#else
        T?[] slots = WrapperCache<T>.Slots;
        int slot = WrapperCaches.SlotOf(entityPtr);
        T? cached = slots[slot];

        if (cached != null && cached.IsWrapperOf(entityPtr)) {
            return cached;
        }

        T created = CreateEntityWrapper<T>(entityPtr);
        slots[slot] = created;
        return created;
#endif
    }

    private static T CreateEntityWrapper<T>(IntPtr entityPtr)
        where T : Entity
    {
        if (CountWrappers) {
            Interlocked.Increment(ref WrappersCreated);
        }

        Func<IntPtr, T>? create = WrapperFactory<T>.Create;

        if (create != null) {
            return create(entityPtr);
        }

        return (T)Activator.CreateInstance(typeof(T),
                                           BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic,
                                           null,
                                           new object[] {
                                               entityPtr,
                                           },
                                           null)!;
    }

    internal static T? WrapRef<T>(IntPtr refPtr)
        where T : class
    {
        if (refPtr == IntPtr.Zero) {
            return null;
        }

        if (CountWrappers) {
            Interlocked.Increment(ref WrappersCreated);
        }

        Func<IntPtr, T>? create = WrapperFactory<T>.Create;

        if (create != null) {
            return create(refPtr);
        }

        return (T)Activator.CreateInstance(typeof(T),
                                           BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic,
                                           null,
                                           new object[] {
                                               refPtr,
                                           },
                                           null)!;
    }

    // A callback frame carries a ref-type handle the native side proved before dispatching, so a null here is the
    // bridge breaking its contract, like a null entity pointer in WrapEntityNotNull
    internal static T WrapRefNotNull<T>(IntPtr refPtr)
        where T : class
    {
        T? value = WrapRef<T>(refPtr);
        Invariant.Verify(value != null, "Ref pointer must not be null");
        return value;
    }

    internal static void RegisterWrapperFactory<T>(Func<IntPtr, T> create)
        where T : class
    {
        WrapperFactory<T>.Create = create;
    }

    internal static bool HasWrapperFactory<T>()
        where T : class
    {
        return WrapperFactory<T>.Create != null;
    }

    // A Task-returning callback is registered as a native void: it continues asynchronously instead of blocking the
    // script pump, and a deferred fault stays accounted the way InvokeCallback accounts it
    internal static void CompleteCallbackTask(Task task)
    {
        if (task.IsCompleted) {
            task.GetAwaiter().GetResult();
        }
        else {
            ScriptExceptions.ObserveTask(task);
        }
    }

    internal static EventResult InvokeEvent(Delegate handler, bool hasExplicitResult, object?[] args)
    {
        bool faulted = false;
        return InvokeEvent(handler, hasExplicitResult, args, ref faulted);
    }

    // A handler edits a list argument in place, so after a fault the caller needs to know not to take it back
    [CallableByEngine]
    internal static EventResult InvokeEvent(Delegate handler, bool hasExplicitResult, object?[] args, ref bool faulted)
    {
        using ScriptSynchronizationContext context = ScriptSynchronizationContext.Enter(hasExplicitResult);

        try {
            object? result = handler.DynamicInvoke(args);
            Task? task = result as Task;

            if (task != null) {
                if (hasExplicitResult) {
                    // Native event dispatch cannot advance the subscriber chain until it knows whether to stop
                    context.Wait(task);
                    object? taskResult = task.GetType().GetProperty("Result")?.GetValue(task);

                    if (taskResult is EventResult eventResult) {
                        return eventResult;
                    }

                    throw new InvalidOperationException("Async result event handlers must return Task<EventResult>");
                }

                if (task.IsCompleted) {
                    task.GetAwaiter().GetResult();
                }
                else {
                    ScriptExceptions.ObserveTask(task);
                }

                return EventResult.ContinueChain;
            }

            if (hasExplicitResult) {
                return (EventResult)result!;
            }

            return EventResult.ContinueChain;
        }
        catch (Exception ex) {
            // The fault is reported here once; only a handler that decides the chain may stop it
            ScriptExceptions.Record(ex, true);
            faulted = true;
            return hasExplicitResult ? EventResult.StopChain : EventResult.ContinueChain;
        }
    }

    [CallableByEngine]
    internal static object? InvokeCallback(Delegate handler, object?[] args, bool ignoreCancellation = false)
    {
        MethodInfo delegateInvoke = handler.GetType().GetMethod("Invoke") ??
                                    throw new InvalidOperationException("Delegate type is missing its Invoke method");
        Type declaredReturnType = delegateInvoke.ReturnType;
        bool hasResult =
            declaredReturnType.IsGenericType && declaredReturnType.GetGenericTypeDefinition() == typeof(Task<>);
        using ScriptSynchronizationContext context = ScriptSynchronizationContext.Enter(hasResult);

        try {
            // A by-ref parameter is written by the callee into the very array the caller handed over and reads back
            object? result = handler.DynamicInvoke(args);
            Task? task = result as Task;

            if (task == null) {
                return result;
            }

            if (hasResult) {
                context.Wait(task);
                return declaredReturnType.GetProperty("Result")!.GetValue(result);
            }

            // Task-returning script functions are registered as native void callbacks. Waiting here would
            // block the script pump that must fire ScriptTask.Delay's completion event, so let the callback
            // continue asynchronously and retain deferred exception accounting
            if (task.IsCompleted) {
                if (!ignoreCancellation || !task.IsCanceled) {
                    task.GetAwaiter().GetResult();
                }
            }
            else {
                ScriptExceptions.ObserveTask(task);
            }

            return null;
        }
        catch (Exception ex) {
            ScriptExceptions.Record(ex, false);
            throw;
        }
    }

    [CallableByEngine]
    internal static int InvokeTrackedCallback(Delegate handler, object?[] args, ulong id, bool anyThread,
                                              bool ignoreCancellation)
    {
        using ScriptSynchronizationContext context = ScriptSynchronizationContext.Enter();

        try {
            object? result = handler.DynamicInvoke(args);
            Invariant.Verify(result is Task, "Tracked callback must return a Task");
            Task task = (Task)result;

            if (task.IsCompleted) {
                if (ignoreCancellation && task.IsCanceled) {
                    return 2;
                }

                task.GetAwaiter().GetResult();
                return 0;
            }

            ScriptExceptions.ObserveTask(task, true);
            ScriptExceptions.ObserveTask(CompleteTrackedCallbackTask(task, id, anyThread), true);
            return 1;
        }
        catch (Exception ex) {
            ScriptExceptions.Record(ex, false);
            throw;
        }
    }

    private static async Task CompleteTrackedCallbackTask(Task task, ulong id, bool anyThread)
    {
        bool success = true;

        try {
            if (anyThread) {
                // Runtime accounting touches only the detached completion under CallCompletionGate
#pragma warning disable RS0030
                await task.ConfigureAwait(false);
#pragma warning restore RS0030
            }
            else {
                await task;
            }
        }
        catch (Exception) {
            // ObserveTask owns deferred fault reporting; the timer applies its explicit Stop/Repeat policy
            success = false;
        }

        if (anyThread) {
            lock (CallCompletionGate)
            {
                if (BackendTearingDown || BoundBackend == IntPtr.Zero) {
                    return;
                }

                ThrowNativeError(CompleteScriptCallInternal(BoundBackend, id, success));
            }
        }
        else {
            ThrowNativeError(CompleteScriptCallInternal(BoundBackend, id, success));
        }
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? CompleteScriptCallInternal(IntPtr backend, ulong id, bool success);

    [CallableByEngine]
    internal static void PumpContinuations()
    {
        ScriptSynchronizationContext.Pump();
    }

    [CallableByEngine]
    internal static long GetSnapshotWorkCount()
    {
        return ScriptExceptions.PendingTaskCount + ScriptSynchronizationContext.PendingWorkCount;
    }

    [CallableByEngine]
    internal static void ShutdownContinuations()
    {
        ScriptSynchronizationContext.Shutdown();
    }

    internal static void RunScriptContinuation(Action continuation)
    {
        ThrowNativeError(RunScriptContinuationInternal(BoundBackend, continuation));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? RunScriptContinuationInternal(IntPtr backend, Action continuation);

    // A continuation posted after the engine is gone has no pump left to wake
    internal static void SignalContinuationsReady()
    {
        lock (ContinuationSignalGate)
        {
            IntPtr backend = BoundBackend;

            if (!ContinuationSignalsClosed && backend != IntPtr.Zero) {
                SignalContinuationsReadyInternal(backend);
            }
        }
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern void SignalContinuationsReadyInternal(IntPtr backend);

    internal static Assembly LoadDynamicAssembly(byte[] image, byte[]? symbols)
    {
        string? error;
        Assembly? assembly = LoadDynamicAssemblyInternal(BoundBackend, image, symbols, out error);
        ThrowNativeError(error);
        Invariant.Verify(assembly != null, "Dynamic assembly load must answer with an assembly or an error");
        return assembly;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern Assembly? LoadDynamicAssemblyInternal(IntPtr backend, byte[] image, byte[]? symbols,
                                                                out string? error);

    internal static byte[] ReadClientScriptsImage()
    {
        string? error;
        byte[]? image = ReadClientScriptsImageInternal(BoundBackend, out error);
        ThrowNativeError(error);
        Invariant.Verify(image != null, "Client scripts image read must answer with an image or an error");
        return image;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern byte[]? ReadClientScriptsImageInternal(IntPtr backend, out string? error);

    // Called by the engine when a script exception reaches native code
    [CallableByEngine]
    internal static object?[] DescribeException(Exception exception)
    {
        DescribeException(exception, out string summary, out string? nativeError, out long[] frames);
        return new object?[] { summary, nativeError, frames };
    }

    // Frames run from the innermost cause outwards as runtime method handle and IL offset pairs, which the engine
    // resolves the same way as live frames
    private static void DescribeException(Exception exception, out string summary, out string? nativeError,
                                          out long[] frames)
    {
        List<Exception> chain = new List<Exception>();

        CollectExceptionChain(exception, chain);

        System.Text.StringBuilder text = new System.Text.StringBuilder();

        foreach (Exception cause in chain) {
            if (IsExceptionWrapper(cause)) {
                continue;
            }

            if (text.Length != 0) {
                text.Append(" ---> ");
            }

            text.Append(cause.GetType().FullName).Append(": ").Append(cause.Message);
        }

        List<long> frameValues = new List<long>();
        long previousHandle = 0;

        // StackTrace is implemented in CoreLib, but naming it references System.Diagnostics.StackTrace, whose
        // implementation brings System.Reflection.Metadata and its dependencies into every runtime payload
        Assembly coreLib = typeof(object).Assembly;
        Type stackTraceType = coreLib.GetType("System.Diagnostics.StackTrace", true)!;
        Type stackFrameType = coreLib.GetType("System.Diagnostics.StackFrame", true)!;
        MethodInfo getFrames = stackTraceType.GetMethod("GetFrames", Type.EmptyTypes)!;
        MethodInfo getMethod = stackFrameType.GetMethod("GetMethod", Type.EmptyTypes)!;
        MethodInfo getILOffset = stackFrameType.GetMethod("GetILOffset", Type.EmptyTypes)!;

        for (int i = chain.Count - 1; i >= 0; i--) {
            object stackTrace = Activator.CreateInstance(stackTraceType, chain[i], false)!;
            Array stackFrames = (Array)getFrames.Invoke(stackTrace, null)!;

            for (int j = 0; j < stackFrames.Length; j++) {
                object stackFrame = stackFrames.GetValue(j)!;
                long handle = GetMethodHandle((MethodBase?)getMethod.Invoke(stackFrame, null));

                // A wrapping exception is thrown from the frame that caught its cause, which the cause already lists
                if (handle == 0 || (j == 0 && handle == previousHandle)) {
                    continue;
                }

                frameValues.Add(handle);
                frameValues.Add((int)getILOffset.Invoke(stackFrame, null)!);
                previousHandle = handle;
            }
        }

        summary = text.ToString();
        Exception unwrapped = exception;

        while (IsExceptionWrapper(unwrapped) && unwrapped.InnerException is Exception inner) {
            unwrapped = inner;
        }

        nativeError = unwrapped is NativeCallException nativeCause ? nativeCause.Message : null;
        frames = frameValues.ToArray();
    }

    private static void CollectExceptionChain(Exception exception, List<Exception> chain)
    {
        chain.Add(exception);

        if (exception is AggregateException aggregate) {
            foreach (Exception inner in aggregate.InnerExceptions) {
                CollectExceptionChain(inner, chain);
            }
        }
        else if (exception.InnerException is Exception inner) {
            CollectExceptionChain(inner, chain);
        }
    }

    // Dynamic methods have no runtime handle, so their frames cannot be resolved by the engine
    private static long GetMethodHandle(MethodBase? method)
    {
        if (method == null) {
            return 0;
        }

        try {
            return MakeHandleSlot(method.MethodHandle.Value);
        }
        catch (InvalidOperationException) {
            return 0;
        }
    }

    private static bool IsExceptionWrapper(Exception exception)
    {
        if (exception.InnerException == null) {
            return false;
        }

        return exception is TargetInvocationException ||
               (exception is AggregateException aggregate && aggregate.InnerExceptions.Count == 1);
    }

    [CallableByEngine]
    internal static bool IsList(object value)
    {
        return value is IList;
    }

    [CallableByEngine]
    internal static bool IsDictionary(object value)
    {
        return value is IDictionary;
    }

    [CallableByEngine]
    internal static bool IsDelegate(object value)
    {
        return value is Delegate;
    }

    // Handler methods already proved to carry [Event]: scripts subscribe the same handlers on every entity init, and
    // the proof reads attributes through reflection
    private static readonly ConditionalWeakTable<MethodInfo, object> EventHandlerMethods =
        new ConditionalWeakTable<MethodInfo, object>();

    internal static void RequireEventAttribute(Delegate handler)
    {
        if (handler.HasSingleTarget && EventHandlerMethods.TryGetValue(handler.Method, out _)) {
            return;
        }

        RequireMethodAttribute<EventAttribute>(handler);

        if (handler.HasSingleTarget) {
            EventHandlerMethods.TryAdd(handler.Method, handler.Method);
        }
    }

    private static void RequireMethodAttribute<TAttribute>(Delegate handler)
        where TAttribute : Attribute
    {
        Delegate[] invocationList = handler.GetInvocationList();

        for (int i = 0; i < invocationList.Length; i++) {
            Delegate item = invocationList[i];
            MethodInfo method = item.Method;

            if (Attribute.GetCustomAttribute(method, typeof(TAttribute)) != null) {
                continue;
            }

            string message = GetMethodName(method) + " must be marked " + GetAttributeName(typeof(TAttribute));
            throw new InvalidOperationException(message);
        }
    }

    private static string GetMethodName(MethodInfo method)
    {
        string? typeName = method.DeclaringType != null ? method.DeclaringType.FullName : string.Empty;

        if (string.IsNullOrEmpty(typeName)) {
            return method.Name;
        }

        return typeName + "." + method.Name;
    }

    private static string GetAttributeName(Type attributeType)
    {
        const string suffix = "Attribute";
        string name = attributeType.Name;

        if (name.EndsWith(suffix, StringComparison.Ordinal)) {
            name = name.Substring(0, name.Length - suffix.Length);
        }

        return "[" + name + "]";
    }

    [CallableByEngine]
    internal static string DescribeScriptEntry(object entry)
    {
        return ScriptEntryNames.Describe(entry);
    }

    [CallableByEngine]
    internal static bool EventHandlersEqual(Delegate subscribed, Delegate handler)
    {
        return subscribed.Equals(handler);
    }

    [CallableByEngine]
    internal static string GetDelegateKey(Delegate handler)
    {
        if (handler == null) {
            return string.Empty;
        }

        string key = string.Empty;
        Delegate[] invocationList = handler.GetInvocationList();

        for (int i = 0; i < invocationList.Length; i++) {
            Delegate item = invocationList[i];
            MethodInfo method = item.Method;
            object? target = item.Target;

            if (key.Length != 0) {
                key += "|";
            }

            key += method.Module.ModuleVersionId.ToString();
            key += ":";
            key += method.MetadataToken.ToString(System.Globalization.CultureInfo.InvariantCulture);
            key += ":";
            key += method.DeclaringType != null ? method.DeclaringType.FullName : string.Empty;
            key += ":";
            key += method.Name;
            key += ":";
            key += target != null
                     ? RuntimeHelpers.GetHashCode(target).ToString(System.Globalization.CultureInfo.InvariantCulture)
                     : "static";
        }

        return key;
    }

    [CallableByEngine]
    internal static int GetListCount(object value)
    {
        return ((IList)value).Count;
    }

    [CallableByEngine]
    internal static object? GetListItem(object value, int index)
    {
        return ((IList)value)[index];
    }

    // Keep each key beside its value in iteration order. Native code roots the array for the whole traversal
    [CallableByEngine]
    internal static object?[] GetDictionaryEntries(object value)
    {
        IDictionary dictionary = (IDictionary)value;
        int size = checked(dictionary.Count * 2);

        if (size == 0) {
            return Array.Empty<object?>();
        }

        object?[] entries = new object?[size];
        int index = 0;

        foreach (DictionaryEntry entry in dictionary) {
            entries[index++] = entry.Key;
            entries[index++] = entry.Value;
        }

        Invariant.Verify(index == entries.Length, "Dictionary size changed while reading entries");
        return entries;
    }

    // A list per element type is built through a delegate made once per type: the engine creates one for nearly every
    // collection it hands to script, and a generic type construction plus Activator each time was most of that cost
    private static readonly ConcurrentDictionary<Type, Func<object>> ListFactories =
        new ConcurrentDictionary<Type, Func<object>>();

    [CallableByEngine]
    internal static object CreateList(Type elementType)
    {
        return ListFactories.GetOrAdd(elementType, MakeListFactory)();
    }

    private static Func<object> MakeListFactory(Type elementType)
    {
        MethodInfo? create = typeof(Native).GetMethod(nameof(NewList), BindingFlags.Static | BindingFlags.NonPublic);
        Invariant.Verify(create != null, "The list factory method must exist");
        return create.MakeGenericMethod(elementType).CreateDelegate<Func<object>>();
    }

    private static object NewList<T>()
    {
        return new List<T>();
    }

    [CallableByEngine]
    internal static void AddListItem(object list, object value)
    {
        ((IList)list).Add(value);
    }

    private static readonly ConcurrentDictionary<Type, Func<IntPtr, int, object>> EntityListFactories =
        new ConcurrentDictionary<Type, Func<IntPtr, int, object>>();

    // A list of entities crosses the boundary as one block of pointers in either direction, so its length does not
    // multiply the calls between the engine and scripts
    [CallableByEngine]
    internal static object CreateEntityList(Type elementType, IntPtr entities, int count)
    {
        return EntityListFactories.GetOrAdd(elementType, MakeEntityListFactory)(entities, count);
    }

    private static Func<IntPtr, int, object> MakeEntityListFactory(Type elementType)
    {
        MethodInfo? create =
            typeof(Native).GetMethod(nameof(WrapEntityList), BindingFlags.Static | BindingFlags.NonPublic);
        Invariant.Verify(create != null, "The entity list factory method must exist");
        return create.MakeGenericMethod(elementType).CreateDelegate<Func<IntPtr, int, object>>();
    }

    private static object WrapEntityList<T>(IntPtr entities, int count)
        where T : Entity
    {
        List<T?> list = new List<T?>(count);

        foreach (IntPtr entity in EntityPointers(entities, count)) {
            list.Add(WrapEntity<T>(entity));
        }

        return list;
    }

    [CallableByEngine]
    internal static void ReadEntityList(object list, IntPtr entities, int count)
    {
        IList items = (IList)list;
        Invariant.Verify(items.Count == count, "Entity list must keep its size while the engine reads it");
        Span<IntPtr> pointers = EntityPointers(entities, count);

        for (int i = 0; i < count; i++) {
            pointers[i] = items[i] is Entity entity ? entity.EntityPtr : IntPtr.Zero;
        }
    }

    private static Span<IntPtr> EntityPointers(IntPtr entities, int count)
    {
        return EngineBlock<IntPtr>(entities, count);
    }

    // Memory the engine owns for the time of the call
    private static Span<T> EngineBlock<T>(IntPtr block, int count)
    {
        Invariant.Verify(!RuntimeHelpers.IsReferenceOrContainsReferences<T>(),
                         "A block of engine memory holds no managed references");
        return MemoryMarshal.CreateSpan(ref Unsafe.AddByteOffset(ref Unsafe.NullRef<T>(), block), count);
    }

    // The struct any is one text reference, so an array of strings reads as a block of any values as well
    private static ReadOnlySpan<T> TextBlock<T>(string[] texts)
    {
        Invariant.Verify(typeof(T) == typeof(string) || typeof(T) == typeof(any),
                         "Only strings and any values travel as text");
        return MemoryMarshal.CreateReadOnlySpan(
            ref Unsafe.As<string, T>(ref MemoryMarshal.GetArrayDataReference(texts)),
            texts.Length);
    }

    private static List<T> ListFromBlock<T>(ReadOnlySpan<T> items)
    {
        List<T> list = new List<T>(items.Length);
        CollectionsMarshal.SetCount(list, items.Length);
        items.CopyTo(CollectionsMarshal.AsSpan(list));
        return list;
    }

    [CallableByEngine]
    internal static object CreateTextList(Type elementType, string[] texts)
    {
        return elementType == typeof(any) ? ListFromBlock(TextBlock<any>(texts))
                                          : ListFromBlock(TextBlock<string>(texts));
    }

    // A list of plain numbers crosses the boundary as one byte block; null and false send the engine back to the
    // element-wise helpers above, which box every value
    [CallableByEngine]
    internal static byte[]? GetListRawBytes(object list)
    {
        return list switch {
            List<byte> values => GetListBytes(values),
            List<sbyte> values => GetListBytes(values),
            List<short> values => GetListBytes(values),
            List<ushort> values => GetListBytes(values),
            List<int> values => GetListBytes(values),
            List<uint> values => GetListBytes(values),
            List<long> values => GetListBytes(values),
            List<ulong> values => GetListBytes(values),
            List<float> values => GetListBytes(values),
            List<double> values => GetListBytes(values),
            _ => null,
        };
    }

    [CallableByEngine]
    internal static bool SetListRawBytes(object list, byte[] raw)
    {
        return list switch {
            List<byte> values => SetListBytes(values, raw),
            List<sbyte> values => SetListBytes(values, raw),
            List<short> values => SetListBytes(values, raw),
            List<ushort> values => SetListBytes(values, raw),
            List<int> values => SetListBytes(values, raw),
            List<uint> values => SetListBytes(values, raw),
            List<long> values => SetListBytes(values, raw),
            List<ulong> values => SetListBytes(values, raw),
            List<float> values => SetListBytes(values, raw),
            List<double> values => SetListBytes(values, raw),
            _ => false,
        };
    }

    private static byte[] GetListBytes<T>(List<T> values)
        where T : unmanaged
    {
        return MemoryMarshal.AsBytes(CollectionsMarshal.AsSpan(values)).ToArray();
    }

    private static bool SetListBytes<T>(List<T> values, byte[] raw)
        where T : unmanaged
    {
        int elementSize = Unsafe.SizeOf<T>();
        Invariant.Verify(raw.Length % elementSize == 0,
                         "Raw list block must hold a whole number of elements",
                         raw.Length,
                         elementSize);
        CollectionsMarshal.SetCount(values, raw.Length / elementSize);
        raw.AsSpan().CopyTo(MemoryMarshal.AsBytes(CollectionsMarshal.AsSpan(values)));
        return true;
    }

    // Dictionaries reuse one delegate per key and value type for the same reason lists do: every dictionary property
    // read creates one
    private static readonly ConcurrentDictionary<(Type, Type), Func<object>> DictionaryFactories =
        new ConcurrentDictionary<(Type, Type), Func<object>>();
    private static readonly ConcurrentDictionary<(Type, Type), Func<object>> DictionaryOfListFactories =
        new ConcurrentDictionary<(Type, Type), Func<object>>();

    [CallableByEngine]
    internal static object CreateDictionary(Type keyType, Type valueType)
    {
        return DictionaryFactories.GetOrAdd((keyType, valueType),
                                            static types => MakeDictionaryFactory(types.Item1, types.Item2))();
    }

    [CallableByEngine]
    internal static object CreateDictionaryOfList(Type keyType, Type elementType)
    {
        return DictionaryOfListFactories.GetOrAdd(
            (keyType, elementType),
            static types => MakeDictionaryFactory(types.Item1, typeof(List<>).MakeGenericType(types.Item2)))();
    }

    private delegate object DictionaryReader(IntPtr keys, IntPtr listSizes, IntPtr elements, string[]? texts,
                                             int count);

    private static readonly ConcurrentDictionary<(Type, Type), DictionaryReader> DictionaryReaders =
        new ConcurrentDictionary<(Type, Type), DictionaryReader>();

    // A dictionary of fixed-size or text values crosses in one call, whatever its size. List sizes are absent when
    // the values are not lists, and the elements of all lists follow each other in one block
    [CallableByEngine]
    internal static object CreateDictionaryFromBlocks(Type keyType, Type elementType, IntPtr keys, IntPtr listSizes,
                                                      IntPtr elements, string[]? texts, int count)
    {
        return DictionaryReaders.GetOrAdd(
            (keyType, elementType),
            static types => MakeDictionaryReader(types.Item1, types.Item2))(keys, listSizes, elements, texts, count);
    }

    private static DictionaryReader MakeDictionaryReader(Type keyType, Type elementType)
    {
        MethodInfo? read =
            typeof(Native).GetMethod(nameof(ReadDictionary), BindingFlags.Static | BindingFlags.NonPublic);
        Invariant.Verify(read != null, "The dictionary reader method must exist");
        return read.MakeGenericMethod(keyType, elementType).CreateDelegate<DictionaryReader>();
    }

    private static object ReadDictionary<TKey, TElement>(IntPtr keys, IntPtr listSizes, IntPtr elements,
                                                         string[]? texts, int count)
        where TKey : notnull
    {
        ReadOnlySpan<TKey> keyBlock = EngineBlock<TKey>(keys, count);

        if (listSizes == IntPtr.Zero) {
            ReadOnlySpan<TElement> values = EngineBlock<TElement>(elements, count);
            Dictionary<TKey, TElement> dictionary = new Dictionary<TKey, TElement>(count);

            for (int i = 0; i < count; i++) {
                dictionary.Add(keyBlock[i], values[i]);
            }

            return dictionary;
        }

        ReadOnlySpan<int> sizes = EngineBlock<int>(listSizes, count);
        int total = 0;

        for (int i = 0; i < count; i++) {
            total += sizes[i];
        }

        ReadOnlySpan<TElement> items =
            texts != null ? TextBlock<TElement>(texts) : EngineBlock<TElement>(elements, total);
        Dictionary<TKey, List<TElement>> lists = new Dictionary<TKey, List<TElement>>(count);
        int offset = 0;

        for (int i = 0; i < count; i++) {
            lists.Add(keyBlock[i], ListFromBlock(items.Slice(offset, sizes[i])));
            offset += sizes[i];
        }

        return lists;
    }

    private static Func<object> MakeDictionaryFactory(Type keyType, Type valueType)
    {
        MethodInfo? create =
            typeof(Native).GetMethod(nameof(NewDictionary), BindingFlags.Static | BindingFlags.NonPublic);
        Invariant.Verify(create != null, "The dictionary factory method must exist");
        return create.MakeGenericMethod(keyType, valueType).CreateDelegate<Func<object>>();
    }

    private static object NewDictionary<TKey, TValue>()
        where TKey : notnull
    {
        return new Dictionary<TKey, TValue>();
    }

    [CallableByEngine]
    internal static void AddDictionaryItem(object dictionary, object key, object value)
    {
        ((IDictionary)dictionary).Add(key, value);
    }

    internal static void SetByteArrayItem(object bytes, int index, int value)
    {
        ((byte[])bytes)[index] = (byte)value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern void Log(string text);

    // Reports a handled script exception through the engine exception reporter, with its frames in the native stack trace
    internal static void ReportException(Exception exception)
    {
        DescribeException(exception, out string summary, out string? nativeError, out long[] frames);
        ReportExceptionInternal(summary, nativeError, frames);
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern void ReportExceptionInternal(string summary, string? nativeError, long[] frames);

    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern string GetHashStr(System.IntPtr value);

    internal static string GetHashStrFromHash(ulong value)
    {
        string? error;
        string text = GetHashStrFromHashInternal(BoundBackend, value, out error);
        ThrowNativeError(error);
        return text;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string GetHashStrFromHashInternal(IntPtr backend, ulong value, out string? error);

    internal static System.IntPtr GetHash(string text)
    {
        string? error;
        System.IntPtr value = GetHashInternal(BoundBackend, text, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern System.IntPtr GetHashInternal(IntPtr backend, string text, out string? error);

    internal static System.IntPtr ResolveHash(ulong hash)
    {
        string? error;
        System.IntPtr value = ResolveHashInternal(BoundBackend, hash, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern System.IntPtr ResolveHashInternal(IntPtr backend, ulong hash, out string? error);

    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern long GetEntityId(IntPtr entityPtr);

    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern IntPtr GetEntityProtoId(IntPtr entityPtr);

    // A wrapper's reference is counted by the engine that owns the wrapper, which returns what is left at shutdown
    internal static void AcquireEntityReference(IntPtr entityPtr)
    {
        IntPtr backend = BoundBackend;
        ObjectDisposedException.ThrowIf(backend == IntPtr.Zero, typeof(Native));

        AcquireEntityReferenceInternal(backend, entityPtr);
    }

    // Unbinding means the engine has taken the remaining references back already
    internal static void ReleaseEntityReference(IntPtr entityPtr)
    {
        IntPtr backend = BoundBackend;

        if (backend != IntPtr.Zero) {
            ReleaseEntityReferenceInternal(backend, entityPtr);
        }
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern void AcquireEntityReferenceInternal(IntPtr backend, IntPtr entityPtr);

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern void ReleaseEntityReferenceInternal(IntPtr backend, IntPtr entityPtr);

    // Gives back a reference a native call handed over with its result
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern void ReleaseEntity(IntPtr entityPtr);

    // Backs the managed Entity.IsDestroyed property (parity with AngelScript Entity.IsDestroyed).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern bool IsEntityDestroyed(IntPtr entityPtr);

    // Backs the managed Entity.IsDestroying property (parity with AngelScript Entity.IsDestroying).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern bool IsEntityDestroying(IntPtr entityPtr);

    // Backs the managed mdir(hdir) constructor (parity with AngelScript mdir(hdir); geometry-dependent).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern short HdirToMdir(sbyte dir);

    // Backs the managed mdir.hex property (parity with AngelScript mdir::get_hex; geometry-dependent).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern sbyte MdirHex(short angle);

    // Backs managed mdir.rotateHex/incHex/decHex (parity with AngelScript mdir::rotateHex).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern short MdirRotateHex(short angle, int steps);

    // Backs managed mdir.reverse (parity with AngelScript mdir::reverse).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern short MdirReverse(short angle);

    // Backs the managed Entity.Name property (parity with AngelScript base-entity get_Name -> Entity::GetName).
    [MethodImpl(MethodImplOptions.InternalCall)]
    internal static extern string GetEntityName(IntPtr entityPtr);

    // Custom-entity proto lookup (mirrors AngelScript Game_GetProtoCustomEntity / Game_CheckProtoCustomEntity):
    // returns the proto entity pointer for `typeName`/`protoIdHash` (IntPtr.Zero if unknown), or whether it
    // exists. Backs the baker-generated Game.GetProto<X> / CheckProto<X> wrappers for custom HasProtos entities
    internal static IntPtr GetProtoEntity(string typeName, IntPtr protoId)
    {
        string? error;
        IntPtr value = GetProtoEntityInternal(BoundBackend, typeName, protoId, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern IntPtr GetProtoEntityInternal(IntPtr backend, string typeName, IntPtr protoId,
                                                        out string? error);

    internal static bool CheckProtoEntity(string typeName, IntPtr protoId)
    {
        string? error;
        bool value = CheckProtoEntityInternal(BoundBackend, typeName, protoId, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern bool CheckProtoEntityInternal(IntPtr backend, string typeName, IntPtr protoId,
                                                        out string? error);

    // Plural proto enumeration (count + by-index) backing the generated Game.GetProto<X>s()/Get<X>s().
    internal static int GetProtoEntityCount(string typeName)
    {
        string? error;
        int value = GetProtoEntityCountInternal(BoundBackend, typeName, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int GetProtoEntityCountInternal(IntPtr backend, string typeName, out string? error);

    internal static IntPtr GetProtoEntityAt(string typeName, int index)
    {
        string? error;
        IntPtr value = GetProtoEntityAtInternal(BoundBackend, typeName, index, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern IntPtr GetProtoEntityAtInternal(IntPtr backend, string typeName, int index,
                                                          out string? error);

    // Entity-holder accessors (managed equivalent of AngelScript CustomEntity_Add/HasAny/GetOne/GetAll),
    // backing generated Add<X>/Has<X>s/Get<X>/Get<X>s methods for metadata EntityHolder entries
    internal static IntPtr CreateInnerEntity(IntPtr holderPtr, int entryId, IntPtr protoId)
    {
        string? error;
        IntPtr value = CreateInnerEntityInternal(BoundBackend, holderPtr, entryId, protoId, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern IntPtr CreateInnerEntityInternal(IntPtr backend, IntPtr holderPtr, int entryId,
                                                           IntPtr protoId, out string? error);

    internal static bool HasInnerEntities(IntPtr holderPtr, int entryId)
    {
        string? error;
        bool value = HasInnerEntitiesInternal(BoundBackend, holderPtr, entryId, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern bool HasInnerEntitiesInternal(IntPtr backend, IntPtr holderPtr, int entryId,
                                                        out string? error);

    internal static IntPtr GetInnerEntity(IntPtr holderPtr, int entryId, long id)
    {
        string? error;
        IntPtr value = GetInnerEntityInternal(BoundBackend, holderPtr, entryId, id, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern IntPtr GetInnerEntityInternal(IntPtr backend, IntPtr holderPtr, int entryId, long id,
                                                        out string? error);

    internal static int FillInnerEntities(IntPtr holderPtr, int entryId, ref IntPtr buffer, int capacity)
    {
        string? error;
        int count = FillInnerEntitiesInternal(BoundBackend, holderPtr, entryId, ref buffer, capacity, out error);
        ThrowNativeError(error);
        return count;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int FillInnerEntitiesInternal(IntPtr backend, IntPtr holderPtr, int entryId,
                                                        ref IntPtr buffer, int capacity, out string? error);

    internal static long GetAndResetInnerEntityVisits()
    {
        string? error;
        long value = GetAndResetInnerEntityVisitsInternal(BoundBackend, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long GetAndResetInnerEntityVisitsInternal(IntPtr backend, out string? error);

    // Diagnostic counters of native-to-managed callback dispatches: through a generated typed adapter, or through the
    // boxed DynamicInvoke path. The interop tests read them; they cost one increment per dispatch
    internal static long GetAndResetTypedCallbackDispatches()
    {
        string? error;
        long value = GetAndResetTypedCallbackDispatchesInternal(BoundBackend, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long GetAndResetTypedCallbackDispatchesInternal(IntPtr backend, out string? error);

    internal static long GetAndResetBoxedCallbackDispatches()
    {
        string? error;
        long value = GetAndResetBoxedCallbackDispatchesInternal(BoundBackend, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long GetAndResetBoxedCallbackDispatchesInternal(IntPtr backend, out string? error);

    // How many frames entered managed code to pump continuations since the last read; counting starts at the first read
    internal static long GetAndResetContinuationPumps()
    {
        string? error;
        long value = GetAndResetContinuationPumpsInternal(BoundBackend, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long GetAndResetContinuationPumpsInternal(IntPtr backend, out string? error);

    // How many list elements crossed the boundary one by one since the last read; counting starts at the first read
    internal static long GetAndResetListItemCrossings()
    {
        string? error;
        long value = GetAndResetListItemCrossingsInternal(BoundBackend, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long GetAndResetListItemCrossingsInternal(IntPtr backend, out string? error);

    // Drives the InteropProbe adapter from a native loop over one transport and returns the loop time in nanoseconds
    internal static long ProbeCallbackTransport(Delegate handler, int mode, int iterations, IntPtr ucoEntry,
                                                int registrationId)
    {
        string? error;
        long elapsedNs = ProbeCallbackTransportInternal(BoundBackend,
                                                        handler,
                                                        mode,
                                                        iterations,
                                                        ucoEntry,
                                                        registrationId,
                                                        out error);
        ThrowNativeError(error);
        return elapsedNs;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long ProbeCallbackTransportInternal(IntPtr backend, Delegate handler, int mode,
                                                              int iterations, IntPtr ucoEntry, int registrationId,
                                                              out string? error);

    // Calls one probe adapter over one transport, optionally from a native thread of its own, and returns how many
    // calls came back with a managed exception
    internal static int ProbeTransportScenario(Delegate handler, int transport, int adapterKind, int iterations,
                                               bool externalThread, IntPtr ucoEntry, int registrationId)
    {
        int faults;
        string? error;
        ProbeTransportScenarioInternal(BoundBackend,
                                       handler,
                                       transport,
                                       adapterKind,
                                       iterations,
                                       externalThread,
                                       ucoEntry,
                                       registrationId,
                                       out faults,
                                       out error);
        ThrowNativeError(error);
        return faults;
    }

    // Switches the calling thread's native interop counters on or off and reads them. Native allocation counts exist
    // only in profiling builds; the result says whether they were available
    internal static bool ReadInteropCounters(bool enable, out long gcHandles, out long metadataLookups,
                                             out long managedObjects, out long nativeAllocations, out long nativeBytes)
    {
        return ReadInteropCountersInternal(enable,
                                           out gcHandles,
                                           out metadataLookups,
                                           out managedObjects,
                                           out nativeAllocations,
                                           out nativeBytes);
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern bool ReadInteropCountersInternal(bool enable, out long gcHandles, out long metadataLookups,
                                                           out long managedObjects, out long nativeAllocations,
                                                           out long nativeBytes);

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern void ProbeTransportScenarioInternal(IntPtr backend, Delegate handler, int transport,
                                                              int adapterKind, int iterations, bool externalThread,
                                                              IntPtr ucoEntry, int registrationId, out int faults,
                                                              out string? error);

    // Generic property accessors by index (mirror AngelScript Entity_GetValueAsInt/SetValueAsInt and
    // Entity_GetValueAsAny/SetValueAsAny); back the generated Entity.GetAs*/SetAs* wrappers.
    // propIndex is the property enum's member value
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static int GetEntityValueAsInt(IntPtr entityPtr, int propIndex)
    {
        string? error;
        int value = GetEntityValueAsIntInternal(BoundBackend, entityPtr, propIndex, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int GetEntityValueAsIntInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                          out string? error);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static void SetEntityValueAsInt(IntPtr entityPtr, int propIndex, int value)
    {
        ThrowNativeError(SetEntityValueAsIntInternal(BoundBackend, entityPtr, propIndex, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetEntityValueAsIntInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                              int value);

    internal static any GetEntityValueAsAny(IntPtr entityPtr, int propIndex)
    {
        string? error;
        string? value = GetEntityValueAsAnyInternal(BoundBackend, entityPtr, propIndex, out error);
        ThrowNativeError(error);
        return Invariant.VerifyNotNull(value, "Native any property read returned no text");
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? GetEntityValueAsAnyInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                              out string? error);

    internal static void SetEntityValueAsAny(IntPtr entityPtr, int propIndex, any value)
    {
        ThrowNativeError(SetEntityValueAsAnyInternal(BoundBackend, entityPtr, propIndex, value.ToString()));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetEntityValueAsAnyInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                              string value);

    // The engine keeps entity event subscriptions on the entity and matches handlers as C# delegates do, so any
    // wrapper of the entity reaches the same subscriptions
    internal static void SubscribeEvent(int eventId, IntPtr entityPtr, Delegate handler, bool hasExplicitResult,
                                        int priority)
    {
        ThrowNativeError(
            SubscribeEventInternal(BoundBackend, eventId, entityPtr, handler, hasExplicitResult, priority));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SubscribeEventInternal(IntPtr backend, int eventId, IntPtr entityPtr,
                                                         Delegate handler, bool hasExplicitResult, int priority);

    internal static void UnsubscribeEvent(int eventId, IntPtr entityPtr, Delegate handler)
    {
        ThrowNativeError(UnsubscribeEventInternal(BoundBackend, eventId, entityPtr, handler));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? UnsubscribeEventInternal(IntPtr backend, int eventId, IntPtr entityPtr,
                                                           Delegate handler);

    internal static void UnsubscribeAllEvents(int eventId, IntPtr entityPtr)
    {
        ThrowNativeError(UnsubscribeAllEventsInternal(BoundBackend, eventId, entityPtr));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? UnsubscribeAllEventsInternal(IntPtr backend, int eventId, IntPtr entityPtr);

    internal static int FireEventBoxed(int eventId, IntPtr entityPtr, object?[] args)
    {
        string? error;
        int result = FireEventBoxedInternal(BoundBackend, eventId, entityPtr, args, out error);
        ThrowNativeError(error);
        return result;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int FireEventBoxedInternal(IntPtr backend, int eventId, IntPtr entityPtr, object?[] args,
                                                     out string? error);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static int FireEventIndexed(int eventId, IntPtr entityPtr, ref byte frame, int frameSize)
    {
        string? error;
        int result = FireEventIndexedInternal(BoundBackend, eventId, entityPtr, ref frame, frameSize, out error);
        ThrowNativeError(error);
        return result;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int FireEventIndexedInternal(IntPtr backend, int eventId, IntPtr entityPtr, ref byte frame,
                                                       int frameSize, out string? error);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static int EnumToInt32<TProp>(TProp prop)
        where TProp : unmanaged, Enum
    {
        if (Unsafe.SizeOf<TProp>() == 4) {
            return Unsafe.As<TProp, int>(ref prop);
        }

        if (Unsafe.SizeOf<TProp>() == 8) {
            return checked((int)Unsafe.As<TProp, long>(ref prop));
        }

        if (Unsafe.SizeOf<TProp>() == 2) {
            return Unsafe.As<TProp, short>(ref prop);
        }

        return Unsafe.As<TProp, byte>(ref prop);
    }

    internal static void BindAbi(ulong hash, int methodCount, int eventCount, int settingCount, int innerCount)
    {
        ThrowNativeError(BindAbiInternal(BoundBackend, hash, methodCount, eventCount, settingCount, innerCount));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? BindAbiInternal(IntPtr backend, ulong hash, int methodCount, int eventCount,
                                                  int settingCount, int innerCount);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static T GetPropertyValue<T>(IntPtr entityPtr, int propIndex)
        where T : unmanaged
    {
        T value = default;
        ThrowNativeError(GetPropertyValueInternal(BoundBackend,
                                                  entityPtr,
                                                  propIndex,
                                                  ref Unsafe.As<T, byte>(ref value),
                                                  Unsafe.SizeOf<T>()));
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? GetPropertyValueInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                           ref byte value, int size);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static void SetPropertyValue<T>(IntPtr entityPtr, int propIndex, T value)
        where T : unmanaged
    {
        ThrowNativeError(SetPropertyValueInternal(BoundBackend,
                                                  entityPtr,
                                                  propIndex,
                                                  ref Unsafe.As<T, byte>(ref value),
                                                  Unsafe.SizeOf<T>()));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetPropertyValueInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                           ref byte value, int size);

    private const int PropertyListStackBytes = 512;

    // An array property of fixed-size values crosses as raw bytes: the native side copies the elements straight
    // into the list's storage, with no per-element boxing or managed call. A list that fits the stack buffer
    // costs one crossing; a longer one is read again into storage sized from the last answer
    internal static List<T> GetPropertyList<T>(IntPtr entityPtr, int propIndex)
        where T : unmanaged
    {
        int elementSize = Unsafe.SizeOf<T>();
        Span<byte> stack = stackalloc byte[PropertyListStackBytes];
        int size;
        ThrowNativeError(GetPropertyArrayInternal(BoundBackend,
                                                  entityPtr,
                                                  propIndex,
                                                  ref MemoryMarshal.GetReference(stack),
                                                  stack.Length,
                                                  elementSize,
                                                  out size));

        List<T> list = new List<T>(size / elementSize);
        CollectionsMarshal.SetCount(list, size / elementSize);
        Span<byte> items = MemoryMarshal.AsBytes(CollectionsMarshal.AsSpan(list));

        if (size <= stack.Length) {
            stack.Slice(0, size).CopyTo(items);
            return list;
        }

        // Nothing is copied into storage that is too small. Any thread may read and write the properties of the engine,
        // so such a list can get longer or shorter between two crossings
        while (true) {
            ThrowNativeError(GetPropertyArrayInternal(BoundBackend,
                                                      entityPtr,
                                                      propIndex,
                                                      ref MemoryMarshal.GetReference(items),
                                                      items.Length,
                                                      elementSize,
                                                      out size));
            CollectionsMarshal.SetCount(list, size / elementSize);

            if (size <= items.Length) {
                return list;
            }

            items = MemoryMarshal.AsBytes(CollectionsMarshal.AsSpan(list));
        }
    }

    internal static void SetPropertyList<T>(IntPtr entityPtr, int propIndex, List<T> value)
        where T : unmanaged
    {
        ArgumentNullException.ThrowIfNull(value);
        Span<byte> items = MemoryMarshal.AsBytes(CollectionsMarshal.AsSpan(value));
        ThrowNativeError(SetPropertyArrayInternal(BoundBackend,
                                                  entityPtr,
                                                  propIndex,
                                                  ref MemoryMarshal.GetReference(items),
                                                  items.Length,
                                                  Unsafe.SizeOf<T>()));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? GetPropertyArrayInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                           ref byte buffer, int capacity, int elementSize,
                                                           out int size);

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetPropertyArrayInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                           ref byte buffer, int size, int elementSize);

    // Boxed bridge for the values no fixed layout carries: strings, dictionaries, arrays of strings and ref types.
    // The property travels as its registrar index, never as a pair of names
    internal static object GetProperty(IntPtr entityPtr, int propIndex)
    {
        return GetPropertyCollection(entityPtr, propIndex)!;
    }

    // Null stands for an empty list or dictionary: the generated accessor creates it, because creating one on the
    // engine side costs a call back into scripts and most collection properties are empty
    internal static object? GetPropertyCollection(IntPtr entityPtr, int propIndex)
    {
        string? error;
        object? value = GetPropertyInternal(BoundBackend, entityPtr, propIndex, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern object? GetPropertyInternal(IntPtr backend, IntPtr entityPtr, int propIndex,
                                                      out string? error);

    internal static void SetProperty(IntPtr entityPtr, int propIndex, object? value)
    {
        ThrowNativeError(SetPropertyInternal(BoundBackend, entityPtr, propIndex, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetPropertyInternal(IntPtr backend, IntPtr entityPtr, int propIndex, object? value);

    internal static void SetPropertyGetter(string ownerType, string propertyName, Delegate getter)
    {
        ThrowNativeError(SetPropertyGetterInternal(BoundBackend, ownerType, propertyName, getter));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetPropertyGetterInternal(IntPtr backend, string ownerType, string propertyName,
                                                            Delegate getter);

    internal static void AddPropertySetter(string ownerType, string propertyName, Delegate setter)
    {
        ThrowNativeError(AddPropertySetterInternal(BoundBackend, ownerType, propertyName, setter));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? AddPropertySetterInternal(IntPtr backend, string ownerType, string propertyName,
                                                            Delegate setter);

    internal static void AddPropertySetterWithProperty(string ownerType, string propertyName, Delegate setter)
    {
        ThrowNativeError(AddPropertySetterWithPropertyInternal(BoundBackend, ownerType, propertyName, setter));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? AddPropertySetterWithPropertyInternal(IntPtr backend, string ownerType,
                                                                        string propertyName, Delegate setter);

    internal static void AddPropertyDeferredSetter(string ownerType, string propertyName, Delegate setter)
    {
        ThrowNativeError(AddPropertyDeferredSetterInternal(BoundBackend, ownerType, propertyName, setter));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? AddPropertyDeferredSetterInternal(IntPtr backend, string ownerType,
                                                                    string propertyName, Delegate setter);

    internal static object CallMethodBoxed(int methodId, IntPtr entityPtr, object?[] args)
    {
        string? error;
        object? value = CallMethodBoxedInternal(BoundBackend, methodId, entityPtr, args, out error);
        ThrowNativeError(error);
        return value!;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern object? CallMethodBoxedInternal(IntPtr backend, int methodId, IntPtr entityPtr,
                                                          object?[] args, out string? error);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static void CallMethodIndexed(int methodId, IntPtr entityPtr, ref byte frame, int frameSize)
    {
        ThrowNativeError(CallMethodIndexedInternal(BoundBackend, methodId, entityPtr, ref frame, frameSize));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? CallMethodIndexedInternal(IntPtr backend, int methodId, IntPtr entityPtr,
                                                            ref byte frame, int frameSize);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static void CallMethodTexts(int methodId, IntPtr entityPtr, ref byte frame, int frameSize,
                                         ref NativeCallTexts texts)
    {
        ThrowNativeError(CallMethodTextsInternal(BoundBackend, methodId, entityPtr, ref frame, frameSize, ref texts));
    }

    // Six arguments are the most the interpreter passes to an internal call without a slower generic thunk
    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? CallMethodTextsInternal(IntPtr backend, int methodId, IntPtr entityPtr,
                                                          ref byte frame, int frameSize, ref NativeCallTexts texts);

    // Mono inlines no method that makes a call unless told to, so the check is inlined and the throw is kept out
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static void ThrowNativeError(string? error)
    {
        if (error != null) {
            ThrowNativeCallException(error);
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void ThrowNativeCallException(string error)
    {
        throw new NativeCallException(error);
    }

    // Outcome of a managed -> script invocation. Mirrors INVOKE_STATUS_* in ManagedScriptBackend.cpp.
    // Kept distinct because a single bool made "no such function" and "the call failed" the same answer,
    // and callers legitimately assert the former as a missing bridge
    internal const int ScriptInvokeStatusFailed = -1;
    internal const int ScriptInvokeStatusNoCandidate = 0;
    internal const int ScriptInvokeStatusCompleted = 1;

    internal static int InvokeScriptFuncStatus(string funcName, object?[] args)
    {
        string? error;
        int status = InvokeScriptFuncStatusInternal(BoundBackend, funcName, args, out error);
        ThrowNativeError(error);
        return status;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int InvokeScriptFuncStatusInternal(IntPtr backend, string funcName, object?[] args,
                                                             out string? error);

    // A failed invocation is an error at the callee, not a missing entry: surface it instead of letting the
    // caller mistake it for one. The engine has already logged the underlying exception with its stack
    internal static bool InvokeScriptFunc(string funcName, object?[] args)
    {
        int status = InvokeScriptFuncStatus(funcName, args);

        if (status == ScriptInvokeStatusFailed) {
            throw new InvalidOperationException("Script function invocation failed: " + funcName);
        }

        return status == ScriptInvokeStatusCompleted;
    }

    // Registers a managed global script function into the engine's cross-backend function map under a named
    // marker attribute, so a consumer that resolves funcs by attribute (ScriptSystem::FindFunc) can invoke it.
    // paramTypeNames/returnTypeName are engine base-type names; the engine builds the matching signature
    internal static void RegisterGlobalScriptFunc(string fullName, string attributeName, string[] paramTypeNames,
                                                  string returnTypeName, Delegate handler)
    {
        ThrowNativeError(RegisterGlobalScriptFuncInternal(BoundBackend,
                                                          fullName,
                                                          attributeName,
                                                          paramTypeNames,
                                                          returnTypeName,
                                                          handler));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? RegisterGlobalScriptFuncInternal(IntPtr backend, string fullName,
                                                                   string attributeName, string[] paramTypeNames,
                                                                   string returnTypeName, Delegate handler);

    // Registers a managed inbound remote-call handler (a [ServerRemoteCall]/[ClientRemoteCall]/[AdminRemoteCall]
    // method) with the engine. The engine matches `name` to the inbound remote-call metadata (subsystem "cs")
    // for this side; if it is inbound here, it wires engine->SetRemoteCallHandler to deserialize the wire args
    // (shared remote-call wire format) and invoke the handler. `paramCount` is the C# method's parameter count
    // (including the leading Player on the server side) for an arity sanity-check. No-op when the name is not
    // inbound on this side (e.g. the opposite side's outbound caller).
    internal static void RegisterRemoteCallHandler(string name, int paramCount, Delegate handler)
    {
        ThrowNativeError(RegisterRemoteCallHandlerInternal(BoundBackend, name, paramCount, handler));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? RegisterRemoteCallHandlerInternal(IntPtr backend, string name, int paramCount,
                                                                    Delegate handler);

    // Serializes the boxed args (shared remote-call wire format) and sends the named outbound "cs" remote call to
    // the remote peer via the engine. `caller` is the entity the call is bound to (e.g. the Player); with
    // `toObservers` a server critter caller sends it to the players observing that critter instead of its own
    internal static void SendRemoteCall(object? caller, string name, object?[] args, bool toObservers)
    {
        ThrowNativeError(SendRemoteCallInternal(BoundBackend, caller, name, args, toObservers));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SendRemoteCallInternal(IntPtr backend, object? caller, string name, object?[] args,
                                                         bool toObservers);

    // Diagnostic/test: serializes the boxed args and dispatches them through the engine's real inbound
    // remote-call path in-process (no network peer), invoking the registered handler for the named inbound
    // "cs" remote call. Used to exercise the managed serialize -> deserialize -> dispatch glue on one side
    internal static void LoopbackRemoteCall(object? caller, string name, object?[] args)
    {
        ThrowNativeError(LoopbackRemoteCallInternal(BoundBackend, caller, name, args));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? LoopbackRemoteCallInternal(IntPtr backend, object? caller, string name,
                                                             object?[] args);

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal static T GetSettingValue<T>(int settingId)
        where T : unmanaged
    {
        T value = default;
        ThrowNativeError(
            GetSettingValueInternal(BoundBackend, settingId, ref Unsafe.As<T, byte>(ref value), Unsafe.SizeOf<T>()));
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? GetSettingValueInternal(IntPtr backend, int settingId, ref byte value, int size);

    internal static bool GetSettingBool(string name)
    {
        string? error;
        int value = GetSettingBoolRaw(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value != 0;
    }

    internal static void SetSettingBool(string name, bool value)
    {
        ThrowNativeError(SetSettingBoolRaw(BoundBackend, name, value ? 1 : 0));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int GetSettingBoolRaw(IntPtr backend, string name, out string? error);

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingBoolRaw(IntPtr backend, string name, int value);

    internal static int GetSettingInt(string name)
    {
        string? error;
        int value = GetSettingIntInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern int GetSettingIntInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingInt(string name, int value)
    {
        ThrowNativeError(SetSettingIntInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingIntInternal(IntPtr backend, string name, int value);

    internal static uint GetSettingUInt(string name)
    {
        string? error;
        uint value = GetSettingUIntInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern uint GetSettingUIntInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingUInt(string name, uint value)
    {
        ThrowNativeError(SetSettingUIntInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingUIntInternal(IntPtr backend, string name, uint value);

    internal static long GetSettingLong(string name)
    {
        string? error;
        long value = GetSettingLongInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern long GetSettingLongInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingLong(string name, long value)
    {
        ThrowNativeError(SetSettingLongInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingLongInternal(IntPtr backend, string name, long value);

    internal static ulong GetSettingULong(string name)
    {
        string? error;
        ulong value = GetSettingULongInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern ulong GetSettingULongInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingULong(string name, ulong value)
    {
        ThrowNativeError(SetSettingULongInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingULongInternal(IntPtr backend, string name, ulong value);

    internal static float GetSettingFloat(string name)
    {
        string? error;
        float value = GetSettingFloatInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern float GetSettingFloatInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingFloat(string name, float value)
    {
        ThrowNativeError(SetSettingFloatInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingFloatInternal(IntPtr backend, string name, float value);

    internal static double GetSettingDouble(string name)
    {
        string? error;
        double value = GetSettingDoubleInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern double GetSettingDoubleInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingDouble(string name, double value)
    {
        ThrowNativeError(SetSettingDoubleInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingDoubleInternal(IntPtr backend, string name, double value);

    internal static string GetSettingString(string name)
    {
        string? error;
        string value = GetSettingStringInternal(BoundBackend, name, out error);
        ThrowNativeError(error);
        return value;
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string GetSettingStringInternal(IntPtr backend, string name, out string? error);

    internal static void SetSettingString(string name, string value)
    {
        ThrowNativeError(SetSettingStringInternal(BoundBackend, name, value));
    }

    [MethodImpl(MethodImplOptions.InternalCall)]
    private static extern string? SetSettingStringInternal(IntPtr backend, string name, string value);

    private static readonly char[] SettingListSeparators = new char[] { ' ', '\t', '\r', '\n' };

    private static List<T> ParseSettingList<T>(string value, Func<string, T> parse)
    {
        List<T> result = new List<T>();

        if (string.IsNullOrWhiteSpace(value)) {
            return result;
        }

        foreach (string part in value.Split(SettingListSeparators, StringSplitOptions.RemoveEmptyEntries)) {
            result.Add(parse(part));
        }

        return result;
    }

    private static string JoinSettingList<T>(IEnumerable<T> values, Func<T, string> format)
    {
        if (values == null) {
            return string.Empty;
        }

        List<string> parts = new List<string>();

        foreach (T value in values) {
            parts.Add(format(value));
        }

        return string.Join(" ", parts);
    }

    private static bool ParseSettingBool(string value)
    {
        if (int.TryParse(value, out int intValue)) {
            return intValue != 0;
        }

        return bool.Parse(value);
    }

    internal static List<bool> GetSettingBoolList(string name) => ParseSettingList(GetSettingString(name),
                                                                                   ParseSettingBool);

    internal static void SetSettingBoolList(string name, List<bool> value) =>
        SetSettingString(name, JoinSettingList(value, item => item ? "True" : "False"));

    internal static List<sbyte> GetSettingSByteList(string name) => ParseSettingList(
        GetSettingString(name), item => sbyte.Parse(item, System.Globalization.NumberStyles.Integer,
                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingSByteList(string name, List<sbyte> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<byte> GetSettingByteList(string name) =>
        ParseSettingList(GetSettingString(name), item => byte.Parse(item, System.Globalization.NumberStyles.Integer,
                                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingByteList(string name, List<byte> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<short> GetSettingShortList(string name) => ParseSettingList(
        GetSettingString(name), item => short.Parse(item, System.Globalization.NumberStyles.Integer,
                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingShortList(string name, List<short> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<ushort> GetSettingUShortList(string name) => ParseSettingList(
        GetSettingString(name), item => ushort.Parse(item, System.Globalization.NumberStyles.Integer,
                                                     System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingUShortList(string name, List<ushort> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<int> GetSettingIntList(string name) =>
        ParseSettingList(GetSettingString(name), item => int.Parse(item, System.Globalization.NumberStyles.Integer,
                                                                   System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingIntList(string name, List<int> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<uint> GetSettingUIntList(string name) =>
        ParseSettingList(GetSettingString(name), item => uint.Parse(item, System.Globalization.NumberStyles.Integer,
                                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingUIntList(string name, List<uint> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<long> GetSettingLongList(string name) =>
        ParseSettingList(GetSettingString(name), item => long.Parse(item, System.Globalization.NumberStyles.Integer,
                                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingLongList(string name, List<long> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<ulong> GetSettingULongList(string name) => ParseSettingList(
        GetSettingString(name), item => ulong.Parse(item, System.Globalization.NumberStyles.Integer,
                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingULongList(string name, List<ulong> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<float> GetSettingFloatList(string name) => ParseSettingList(
        GetSettingString(name), item => float.Parse(item, System.Globalization.NumberStyles.Float,
                                                    System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingFloatList(string name, List<float> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<double> GetSettingDoubleList(string name) => ParseSettingList(
        GetSettingString(name), item => double.Parse(item, System.Globalization.NumberStyles.Float,
                                                     System.Globalization.CultureInfo.InvariantCulture));

    internal static void SetSettingDoubleList(string name, List<double> value) => SetSettingString(
        name, JoinSettingList(value, item => item.ToString(System.Globalization.CultureInfo.InvariantCulture)));

    internal static List<string> GetSettingStringList(string name) => ParseSettingList(GetSettingString(name),
                                                                                       item => item);

    internal static void SetSettingStringList(string name, List<string> value) =>
        SetSettingString(name, JoinSettingList(value, item => item ?? string.Empty));
}
