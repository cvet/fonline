namespace FOnline;

using System;
using System.Reflection;

// The types of a script assembly that carry script code. The compiler keeps literals and array data in types of its
// own, one per literal moved to the data section, and touching such a type decodes a string nobody asked for
internal static class ScriptTypes
{
    private const string LiteralStorageName = "<PrivateImplementationDetails>";

    internal static Type[] GetAll(Assembly assembly)
    {
        return Array.FindAll(assembly.GetTypes(), type => !IsLiteralStorage(type));
    }

    internal static bool IsLiteralStorage(Type type)
    {
        Type top = type;

        while (top.DeclaringType is Type declaringType) {
            top = declaringType;
        }

        return top.Name.StartsWith(LiteralStorageName, StringComparison.Ordinal);
    }
}
