namespace FOnline;

using System;
using System.Collections.Generic;
using System.Reflection;
using System.Threading.Tasks;

// Shared helper for the managed backend: register every static method tagged with a given marker attribute as a
// global script function in the engine's cross-backend registry (Native.RegisterGlobalScriptFunc ->
// ScriptSystem::FindFunc), under its `Module::Func` name and carrying the marker so HasAttribute(attributeName)
// holds. This is how managed mirrors AngelScript functions that the engine resolves by name, e.g. the init script an
// entity names in its InitScript property. Engine marker attributes register from Initializator.InitializeEarly
// because the bake checks authored names in an engine that never runs [ModuleInit]; project extensions call
// RegisterAttributedScriptFuncs with their own attribute type + marker name
public static class ScriptFuncRegistration
{
    // Engine-owned marker attributes resolved by name through the cross-backend registry
    internal static void RegisterEngineAttributeFuncs()
    {
        RegisterAttributedScriptFuncs(typeof(ItemInitAttribute), "ItemInit");
        RegisterAttributedScriptFuncs(typeof(CritterInitAttribute), "CritterInit");
        RegisterAttributedScriptFuncs(typeof(MapInitAttribute), "MapInit");
        RegisterAttributedScriptFuncs(typeof(LocationInitAttribute), "LocationInit");
        RegisterAttributedScriptFuncs(typeof(TimeEventAttribute), "TimeEvent");
        RegisterAttributedScriptFuncs(typeof(CallableFromNativeAttribute), "CallableFromNative");
    }

    // Action<...> and Func<...> by parameter count. Building them here rather than with System.Linq.Expressions keeps
    // that assembly and Reflection.Emit out of every runtime payload
    private static readonly Type[] ActionTypes = {
        typeof(Action),
        typeof(Action<>),
        typeof(Action<, >),
        typeof(Action<,, >),
        typeof(Action<,,, >),
        typeof(Action<,,,, >),
        typeof(Action<,,,,, >),
        typeof(Action<,,,,,, >),
        typeof(Action<,,,,,,, >),
        typeof(Action<,,,,,,,, >),
        typeof(Action<,,,,,,,,, >),
        typeof(Action<,,,,,,,,,, >),
        typeof(Action<,,,,,,,,,,, >),
        typeof(Action<,,,,,,,,,,,, >),
        typeof(Action<,,,,,,,,,,,,, >),
        typeof(Action<,,,,,,,,,,,,,, >),
        typeof(Action<,,,,,,,,,,,,,,, >),
    };
    private static readonly Type[] FuncTypes = {
        typeof(Func<>),
        typeof(Func<, >),
        typeof(Func<,, >),
        typeof(Func<,,, >),
        typeof(Func<,,,, >),
        typeof(Func<,,,,, >),
        typeof(Func<,,,,,, >),
        typeof(Func<,,,,,,, >),
        typeof(Func<,,,,,,,, >),
        typeof(Func<,,,,,,,,, >),
        typeof(Func<,,,,,,,,,, >),
        typeof(Func<,,,,,,,,,,, >),
        typeof(Func<,,,,,,,,,,,, >),
        typeof(Func<,,,,,,,,,,,,, >),
        typeof(Func<,,,,,,,,,,,,,, >),
        typeof(Func<,,,,,,,,,,,,,,, >),
        typeof(Func<,,,,,,,,,,,,,,,, >),
    };

    internal static Type MakeActionType(Type[] parameterTypes)
    {
        if (parameterTypes.Length >= ActionTypes.Length) {
            throw new NotSupportedException("Managed script function has more parameters than a delegate can carry: " +
                                            parameterTypes.Length);
        }

        return parameterTypes.Length == 0 ? ActionTypes[0]
                                          : ActionTypes[parameterTypes.Length].MakeGenericType(parameterTypes);
    }

    internal static Type MakeFuncType(Type[] parameterTypes, Type returnType)
    {
        if (parameterTypes.Length >= FuncTypes.Length) {
            throw new NotSupportedException("Managed script function has more parameters than a delegate can carry: " +
                                            parameterTypes.Length);
        }

        Type[] typeArguments = new Type[parameterTypes.Length + 1];
        Array.Copy(parameterTypes, typeArguments, parameterTypes.Length);
        typeArguments[parameterTypes.Length] = returnType;
        return FuncTypes[parameterTypes.Length].MakeGenericType(typeArguments);
    }

    // Answers with the registered functions under their registry names: a caller that keeps them can run one through
    // ScriptFunc.InvokeEntry without a lookup by name
    public static List<(string Name, Delegate Func)> RegisterAttributedScriptFuncs(Type attributeType,
                                                                                   string attributeName)
    {
        Assembly assembly = typeof(ScriptFuncRegistration).Assembly;
        List<(string Name, Delegate Func)> registered = new List<(string Name, Delegate Func)>();

        foreach (Type type in ScriptTypes.GetAll(assembly)) {
            foreach (MethodInfo method in type.GetMethods(BindingFlags.Static | BindingFlags.Public |
                                                          BindingFlags.NonPublic | BindingFlags.DeclaredOnly)) {
                if (Attribute.GetCustomAttribute(method, attributeType) != null) {
                    string fullName = type.Name + "::" + method.Name;
                    Delegate? func = RegisterFunc(fullName, method, attributeName);

                    if (func != null) {
                        registered.Add((fullName, func));
                    }
                }
            }
        }

        return registered;
    }

    // A by-ref parameter is an out-argument the caller reads back, spelled `T&` by the engine. The registry admits one
    // shape, (Critter, Critter, ref string) returning void or int, written out because Action<>/Func<> cannot carry a `ref`
    public delegate void RefStringAction(Critter cr, Critter npc, ref string value);

    public delegate int RefStringFunc(Critter cr, Critter npc, ref string value);

    private static Delegate? RegisterFunc(string fullName, MethodInfo method, string attributeName)
    {
        ParameterInfo[] parameters = method.GetParameters();
        string[] paramTypeNames = new string[parameters.Length];
        Type[] delegateParamTypes = new Type[parameters.Length];
        bool hasByRef = false;

        for (int i = 0; i < parameters.Length; i++) {
            Type parameterType = parameters[i].ParameterType;

            if (parameterType.IsByRef) {
                hasByRef = true;
                paramTypeNames[i] = EngineTypeName(parameterType.GetElementType()!) + "&";
            }
            else {
                paramTypeNames[i] = EngineTypeName(parameterType);
            }

            delegateParamTypes[i] = parameterType;
        }

        string returnTypeName = EngineTypeName(GetRegisteredReturnType(method.ReturnType));

        // Build a matching Action<...>/Func<...> delegate type so the static method can be wrapped as a Delegate
        // and invoked later via Native.InvokeCallback (DynamicInvoke).
        Type? delegateType = hasByRef                          ? ResolveByRefDelegateType(method, delegateParamTypes)
                           : method.ReturnType == typeof(void) ? MakeActionType(delegateParamTypes)
                                                               : MakeFuncType(delegateParamTypes, method.ReturnType);

        if (delegateType == null) {
            Game.Log($"Managed script func '{fullName}' has an unsupported by-ref signature; skipping registration");
            return null;
        }

        Delegate handler = Delegate.CreateDelegate(delegateType, method);

        Native.RegisterGlobalScriptFunc(fullName, attributeName, paramTypeNames, returnTypeName, handler);
        return handler;
    }

    private static Type? ResolveByRefDelegateType(MethodInfo method, Type[] delegateParamTypes)
    {
        if (delegateParamTypes.Length != 3 || delegateParamTypes[0] != typeof(Critter) ||
            delegateParamTypes[1] != typeof(Critter) || delegateParamTypes[2] != typeof(string).MakeByRefType()) {
            return null;
        }

        if (method.ReturnType == typeof(void)) {
            return typeof(RefStringAction);
        }

        return method.ReturnType == typeof(int) ? typeof(RefStringFunc) : null;
    }

    private static Type GetRegisteredReturnType(Type returnType)
    {
        if (returnType == typeof(Task)) {
            return typeof(void);
        }

        if (returnType.IsGenericType && returnType.GetGenericTypeDefinition() == typeof(Task<>)) {
            return returnType.GetGenericArguments()[0];
        }

        return returnType;
    }

    // Map a C# parameter/return type to the engine base-type name the metadata uses (see AngelScriptCall.cpp
    // resolve_type). Entity wrappers and value structs are named after the engine type, so their simple name is
    // used directly
    public static string EngineTypeName(Type type)
    {
        if (type == typeof(void)) {
            return "void";
        }

        if (type == typeof(bool)) {
            return "bool";
        }

        if (type == typeof(sbyte)) {
            return "int8";
        }

        if (type == typeof(byte)) {
            return "uint8";
        }

        if (type == typeof(short)) {
            return "int16";
        }

        if (type == typeof(ushort)) {
            return "uint16";
        }

        if (type == typeof(int)) {
            return "int32";
        }

        if (type == typeof(uint)) {
            return "uint32";
        }

        if (type == typeof(long)) {
            return "int64";
        }

        if (type == typeof(ulong)) {
            return "uint64";
        }

        if (type == typeof(float)) {
            return "float32";
        }

        if (type == typeof(double)) {
            return "float64";
        }

        if (type == typeof(string)) {
            return "string";
        }

        if (type == typeof(any)) {
            return "any";
        }

        // Nothing in the engine is an untyped object; a script func that takes whatever the caller passes takes `any`
        if (type == typeof(object)) {
            throw new NotSupportedException("Managed script signature uses object, which no engine type maps to; " +
                                            "declare metadata any as FOnline.any");
        }

        // Collections map to the engine array type name "element[]" so the registered signature matches the
        // FindFunc<...> an AngelScript array arg produces (the engine builds an Array ComplexTypeDesc for it).
        // Covers List<T> (the managed idiom) and T[]; the engine marshals both ends as the same array
        if (type.IsArray) {
            return EngineTypeName(type.GetElementType()!) + "[]";
        }

        if (type.IsGenericType && type.GetGenericTypeDefinition() == typeof(System.Collections.Generic.List<>)) {
            return EngineTypeName(type.GetGenericArguments()[0]) + "[]";
        }

        if (type.IsGenericType &&
            type.GetGenericTypeDefinition() == typeof(System.Collections.Generic.Dictionary<, >)) {
            Type[] arguments = type.GetGenericArguments();
            return EngineTypeName(arguments[0]) + "=>" + EngineTypeName(arguments[1]);
        }
        if (type.IsGenericType) {
            throw new NotSupportedException("Managed script signature has an unsupported generic type: " + type);
        }

        return type.Name;
    }
}
