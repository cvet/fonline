namespace FOnline.Analyzers.Tests;

using System;
using System.Collections.Generic;
using System.Collections.Immutable;
using System.Linq;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.Diagnostics;

// Self-tests for the managed script analyzers. Each case compiles a snippet against a minimal stand-in for
// the pieces of the script surface the analyzer reasons about, runs the analyzer over it, and compares the
// reported diagnostic ids against the expectation
internal static class Program
{
    // The analyzer resolves the attributes, FOnline.Entity and the engine-owned FOnline.Sync by metadata
    // name, so a small stand-in keeps the tests independent of the real CoreScripts build
    private const string Preamble = @"
namespace FOnline
{
    [System.Flags]
    public enum CoverReach { None = 0, Parent = 1, Ancestors = 2, DestroyGraph = 4 }

    [System.AttributeUsage(System.AttributeTargets.Parameter | System.AttributeTargets.Method)]
    public sealed class RequiresCoverAttribute : System.Attribute
    {
        public RequiresCoverAttribute(CoverReach reach = CoverReach.None) { Reach = reach; }
        public CoverReach Reach { get; private set; }
    }


    [System.AttributeUsage(System.AttributeTargets.Parameter | System.AttributeTargets.ReturnValue)]
    public sealed class ProvidesCoverAttribute : System.Attribute
    {
        public ProvidesCoverAttribute(CoverReach reach = CoverReach.None) { Reach = reach; }
        public CoverReach Reach { get; private set; }
    }

    // Whether a marker begins an execution context is declared on the marker's own class, by whoever owns it
    [System.AttributeUsage(System.AttributeTargets.Class)]
    public sealed class EntryPointMarkerAttribute : System.Attribute { }

    [EntryPointMarker]
    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class EventAttribute : System.Attribute { }

    // The baker puts this on the base and overrides it on the generated prototype/static classes; the analyzer
    // reads the override rather than a list of type names
    public class Entity
    {
        public virtual bool IsAlwaysCovered { get { return false; } }
    }
    [System.AttributeUsage(System.AttributeTargets.ReturnValue)]
    public sealed class ReturnsParentAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class AcquiresCoverAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.Parameter)]
    public sealed class PassesCoverAttribute : System.Attribute { }

    public enum CoverEffectKind
    {
        Replace,
        Extend,
        Restore,
        Snapshot,
        Release,
    }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class CoverEffectAttribute : System.Attribute
    {
        public CoverEffectAttribute(CoverEffectKind effect) { Effect = effect; }

        public CoverEffectKind Effect { get; }
    }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class CoverPrimitiveAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class CoverProbeAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class SingletonLockAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class CoversOnlyArgumentsAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class CallableByNameAttribute : System.Attribute { }

    [System.AttributeUsage(System.AttributeTargets.ReturnValue)]
    public sealed class ReturnsAncestorAttribute : System.Attribute { }

    public class Player : Entity
    {
        [RequiresCover]
        public void SendSession() { }

        [return: ProvidesCover]
        public Critter? GetControlledCritter() { return null; }
    }

    public class Critter : Entity
    {
        [RequiresCover]
        public void SendGroupInfo() { }

        public void Untracked() { }

        [return: ReturnsParent]
        public Map? GetMap() { return null; }

        [return: ProvidesCover]
        public Player? GetPlayer() { return null; }

        [return: ProvidesCover]
        public System.Collections.Generic.List<Item> GetItems() { return null; }
    }
    public class Map : Entity
    {
        [RequiresCover]
        public void Touch() { }

        [return: ReturnsParent]
        public Location GetLocation() { return null; }

        [return: ProvidesCover]
        public System.Collections.Generic.List<Critter> GetCritters() { return null; }
    }
    public class Location : Entity { }

    // Item methods are declared once on the shared base and inherited by both, which is what makes the
    // static side worth modelling explicitly
    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class PreservesCoverAttribute : System.Attribute
    {
    }

    public class AbstractItem : Entity
    {
        [RequiresCover]
        public int GetCount() { return 0; }

        public void Give([RequiresCover] Critter cr) { }

        public static void Compare([RequiresCover] AbstractItem other) { }
    }

    public class Item : AbstractItem
    {
        [return: ReturnsAncestor]
        public Map? GetMap() { return null; }
    }
    public class StaticItem : AbstractItem
    {
        public override bool IsAlwaysCovered { get { return true; } }
    }
    public class ProtoItem : AbstractItem
    {
        public override bool IsAlwaysCovered { get { return true; } }
    }

    public class ProtoCritter : Critter
    {
        public override bool IsAlwaysCovered { get { return true; } }
    }

    // Stands in for the engine exports that hand back a covered set, such as Map.GetCrittersInRadius: the
    // acquisition covered the map, and the map's cover reaches the critters on it
    public static class Roster
    {
        [return: ProvidesCover]
        public static System.Collections.Generic.List<Critter> Nearby(Map map) { return null; }
    }

    public static partial class Sync
    {
        [CoverEffect(CoverEffectKind.Extend)]
        public static System.Threading.Tasks.Task<bool> Widen(Entity entity) { return System.Threading.Tasks.Task.FromResult(true); }
        [CoverEffect(CoverEffectKind.Extend)]
        public static System.Threading.Tasks.Task<bool> Widen(System.Collections.Generic.List<Entity> entities) { return System.Threading.Tasks.Task.FromResult(true); }
        [CoverEffect(CoverEffectKind.Replace)]
        public static bool Lock(Entity entity) { return true; }
        [CoverEffect(CoverEffectKind.Extend)]
        public static bool WidenCritterWithMap(Critter cr) { return true; }
        [CoverProbe]
        public static bool IsCovered(Entity entity) { return true; }
        [CoverEffect(CoverEffectKind.Replace)]
        public static System.Threading.Tasks.Task<bool> LockAsync(Entity entity) { return System.Threading.Tasks.Task.FromResult(true); }
        [CoverEffect(CoverEffectKind.Snapshot)]
        public static System.Collections.Generic.List<Entity> Snapshot() { return new System.Collections.Generic.List<Entity>(); }
        [CoverEffect(CoverEffectKind.Restore)]
        public static System.Threading.Tasks.Task<bool> Restore(System.Collections.Generic.List<Entity> entities) { return System.Threading.Tasks.Task.FromResult(true); }
        // The exit-restore a cover-neutral helper ends on: the caller's snapshot plus the entities the helper
        // itself wants held
        [CoverEffect(CoverEffectKind.Restore)]
        public static System.Threading.Tasks.Task RestoreCallerCover(System.Collections.Generic.List<Entity> snapshot, Entity first, Entity second) { return System.Threading.Tasks.Task.CompletedTask; }
        [CoverEffect(CoverEffectKind.Release)]
        public static void Release() { }
        // An acquisition whose name says nothing, and a name that says everything with no declaration behind it
        [CoverEffect(CoverEffectKind.Extend)]
        public static System.Threading.Tasks.Task<bool> Grab(Entity entity) { return System.Threading.Tasks.Task.FromResult(true); }
        public static System.Threading.Tasks.Task<bool> WidenLookalike(Entity entity) { return System.Threading.Tasks.Task.FromResult(true); }

        // Widenings that cover exactly what their parameters declare, one of them with each item's holder
        [CoverEffect(CoverEffectKind.Extend)]
        [PreservesCover]
        [CoversOnlyArguments]
        public static System.Threading.Tasks.Task<bool> WidenNamed([ProvidesCover] Entity entity) { return System.Threading.Tasks.Task.FromResult(true); }
        [CoverEffect(CoverEffectKind.Extend)]
        [PreservesCover]
        [CoversOnlyArguments]
        public static System.Threading.Tasks.Task<bool> WidenNamedSet([ProvidesCover] System.Collections.Generic.List<Entity> entities) { return System.Threading.Tasks.Task.FromResult(true); }
        [CoverEffect(CoverEffectKind.Extend)]
        [PreservesCover]
        [CoversOnlyArguments]
        public static System.Threading.Tasks.Task<bool> WidenItemForDestroy([ProvidesCover] System.Collections.Generic.List<Entity> roots, [ProvidesCover(CoverReach.Parent)] Item item) { return System.Threading.Tasks.Task.FromResult(true); }
        [CoverEffect(CoverEffectKind.Extend)]
        [PreservesCover]
        [CoversOnlyArguments]
        public static System.Threading.Tasks.Task<bool> WidenWithHolder([ProvidesCover(CoverReach.Parent)] Critter cr) { return System.Threading.Tasks.Task.FromResult(true); }
    }

    public static class Game
    {
        [CoverProbe]
        public static bool IsEntityLocked(Entity entity) { return true; }
        public static bool TrySyncEntity(int id) { return true; }
        [CoverPrimitive]
        public static void Sync(Entity entity) { }

        // The singleton bucket lock, reserved for the GameLock scope below
        [SingletonLock]
        public static void Lock() { }
        [SingletonLock]
        public static void Unlock() { }

        // The rest of the surface, which shares the type but takes entities as ordinary arguments
        public static bool CallStaticItemFunction(Critter? cr, StaticItem staticItem, Item? usedItem, string param) { return true; }
    }

    // The scope that owns the raw pair; its own calls are the implementation
    public readonly ref struct GameLock
    {
        public static GameLock Acquire() { Game.Lock(); return new GameLock(); }
        public void Dispose() { Game.Unlock(); }
    }
}

namespace LastFrontier
{
    using FOnline;

    // A same-named project type must NOT be able to discharge an engine cover obligation
    public static class Sync2
    {
        public static bool Lock(Entity entity) { return true; }
    }
}
";

    private static int Main()
    {
        var failures = new List<string>();

        CheckConditionalCycles(failures);

        Check(failures, "annotation on an entity parameter is silent", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }
    }
}");

        Check(failures, "reach flags on an entity parameter are silent", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover(CoverReach.Parent | CoverReach.Ancestors)] Critter cr) { }
    }
}");

        Check(failures, "a collection of entities carries the contract element-wise", @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        public static void Reads([RequiresCover] List<Critter> crs) { }
    }
}");

        Check(failures,
              "annotation on a non-entity is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] int hp) { }
    }
}",
              "FOSYNC001");

        Check(failures,
              "ProvidesCover on a non-entity return is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover]
        public static int Make() { return 0; }
    }
}",
              "FOSYNC001");

        Check(failures,
              "undischarged call is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Caller(Critter cr) { Reads(cr); }
    }
}",
              "FOSYNC002");

        // Nothing to cover: an explicit null, a default, and an omitted optional entity parameter
        Check(failures, "a null or omitted entity argument owes no cover", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(int value, [RequiresCover] Critter? cr = null) { }

        public static void Caller()
        {
            Reads(1, null);
            Reads(2, default);
            Reads(3);
        }
    }
}");

        // Renaming the export is what a list of method names in the analyzer cannot survive: the rule would go
        // quiet and nothing downstream would report the silence. The marker travels with the declaration
        CheckWithPreamble(
            failures,
            "the raw primitive is recognised after a rename, because the marker travels with it",
            Preamble.Replace("public static void Sync(Entity entity)", "public static void Grip(Entity entity)"),
            @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Work(Critter cr)
        {
            Game.Grip(cr);
        }
    }
}",
            "FOSYNC005");

        // The other half of the same fact: a method that merely wears the old name declares nothing and is
        // ordinary code
        CheckWithPreamble(failures,
                          "a method that only wears the primitive's name is not the primitive",
                          Preamble.Replace("[CoverPrimitive]", ""),
                          @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Work(Critter cr)
        {
            Game.Sync(cr);
        }
    }
}");

        // A target whose `Sync` has no acquisition helpers (the client and mapper builds) owes nothing
        CheckWithPreamble(failures,
                          "no acquisition helpers means no obligation",
                          Preamble.Replace("[CoverEffect(CoverEffectKind.Replace)]", "")
                              .Replace("[CoverEffect(CoverEffectKind.Extend)]", "")
                              .Replace("[CoverEffect(CoverEffectKind.Restore)]", ""),
                          @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Caller(Critter cr) { Reads(cr); }
    }
}");

        // Upward accessors: the receiver's own cover does not reach its parent, declared reach does
        Check(failures,
              "a parent reached through declared reach is covered, one step past it is not",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover(CoverReach.Parent)]
        public static Critter WithMap() { return null; }

        [return: ProvidesCover]
        public static Critter Alone() { return null; }

        public static void NeedsMap([RequiresCover] Map? map) { }
        public static void NeedsLocation([RequiresCover] Location loc) { }

        public static void Caller()
        {
            Critter cr = WithMap();
            NeedsMap(cr.GetMap());
            Map? map = cr.GetMap();
            NeedsMap(map);
            NeedsLocation(map.GetLocation());
            NeedsMap(Alone().GetMap());
        }
    }
}",
              "FOSYNC002",
              "FOSYNC002");

        Check(failures,
              "ancestors reach covers the whole chain, including an ancestor accessor",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover(CoverReach.Ancestors)]
        public static Critter WithChain() { return null; }

        [return: ProvidesCover(CoverReach.Parent)]
        public static Item HeldItem() { return null; }

        [return: ProvidesCover(CoverReach.Ancestors)]
        public static Item HeldItemWithChain() { return null; }

        public static void NeedsMap([RequiresCover] Map? map) { }
        public static void NeedsLocation([RequiresCover] Location loc) { }

        public static void Caller()
        {
            Critter cr = WithChain();
            NeedsLocation(cr.GetMap().GetLocation());
            NeedsMap(HeldItemWithChain().GetMap());
            NeedsMap(HeldItem().GetMap());
        }
    }
}",
              "FOSYNC002");

        Check(failures,
              "a value handed to a providing parameter carries that parameter's reach",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static bool WidenWithMap([ProvidesCover(CoverReach.Parent)] Critter cr) { return true; }
        public static bool Widen([ProvidesCover] Critter cr) { return true; }

        public static void NeedsMap([RequiresCover] Map? map) { }

        public static void Reached(Critter cr)
        {
            if (WidenWithMap(cr)) { NeedsMap(cr.GetMap()); }
        }

        public static void NotReached(Critter cr)
        {
            Critter other = cr;
            if (Widen(other)) { NeedsMap(other.GetMap()); }
        }
    }
}",
              "FOSYNC002");

        Check(failures,
              "a deconstructed entity carries the cover its provider declares",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover]
        public static (Critter? Found, bool Loaded) Resolve() { return (null, false); }

        public static (Critter? Found, bool Loaded) Guess() { return (null, false); }

        public static void Reads([RequiresCover] Critter? cr) { }

        public static void Caller()
        {
            (Critter? resolved, bool loaded) = Resolve();
            Reads(resolved);
            var (guessed, _) = Guess();
            Reads(guessed);
        }
    }
}",
              "FOSYNC002");

        Check(failures,
              "a choice between provided values keeps the reach every branch shares",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover(CoverReach.Parent)]
        public static Critter WithMap() { return null; }

        [return: ProvidesCover]
        public static Critter Alone() { return null; }

        public static Critter Unknown() { return null; }

        public static void NeedsCritter([RequiresCover] Critter? cr) { }
        public static void NeedsMap([RequiresCover] Map? map) { }

        public static void Caller(bool ok)
        {
            Critter? maybe = ok ? (WithMap()) : null;
            NeedsMap(maybe.GetMap());
            Critter either = ok ? WithMap() : Alone();
            NeedsCritter(either);
            NeedsMap(either.GetMap());
            NeedsCritter(ok ? Unknown() : null);
        }
    }
}",
              "FOSYNC002",
              "FOSYNC002");

        Check(failures,
              "a pass-through returns its argument's cover and reach",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover(CoverReach.Parent)]
        public static Critter? WithMap() { return null; }

        public static Critter? Unknown() { return null; }

        public static T Check<T>([PassesCover] T? value, string message) where T : class { return value; }
        public static T Plain<T>(T? value, string message) where T : class { return value; }

        public static void NeedsCritter([RequiresCover] Critter? cr) { }
        public static void NeedsMap([RequiresCover] Map? map) { }

        public static void Caller()
        {
            Critter cr = Check(WithMap(), ""covered"");
            NeedsMap(cr.GetMap());
            NeedsCritter(Check(Unknown(), ""uncovered""));
            NeedsCritter(Plain(WithMap(), ""no pass-through""));
        }
    }
}",
              "FOSYNC002",
              "FOSYNC002");

        Check(failures,
              "a helper declared as an acquisition discharges the obligation like Sync itself",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [AcquiresCover]
        public static bool CoverMembers() { return true; }

        public static bool NotAnAcquisition() { return true; }

        public static void Reads([RequiresCover] Critter cr) { }

        public static void Declared(Critter cr)
        {
            if (CoverMembers()) { Reads(cr); }
        }

        public static void Undeclared(Critter cr)
        {
            if (NotAnAcquisition()) { Reads(cr); }
        }
    }
}",
              "FOSYNC002");

        Check(failures, "acquiring cover discharges the obligation", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Caller(Critter cr)
        {
            if (!Sync.Lock(cr)) {
                return;
            }

            Reads(cr);
        }
    }
}");

        Check(failures, "propagating the obligation discharges it", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Caller([RequiresCover] Critter cr) { Reads(cr); }
    }
}");

        Check(failures, "a ProvidesCover return discharges through a local", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        [return: ProvidesCover(CoverReach.Parent)]
        public static Critter Spawn() { return null!; }

        public static void Caller()
        {
            Critter spawned = Spawn();
            Reads(spawned);
        }
    }
}");

        Check(failures, "a ProvidesCover call discharges inline", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        [return: ProvidesCover]
        public static Critter Spawn() { return null!; }

        public static void Caller() { Reads(Spawn()); }
    }
}");

        Check(failures,
              "an unprovided local is still reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static Critter Make() { return null!; }

        public static void Caller()
        {
            Critter made = Make();
            Reads(made);
        }
    }
}",
              "FOSYNC002");

        Check(failures,
              "only the demanding argument is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr, Critter other) { }

        public static void Caller(Critter a, Critter b) { Reads(a, b); }
    }
}",
              "FOSYNC002");

        Check(failures,
              "each demanding argument is reported separately",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr, [RequiresCover] Critter killer) { }

        public static void Caller(Critter a, Critter b) { Reads(a, b); }
    }
}",
              "FOSYNC002",
              "FOSYNC002");

        Check(failures,
              "a look-alike project type does not discharge",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Caller(Critter cr)
        {
            Sync2.Lock(cr);
            Reads(cr);
        }
    }
}",
              "FOSYNC002");

        Check(failures, "an unannotated callee is not policed", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(Critter cr) { }

        public static void Caller(Critter cr) { Reads(cr); }
    }
}");

        Check(failures,
              "a non-entry caller with the same shape is still reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void PlainHelper(Critter cr) { Reads(cr); }
    }
}",
              "FOSYNC002");

        Check(failures, "a ProvidesCover parameter discharges that argument", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Establish([ProvidesCover] Critter cr) { }

        public static void Caller(Critter cr)
        {
            Establish(cr);
            Reads(cr);
        }
    }
}");

        Check(failures, "an awaited ProvidesCover return discharges through a local", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        [return: ProvidesCover]
        public static Task<Critter> SpawnAsync() { return null!; }

        public static async Task Caller()
        {
            Critter spawned = await SpawnAsync();
            Reads(spawned);
        }
    }
}");

        Check(failures,
              "a ProvidesCover call on a different value does not discharge",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        public static void Establish([ProvidesCover] Critter cr) { }

        public static void Caller(Critter a, Critter b)
        {
            Establish(b);
            Reads(a);
        }
    }
}",
              "FOSYNC002");

        Check(failures,
              "an entry point must declare the cover the engine gives it",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [Event]
        public static void OnSomething(Critter cr) { }
    }
}",
              "FOSYNC003");

        // An embedding project's own dispatcher markers are entry points because they SAY so, not because the
        // engine analyzer knows the project's namespace -- and a marker that merely wears an entry-point name
        // declares nothing
        Check(failures,
              "a project marker declared as an entry point is one",
              @"
namespace LastFrontier
{
    using FOnline;

    [EntryPointMarker]
    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class DialogDemandAttribute : System.Attribute { }

    public static class Probe
    {
        [DialogDemand]
        public static bool Demand(Critter cr) { return true; }
    }
}",
              "FOSYNC003");

        Check(failures, "a marker that only wears an entry-point name is not one", @"
namespace LastFrontier
{
    using FOnline;

    [System.AttributeUsage(System.AttributeTargets.Method)]
    public sealed class DialogResultAttribute : System.Attribute { }

    public static class Probe
    {
        [DialogResult]
        public static void Result(Critter cr) { }
    }
}");

        Check(failures,
              "probing whether cover is held is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(Critter cr)
        {
            if (Sync.IsCovered(cr)) { }
        }
    }
}",
              "FOSYNC004");

        Check(failures,
              "the engine probe is reported the same way",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(Critter cr)
        {
            if (Game.IsEntityLocked(cr)) { }
        }
    }
}",
              "FOSYNC004");

        Check(failures,
              "a raw cover primitive outside Sync is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(Critter cr) { Game.Sync(cr); }
    }
}",
              "FOSYNC005");

        Check(failures,
              "the raw singleton lock pair outside GameLock is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads()
        {
            Game.Lock();
            Game.Unlock();
        }
    }
}",
              "FOSYNC005",
              "FOSYNC005");

        Check(failures, "Sync itself may probe and use the primitives", @"
namespace FOnline
{
    public static partial class Sync
    {
        [CoverEffect(CoverEffectKind.Replace)]
        public static void Helper(Critter cr)
        {
            if (IsCovered(cr)) { }
            Game.Sync(cr);
        }
    }
}");

        Check(failures, "resolving an id to a live entity is not a raw primitive", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Work(int playerId)
        {
            if (!Game.TrySyncEntity(playerId)) { }
        }
    }
}");

        // FOSYNC009 -- the value-aware half: cover that an await released and nothing took back
        Check(failures,
              "a value used after an await with no re-proof is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Run([RequiresCover] Critter cr)
        {
            await Pause();
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009");

        Check(failures, "re-proving the value after the await clears it", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Run([RequiresCover] Critter cr)
        {
            await Pause();
            if (!await Sync.Widen(cr)) { return; }
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures, "awaiting a preserving callee releases nothing", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        [PreservesCover]
        static Task Keeps() { return Task.CompletedTask; }

        public static async Task Run([RequiresCover] Critter cr)
        {
            await Keeps();
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures,
              "a callee that only widens is proved preserving without the annotation",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class Probe
    {
        static async Task<bool> WidensOnly(Critter cr) { return await Sync.Widen(cr); }

        static async Task<bool> WidensThroughHelper(Critter cr) { return await WidensOnly(cr); }

        static async Task<bool> Locks(Critter cr) { return await Sync.LockAsync(cr); }

        static async Task<bool> KeepsItsOwnSnapshot(Critter cr)
        {
            List<Entity> cover = Sync.Snapshot();
            return await Sync.Restore(cover);
        }

        public static async Task Widened([RequiresCover] Critter cr, Critter other)
        {
            await WidensOnly(other);
            Needs(cr);
        }

        public static async Task Chained([RequiresCover] Critter cr, Critter other)
        {
            await WidensThroughHelper(other);
            Needs(cr);
        }

        public static async Task Restored([RequiresCover] Critter cr, Critter other)
        {
            await KeepsItsOwnSnapshot(other);
            Needs(cr);
        }

        public static async Task Locked([RequiresCover] Critter cr, Critter other)
        {
            await Locks(other);
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009");

        Check(failures,
              "a callee that acquires for its parameter re-proves the value it was handed",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        static async Task<bool> Covers(Critter cr)
        {
            if (!await Sync.LockAsync(cr)) { return false; }

            return true;
        }

        static async Task<bool> CoversThroughList(Critter cr, Map map)
        {
            List<Entity> roots = new List<Entity> { cr, map };
            return await Sync.Widen(roots);
        }

        static async Task<bool> CoversOnlySometimes(Critter cr, bool transport)
        {
            if (transport) { return await Sync.LockAsync(cr); }

            return true;
        }

        static async Task<bool> CoversThenLetsGo(Critter cr, Critter other)
        {
            bool covered = await Sync.LockAsync(cr);
            return covered && await Sync.LockAsync(other);
        }

        public static async Task Reacquired([RequiresCover] Critter cr)
        {
            await Pause();
            await Covers(cr);
            Needs(cr);
        }

        public static async Task ReacquiredInList([RequiresCover] Critter cr, Map map)
        {
            await Pause();
            await CoversThroughList(cr, map);
            Needs(cr);
        }

        public static async Task Conditional([RequiresCover] Critter cr)
        {
            await Pause();
            await CoversOnlySometimes(cr, true);
            Needs(cr);
        }

        public static async Task Dropped([RequiresCover] Critter cr, Critter other)
        {
            await Pause();
            await CoversThenLetsGo(cr, other);
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009",
              "FOSYNC009");

        Check(failures,
              "a re-proof may name the value through a list, or restore the snapshot that held it",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task ThroughList([RequiresCover] Critter cr, Map map)
        {
            await Pause();
            List<Entity> roots = new List<Entity> { cr };
            roots.Add(map);
            if (!await Sync.Widen(roots)) { return; }
            Needs(cr);
            NeedsMap(map);
        }

        public static async Task ThroughRestoredSnapshot([RequiresCover] Critter cr)
        {
            List<Entity> cover = Sync.Snapshot();
            await Pause();
            if (!await Sync.Restore(cover)) { return; }
            Needs(cr);
        }

        public static async Task SnapshotTakenTooLate([RequiresCover] Critter cr)
        {
            await Pause();
            List<Entity> cover = Sync.Snapshot();
            if (!await Sync.Restore(cover)) { return; }
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }

        static void NeedsMap([RequiresCover] Map map) { }
    }
}",
              "FOSYNC009");

        Check(failures,
              "restoring the snapshot in the next statement keeps the body preserving",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        static async Task<bool> RepairsRightAfter(Critter cr)
        {
            List<Entity> cover = Sync.Snapshot();
            await Pause();
            if (!await Sync.Restore(cover)) { return false; }

            return true;
        }

        static async Task<bool> RepairsTooLate(Critter cr)
        {
            List<Entity> cover = Sync.Snapshot();
            await Pause();
            await Pause();
            return await Sync.Restore(cover);
        }

        public static async Task Repaired([RequiresCover] Critter cr, Critter other)
        {
            await RepairsRightAfter(other);
            Needs(cr);
        }

        public static async Task NotRepaired([RequiresCover] Critter cr, Critter other)
        {
            await RepairsTooLate(other);
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009");

        Check(failures,
              "a local the body re-reads after the await is fresh",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Rebound([RequiresCover] Critter cr)
        {
            Map? map = cr.GetMap();
            await Pause();
            map = cr.GetMap();
            NeedsMap(map);
        }

        public static async Task ReboundInBranch([RequiresCover] Critter cr, bool flag)
        {
            Map? map = cr.GetMap();
            await Pause();
            if (flag) { map = cr.GetMap(); }
            NeedsMap(map);
        }

        static void NeedsMap([RequiresCover] Map? map) { }
    }
}",
              "FOSYNC009");

        Check(failures,
              "what a call does to the cover is read from its declaration, not from its name",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static async Task<bool> ExtendsUnderAnyName(Critter cr) { return await Sync.Grab(cr); }

        static async Task<bool> NamedLikeAWidenButUndeclared(Critter cr) { return await Sync.WidenLookalike(cr); }

        public static async Task Declared([RequiresCover] Critter cr, Critter other)
        {
            await ExtendsUnderAnyName(other);
            Needs(cr);
        }

        public static async Task NamedOnly([RequiresCover] Critter cr, Critter other)
        {
            await NamedLikeAWidenButUndeclared(other);
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009");

        Check(failures,
              "an acquisition whose answer nobody reads proves nothing",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        public static async Task Reproves(Critter cr)
        {
            await Sync.Widen(cr);
        }
    }
}",
              "FOSYNC010");

        Check(failures, "the same acquisition read as an answer is what the rule asks for", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        public static async Task<bool> Reproves(Critter cr)
        {
            if (!await Sync.Widen(cr)) {
                return false;
            }

            return true;
        }
    }
}");

        Check(failures,
              "a discard is the same defect written plainly",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        public static async Task Reproves(Critter cr)
        {
            _ = await Sync.Widen(cr);
        }
    }
}",
              "FOSYNC010");

        Check(failures,
              "a helper that changes the held cover without declaring the effect is invisible to every rule",
              @"
namespace FOnline
{
    using System.Threading.Tasks;
    public static partial class Sync
    {
        public static async Task<bool> ComposesWithoutDeclaring(Entity entity)
        {
            return await Widen(entity);
        }
    }
}",
              "FOSYNC011");

        Check(failures, "a helper that only answers a question declares nothing and is not asked to", @"
namespace FOnline
{
    public static partial class Sync
    {
        public static bool AsksOnly(Entity entity)
        {
            return IsCovered(entity);
        }
    }
}");

        Check(failures,
              "a body that releases the cover outright is not preserving",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static async Task<bool> WidensThenReleases(Critter cr)
        {
            bool widened = await Sync.Widen(cr);
            Sync.Release();
            return widened;
        }

        public static async Task Run([RequiresCover] Critter cr, Critter other)
        {
            await WidensThenReleases(other);
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009");

        Check(failures, "a helper whose success means the acquisition gives the cover back", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static async Task Kept(Critter? cr)
        {
            bool ok = await Sync.Widen(cr);
            if (!ok) { throw new System.InvalidOperationException(); }
        }

        static async Task Guarded(Critter? cr, bool gone)
        {
            if (gone || !await Sync.Widen(cr)) { throw new System.InvalidOperationException(); }
        }

        static async Task Both(Critter? cr, bool near)
        {
            if (!(near && await Sync.Widen(cr))) { throw new System.InvalidOperationException(); }
        }

        static async Task<bool> Reported(Critter? cr)
        {
            if (await Sync.Widen(cr)) { return true; }
            System.Console.WriteLine();
            return false;
        }

        static Task Pause() { return Task.CompletedTask; }

        public static async Task First([RequiresCover] Critter cr) { await Pause(); await Kept(cr); Needs(cr); }
        public static async Task Second([RequiresCover] Critter cr, bool gone) { await Pause(); await Guarded(cr, gone); Needs(cr); }
        public static async Task Third([RequiresCover] Critter cr, bool near) { await Pause(); await Both(cr, near); Needs(cr); }
        public static async Task Fourth([RequiresCover] Critter cr) { await Pause(); if (!await Reported(cr)) { return; } Needs(cr); }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures,
              "a helper that may succeed without the acquisition gives nothing back",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static async Task ShortCircuit(Critter? cr, bool near)
        {
            if (near && !await Sync.Widen(cr)) { throw new System.InvalidOperationException(); }
        }

        static async Task Alternative(Critter? cr, bool far)
        {
            bool ok = far || await Sync.Widen(cr);
            if (!ok) { throw new System.InvalidOperationException(); }
        }

        static async Task Inverted(Critter? cr)
        {
            if (await Sync.Widen(cr)) { throw new System.InvalidOperationException(); }
        }

        static async Task<bool> SucceedsAnyway(Critter? cr)
        {
            if (await Sync.Widen(cr)) { return true; }
            return true;
        }

        static Task Pause() { return Task.CompletedTask; }

        public static async Task First([RequiresCover] Critter cr, bool near) { await Pause(); await ShortCircuit(cr, near); Needs(cr); }
        public static async Task Second([RequiresCover] Critter cr, bool far) { await Pause(); await Alternative(cr, far); Needs(cr); }
        public static async Task Third([RequiresCover] Critter cr) { await Pause(); await Inverted(cr); Needs(cr); }
        public static async Task Fourth([RequiresCover] Critter cr) { await Pause(); if (!await SucceedsAnyway(cr)) { return; } Needs(cr); }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC009",
              "FOSYNC009",
              "FOSYNC009",
              "FOSYNC009");

        Check(failures, "a value dropped beside the await has no cover to lose", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        public static async Task DroppedAfter([RequiresCover] Critter npc, Critter? leader)
        {
            if (leader != null && !await Sync.Widen(leader)) {
                if (!await Sync.Widen(npc)) { return; }
                leader = null;
            }

            Needs(leader);
        }

        public static async Task DroppedBefore([RequiresCover] Critter npc, [RequiresCover] Critter? target, bool far)
        {
            if (far) {
                target = null;
                if (!await Sync.Widen(npc)) { return; }
            }

            Needs(target);
        }

        static void Needs([RequiresCover] Critter? cr) { }
    }
}");

        Check(failures,
              "a path that skips the drop still brings the stale value",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Conditional([RequiresCover] Critter? target, bool far, bool gone)
        {
            if (far) {
                await Pause();
                if (gone) { target = null; }
            }

            Needs(target);
        }

        public static async Task Jumped([RequiresCover] Critter? target, bool gone)
        {
            while (true) {
                await Pause();
                if (gone) { break; }
                target = null;
            }

            Needs(target);
        }

        public static async Task Reassigned([RequiresCover] Critter? target, [RequiresCover] Critter other, bool far)
        {
            if (far) {
                target = null;
                target = other;
                await Pause();
            }

            Needs(target);
        }

        static void Needs([RequiresCover] Critter? cr) { }
    }
}",
              "FOSYNC009",
              "FOSYNC009",
              "FOSYNC009");

        // Source order is not execution order; these two are what the position-only version got wrong
        Check(failures, "an await in a sibling branch does not reach the other branch", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Run([RequiresCover] Critter cr, bool flag)
        {
            if (flag) { await Pause(); }
            else { Needs(cr); }
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures, "an await in a guard branch that returns does not reach past it", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Run([RequiresCover] Critter cr, bool bad)
        {
            if (bad) { await Pause(); return; }
            Needs(cr);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures, "a value the await itself produced is fresh", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        [return: ProvidesCover]
        static Task<Critter> Find() { return Task.FromResult<Critter>(null); }

        public static async Task Run()
        {
            Critter found = await Find();
            Needs(found);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        // Both deconstruction spellings declare through a designation that ends before the await
        Check(failures, "a value a deconstructing await produced is fresh", @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task<(Critter Found, bool Loaded)> Find() { return Task.FromResult<(Critter, bool)>((null, false)); }

        public static async Task Run([RequiresCover] Critter cr)
        {
            (Critter found, bool loaded) = await Find();
            Needs(found);
            var (other, reloaded) = await Find();
            Needs(other);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        // A covered collection covers what is taken out of it -- the acquisition reached the elements too
        Check(failures, "an element read by index carries the collection cover", @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        public static void Scan(Map map)
        {
            List<Critter> found = Roster.Nearby(map);
            Critter other = found[0];
            Needs(other);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures, "a foreach variable carries it too", @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        public static void Scan(Map map)
        {
            foreach (Critter other in Roster.Nearby(map)) { Needs(other); }
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        // An extension method takes its receiver on the first parameter of the declaration: the reduced `map.Living()`
        // form keeps the receiver's obligation, the provided result and the pass-through
        CheckDetailed(failures,
                      "a reduced extension call keeps the cover contract of its declaration",
                      @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        public static void Scan(Map map)
        {
            List<Critter> found = map.Living();
            Needs(found[0]);

            foreach (Critter other in Roster.Nearby(map)) {
                Needs(other.Same());
            }
        }

        [return: ProvidesCover]
        static List<Critter> Living([RequiresCover] this Map map) { return map.GetCritters(); }

        static Critter Same([PassesCover] this Critter cr) { return cr; }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
                      new Expected("FOSYNC002", "map"));

        Check(failures, "a collection parameter declaring it passes it on", @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        public static void Scan([ProvidesCover] List<Critter> critters)
        {
            Needs(critters[0]);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures,
              "an element of an undeclared collection is still reported",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        public static void Scan(List<Critter> critters)
        {
            Needs(critters[0]);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC002");

        Check(failures, "an element selected out of a covered collection is covered", @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Linq;
    public static class Probe
    {
        [return: ProvidesCover]
        static List<Critter> Owned() { return new List<Critter>(); }

        public static void Direct()
        {
            Critter? first = Owned().FirstOrDefault(row => row != null);
            if (first != null) { Needs(first); }

            List<Critter> owned = Owned();
            Critter? found = owned.Find(row => row != null);
            if (found != null) { Needs(found); }

            foreach (Critter other in owned.Where(row => row != null).OrderBy(row => row.GetHashCode()).ToList()) {
                Needs(other);
            }

            Critter? joined = owned.Skip(1).Concat(owned.Take(1)).FirstOrDefault();
            if (joined != null) { Needs(joined); }
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures,
              "a literal set is covered when everything in it is",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    public static class Probe
    {
        [return: ProvidesCover]
        static List<Critter> Owned() { return new List<Critter>(); }

        public static void Covered()
        {
            NeedsAll([]);
            NeedsAll([Owned()[0], ..Owned()]);
        }

        public static void Mixed(Critter outside) { NeedsAll([Owned()[0], outside]); }

        static void NeedsAll([RequiresCover] List<Critter> critters) { }
    }
}",
              "FOSYNC002");

        Check(failures,
              "an operator that brings other values in proves nothing",
              @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Linq;
    public static class Probe
    {
        [return: ProvidesCover]
        static List<Critter> Owned() { return new List<Critter>(); }

        public static void Added(Critter outside)
        {
            foreach (Critter other in Owned().Append(outside)) { Needs(other); }
        }

        public static void Defaulted(Critter outside)
        {
            Critter chosen = Owned().FirstOrDefault(row => row != null, outside);
            Needs(chosen);
        }

        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC002",
              "FOSYNC002");

        Check(failures, "static map data needs no cover", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(StaticItem item) { item.GetCount(); }
    }
}");

        Check(failures,
              "the same call on a mutable item still needs cover",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(Item item) { item.GetCount(); }
    }
}",
              "FOSYNC002");

        Check(failures, "annotating always-covered data is legal -- it is still an entity", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] StaticItem item) { }
    }
}");

        // The reason the exemption belongs to the value and not to the type system: a prototype derives
        // from the concrete entity, so excluding it from "entity" would drop the contract on the upcast
        Check(failures, "a prototype satisfies the obligation on its own", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(ProtoCritter proto) { Needs(proto); }
        static void Needs([RequiresCover] Critter cr) { }
    }
}");

        Check(failures,
              "the same parameter still demands cover for a live critter",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads(Critter cr) { Needs(cr); }
        static void Needs([RequiresCover] Critter cr) { }
    }
}",
              "FOSYNC002");

        Check(failures, "acquiring cover on always-covered data is legal and silent", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static bool Takes(StaticItem item) { return Sync.Lock(item); }
    }
}");

        Check(failures, "static map data as an argument needs no cover either", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Compares(StaticItem item) { AbstractItem.Compare(item); }
    }
}");

        Check(failures,
              "a mutable item in the same position still does",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Compares(Item item) { AbstractItem.Compare(item); }
    }
}",
              "FOSYNC002");

        // Exempting the receiver must not exempt the call
        Check(failures,
              "an argument is still checked on a static-data receiver",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Gives(StaticItem item, Critter cr) { item.Give(cr); }
    }
}",
              "FOSYNC002");

        // Game carries the whole script surface, so the rule must be scoped to the acquisition methods
        Check(failures, "static map data as an ordinary Game argument is not an acquisition", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Uses(StaticItem item) { Game.CallStaticItemFunction(null, item, null, """"); }
    }
}");

        Check(failures, "the GameLock scope is silent", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static int Work(bool skip)
        {
            using GameLock scope = GameLock.Acquire();

            if (skip) {
                return 0;
            }

            return 1;
        }
    }
}");

        Check(failures,
              "a project type named GameLock does not own the raw pair",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class GameLock
    {
        public static void Take() { Game.Lock(); }
    }
}",
              "FOSYNC005");

        Check(failures, "a declaring entry point is silent and discharges its callees", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Reads([RequiresCover] Critter cr) { }

        [Event]
        public static void OnSomething([RequiresCover] Critter cr) { Reads(cr); }
    }
}");

        Check(failures, "only the first entity parameter of an entry point is required to declare", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [Event]
        public static void OnSomething([RequiresCover] Critter cr, Critter other) { }
    }
}");

        Check(failures, "a non-entry method needs no entry-point declaration", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Helper(Critter cr) { }
    }
}");

        Check(failures,
              "an uncovered receiver is reported",
              @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Caller(Critter cr) { cr.SendGroupInfo(); }
    }
}",
              "FOSYNC002");

        Check(failures, "a covered receiver is silent", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Caller([RequiresCover] Critter cr) { cr.SendGroupInfo(); }
    }
}");

        Check(failures, "a receiver from a ProvidesCover source is silent", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        [return: ProvidesCover]
        public static Critter Spawn() { return null!; }

        public static void Caller()
        {
            Critter spawned = Spawn();
            spawned.SendGroupInfo();
        }
    }
}");

        Check(failures, "a method without the attribute does not police its receiver", @"
namespace LastFrontier
{
    using FOnline;
    public static class Probe
    {
        public static void Caller(Critter cr) { cr.Untracked(); }
    }
}");

        CheckDenotation(failures);
        CheckCoveredWidening(failures);
        EngineContractTests.Run(failures);

        foreach (string failure in failures) {
            Console.Error.WriteLine("FAIL: " + failure);
        }

        Console.Out.WriteLine(failures.Count == 0 ? "OK: analyzer self-tests passed"
                                                  : $"FAILED: {failures.Count} analyzer self-test case(s)");

        return failures.Count == 0 ? 0 : 1;
    }

    // Which VALUE a diagnostic names is as much the contract as which rule fired: the stale-parent case must report
    // the child, not the map. Pinning the spanned text rather than a line number keeps the expectation readable and
    // survives edits above it
    private sealed class Expected
    {
        public Expected(string id, string span)
        {
            Id = id;
            Span = span;
        }

        public string Id { get; }

        public string Span { get; }
    }

    private static void CheckDetailed(List<string> failures, string name, string snippet, params Expected[] expected)
    {
        CheckDetailedWithPreamble(failures, name, Preamble, snippet, expected);
    }

    private static void CheckDetailedWithPreamble(List<string> failures, string name, string preamble, string snippet,
                                                  params Expected[] expected)
    {
        ImmutableArray<Diagnostic> reported = Run(preamble + snippet);
        List<Diagnostic> actual = reported.OrderBy(d => d.Location.SourceSpan.Start).ToList();

        if (actual.Count != expected.Length) {
            failures.Add($"{name}: expected {expected.Length} diagnostic(s) but got " +
                         $"[{string.Join(", ", actual.Select(Format))}]");

            return;
        }

        for (int i = 0; i < expected.Length; i++) {
            Diagnostic diagnostic = actual[i];

            if (diagnostic.Id != expected[i].Id) {
                failures.Add($"{name}: diagnostic {i} is {diagnostic.Id}, expected {expected[i].Id}");

                continue;
            }

            string span = SpanText(diagnostic.Location);

            if (span != expected[i].Span) {
                failures.Add($"{name}: {diagnostic.Id} spans '{span}', expected '{expected[i].Span}'");
            }
        }
    }

    private static string Format(Diagnostic diagnostic)
    {
        return diagnostic.Id + "@" + SpanText(diagnostic.Location);
    }

    private static string SpanText(Location location)
    {
        return location.SourceTree == null ? string.Empty : location.SourceTree.GetText().ToString(location.SourceSpan);
    }

    // What an acquisition must DENOTE to re-prove a value, and the relations that widen that answer.
    //
    // The distinction these pin is the one the rule was silently getting wrong: an acquisition of a parent
    // read BEFORE the await mentions the child and denotes something the child may have left
    private static void CheckDenotation(List<string> failures)
    {
        const string Head = @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class Probe
    {
        static Task Pause() { return Task.CompletedTask; }

        static List<Entity> Combine([PassesCover] List<Entity> parts) { return parts; }
";
        const string Tail = @"
    }
}";

        // The shape the rule exists for: the map was resolved before the acquisition, so nothing proves the
        // critter is still on it afterwards -- which is why LockCritterWithMap re-proves the link on retry
        CheckDetailed(failures,
                      "locking a parent resolved before the await does not re-prove the child",
                      Head + @"
        public static async Task Caller([RequiresCover] Critter cr)
        {
            Map? map = cr.GetMap();
            if (!await Sync.LockAsync(map)) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail,
                      new Expected("FOSYNC009", "cr"));

        // The same body with the critter itself acquired: that IS the re-proof
        CheckDetailed(failures, "acquiring the value itself re-proves it", Head + @"
        public static async Task Caller([RequiresCover] Critter cr)
        {
            await Pause();
            if (!await Sync.LockAsync(cr)) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail);

        // A set handed over whole names every member of it
        CheckDetailed(failures, "a set written in place names its members", Head + @"
        public static async Task Caller([RequiresCover] Critter cr, Map map)
        {
            await Pause();
            if (!await Sync.Widen(new List<Entity> { cr, map })) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail);

        // A pass-through hands its argument's value on, so the acquisition still names what the caller named
        CheckDetailed(failures, "a pass-through forwards what its argument named", Head + @"
        public static async Task Caller([RequiresCover] Critter cr)
        {
            await Pause();
            if (!await Sync.Widen(Combine(new List<Entity> { cr }))) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail);

        // An accessor is not a pass-through: it RESOLVES something, and what it resolved may have moved
        CheckDetailed(failures,
                      "an accessor result does not stand in for its receiver",
                      Head + @"
        public static async Task Caller([RequiresCover] Critter cr)
        {
            await Pause();
            Map? map = cr.GetMap();
            if (!await Sync.LockAsync(map)) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail,
                      new Expected("FOSYNC009", "cr"));

        // Acquisition widens onto the CURRENT partner; a saved partner may detach while the caller waits
        CheckDetailed(failures,
                      "acquiring a saved controlled critter does not re-prove its player",
                      Head + @"
        public static async Task Caller([RequiresCover] Player player)
        {
            Critter? cr = player.GetControlledCritter();
            if (!await Sync.LockAsync(cr)) {
                return;
            }
            player.SendSession();
        }" + Tail,
                      new Expected("FOSYNC009", "player"));

        CheckDetailed(failures,
                      "acquiring the player does not re-prove its saved critter",
                      Head + @"
        public static async Task Caller([RequiresCover] Player player)
        {
            Critter? cr = player.GetControlledCritter();
            if (!await Sync.LockAsync(player)) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail,
                      new Expected("FOSYNC009", "cr"));

        // Acquiring an unrelated entity of the same type proves nothing about the tracked critter
        CheckDetailed(failures,
                      "an unrelated critter is not the player's partner",
                      Head + @"
        public static async Task Caller([RequiresCover] Player player, Critter other)
        {
            if (!await Sync.LockAsync(other)) {
                return;
            }
            player.SendSession();
        }" + Tail,
                      new Expected("FOSYNC009", "player"));

        CheckDetailed(failures,
                      "a helper acquiring a saved partner does not provide for the player",
                      Head + @"
        static async Task Checkout([RequiresCover] Player player)
        {
            Critter? cr = player.GetControlledCritter();
            if (!await Sync.LockAsync(cr)) {
                return;
            }
        }

        public static async Task Caller([RequiresCover] Player player)
        {
            await Checkout(player);
            await Checkout(player);
        }" + Tail,
                      new Expected("FOSYNC009", "player"));

        CheckDetailed(failures,
                      "a helper that acquires an unrelated critter provides nothing for the player",
                      Head + @"
        static async Task Checkout([RequiresCover] Player player, Critter other)
        {
            if (!await Sync.LockAsync(other)) {
                return;
            }
        }

        public static async Task Caller([RequiresCover] Player player, Critter other)
        {
            await Checkout(player, other);
            await Checkout(player, other);
        }" + Tail,
                      new Expected("FOSYNC009", "player"));

        // A cover-neutral helper ends on the exit-restore form, which carries the caller's snapshot BESIDE
        // the entities the helper wants held -- so the snapshot is looked for in any argument, not a lone one
        CheckDetailed(failures, "a helper that restores the caller's snapshot preserves the cover", Head + @"
        static async Task Neutral(Critter cr)
        {
            List<Entity> cover = Sync.Snapshot();
            await Pause();
            await Sync.RestoreCallerCover(cover, cr, cr);
        }

        public static async Task Caller([RequiresCover] Map map, Critter cr)
        {
            await Neutral(cr);
            map.Touch();
        }" + Tail);

        CheckDetailed(failures,
                      "a helper that puts nothing back loses the caller's cover",
                      Head + @"
        static async Task Replacing(Critter cr)
        {
            if (!await Sync.LockAsync(cr)) {
                return;
            }
        }

        public static async Task Caller([RequiresCover] Map map, Critter cr)
        {
            await Replacing(cr);
            map.Touch();
        }" + Tail,
                      new Expected("FOSYNC009", "map"));

        CheckDetailed(failures, "restore finds a snapshot after a named local argument", Head + @"
        public static async Task Caller([RequiresCover] Map map, Critter cr)
        {
            Critter extra = cr;
            List<Entity> cover = Sync.Snapshot();
            await Pause();
            await Sync.RestoreCallerCover(first: extra, snapshot: cover, second: cr);
            map.Touch();
        }" + Tail);

        CheckDetailed(failures, "a copied list still denotes its source members", Head + @"
        public static async Task Caller([RequiresCover] Critter cr)
        {
            List<Entity> original = new List<Entity> { cr };
            List<Entity> copy = new List<Entity>(original);
            await Pause();
            if (!await Sync.Widen(copy)) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail);

        CheckDetailed(failures, "both saved partners can be acquired explicitly", Head + @"
        public static async Task Caller([RequiresCover] Player player)
        {
            Critter? cr = player.GetControlledCritter();
            if (cr == null || !await Sync.Widen(new List<Entity> { player, cr })) {
                return;
            }
            player.SendSession();
            cr.SendGroupInfo();
        }" + Tail);

        CheckDetailed(failures,
                      "copying a list of parents does not denote their children",
                      Head + @"
        public static async Task Caller([RequiresCover] Critter cr)
        {
            Map? map = cr.GetMap();
            List<Entity> parents = new List<Entity> { map };
            if (!await Sync.Widen(new List<Entity>(parents))) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail,
                      new Expected("FOSYNC009", "cr"));

        CheckDetailed(failures,
                      "an unrelated constructor need not retain its argument",
                      Head + @"
        private sealed class DiscardingList : List<Entity>
        {
            public DiscardingList(IEnumerable<Entity> ignored) { }
        }

        public static async Task Caller([RequiresCover] Critter cr)
        {
            if (!await Sync.Widen(new DiscardingList(new List<Entity> { cr }))) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail,
                      new Expected("FOSYNC009", "cr"));
    }

    // FOSYNC015: every positive case has a twin that differs by the one thing that makes the widening necessary
    private static void CheckCoveredWidening(List<string> failures)
    {
        const string Head = @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class Probe
    {
        static async Task Pause() { await Task.Yield(); }
";
        const string Tail = @"
    }
}";

        Check(failures,
              "a handler widening the subject its dispatcher covered is reported",
              Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
            cr.SendGroupInfo();
        }" + Tail,
              "FOSYNC015");

        Check(failures,
              "the migration shape: an item of a covered critter widened for destruction",
              Head + @"
        [Event]
        public static async Task OnLoad([RequiresCover] Critter cr)
        {
            await Migrate(cr);
        }

        private static async Task Migrate([RequiresCover] Critter cr)
        {
            List<Item> items = cr.GetItems();

            for (int i = 0; i < items.Count; i++) {
                Item item = items[i];

                if (!await Sync.WidenItemForDestroy(new List<Entity> { cr }, item)) {
                    continue;
                }
            }
        }" + Tail,
              "FOSYNC015");

        Check(failures,
              "a set of covered entities built in place and through Add is reported",
              Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            List<Entity> scope = new List<Entity> { cr };

            foreach (Item item in cr.GetItems()) {
                scope.Add(item);
            }

            if (!await Sync.WidenNamedSet(scope)) {
                return;
            }
        }" + Tail,
              "FOSYNC015");

        Check(failures, "a set a helper filled is not proved and stays silent", Head + @"
        static void Fill(List<Entity> scope) { }

        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            List<Entity> scope = new List<Entity> { cr };
            Fill(scope);

            if (!await Sync.WidenNamedSet(scope)) {
                return;
            }
        }" + Tail);

        Check(failures, "a snapshot later in the same body keeps the widening", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }

            List<Entity> cover = Sync.Snapshot();
            await Pause();
            if (!await Sync.Restore(cover)) {
                return;
            }
        }" + Tail);

        Check(failures, "a snapshot the caller takes after the call keeps the widening", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            await Prepare(cr);
            List<Entity> cover = Sync.Snapshot();
            await Pause();
            if (!await Sync.Restore(cover)) {
                return;
            }
        }

        private static async Task Prepare([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail);

        Check(failures,
              "a helper nothing in the compilation calls is dispatched by the engine",
              Head + @"
        public static async Task ReachedNatively([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail,
              "FOSYNC015");

        // A method found by name runs inside every reflection invoke, so a snapshot after any of them keeps it
        Check(failures, "a method dispatched by name returns into the invoke that may snapshot", Head + @"
        [CallableByName]
        public static async Task ReachedByName([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }

        [Event]
        public static async Task Dispatch([RequiresCover] Critter cr, System.Reflection.MethodInfo target)
        {
            target.Invoke(null, new object[] { cr });
            List<Entity> cover = Sync.Snapshot();
            await Pause();

            if (!await Sync.Restore(cover)) {
                return;
            }
        }" + Tail);

        Check(failures,
              "a method dispatched by name with nothing after the invoke is reported",
              Head + @"
        [CallableByName]
        public static async Task ReachedByName([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }

        [Event]
        public static void Dispatch([RequiresCover] Critter cr, System.Reflection.MethodInfo target)
        {
            target.Invoke(null, new object[] { cr });
        }" + Tail,
              "FOSYNC015");

        // A delegate returns into its invocation: a snapshot there keeps the widening, a snapshot in an unrelated
        // delegate of another type does not
        Check(failures, "a callback whose invoker snapshots afterwards keeps the widening", Head + @"
        private static async Task Callback([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }

        [Event]
        public static async Task Run([RequiresCover] Critter cr)
        {
            System.Func<Critter, Task> step = Callback;
            await step(cr);
            List<Entity> cover = Sync.Snapshot();
            await Pause();

            if (!await Sync.Restore(cover)) {
                return;
            }
        }" + Tail);

        Check(failures,
              "a callback whose invoker does nothing afterwards is reported",
              Head + @"
        private static async Task Callback([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }

        private static List<Entity> Keep() { return Sync.Snapshot(); }

        [Event]
        public static async Task Run([RequiresCover] Critter cr)
        {
            System.Func<Critter, Task> step = Callback;
            System.Func<List<Entity>> unrelated = Keep;
            _ = unrelated;
            await step(cr);
        }" + Tail,
              "FOSYNC015");

        Check(failures, "an await that released the cover makes the widening a re-proof", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            await Pause();

            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail);

        Check(failures, "a release before the widening makes it a re-proof", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            Sync.Release();

            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail);

        Check(failures, "an await later in a loop reaches the widening on the next turn", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            foreach (Item item in cr.GetItems()) {
                if (!await Sync.WidenItemForDestroy(new List<Entity> { cr }, item)) {
                    continue;
                }

                await Pause();
            }
        }" + Tail);

        Check(failures,
              "a lock re-taken after the await makes the widening redundant again",
              Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            await Pause();

            if (!await Sync.LockAsync(cr)) {
                return;
            }
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail,
              "FOSYNC015");

        Check(failures, "a plain parameter is not proved covered", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr, Critter other)
        {
            if (!await Sync.WidenNamed(other)) {
                return;
            }
        }" + Tail);

        Check(failures, "an item covered alone leaves its holder to the destroy widening", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Item item)
        {
            if (!await Sync.WidenItemForDestroy(new List<Entity>(), item)) {
                return;
            }
        }" + Tail);

        Check(failures,
              "an item covered with its parent is reported",
              Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover(CoverReach.Parent)] Item item)
        {
            if (!await Sync.WidenItemForDestroy(new List<Entity>(), item)) {
                return;
            }
        }" + Tail,
              "FOSYNC015");

        Check(failures,
              "a critter found on a covered map comes with the map",
              Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Map map)
        {
            foreach (Critter cr in map.GetCritters()) {
                if (!await Sync.WidenWithHolder(cr)) {
                    continue;
                }
            }
        }" + Tail,
              "FOSYNC015");

        Check(failures, "a partner's critter does not come with its map", Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Player player)
        {
            Critter? cr = player.GetControlledCritter();

            if (cr == null || !await Sync.WidenWithHolder(cr)) {
                return;
            }
        }" + Tail);

        Check(failures, "a widening inside a lambda runs at a time nobody can see", Head + @"
        [Event]
        public static void OnSomething([RequiresCover] Critter cr)
        {
            System.Func<Task<bool>> later = async () => await Sync.WidenNamed(cr);
            _ = later;
        }" + Tail);

        Check(failures,
              "a callee that restores its snapshot after a real suspension loses the dispatcher's cover",
              Head + @"
        private static async Task Restoring()
        {
            List<Entity> cover = Sync.Snapshot();
            await Task.Yield();

            if (!await Sync.Restore(cover)) {
                return;
            }
        }

        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            await Restoring();

            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail);

        // A test calling shipped code and snapshotting afterwards keeps the widening, unless its source is marked as
        // code that never ships
        const string Shipped = Head + @"
        public static async Task Helper([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }

        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            await Helper(cr);
        }" + Tail;
        const string TestCaller = @"
namespace LastFrontier
{
    using FOnline;
    using System.Collections.Generic;
    using System.Threading.Tasks;
    public static class ProbeTest
    {
        [Event]
        public static async Task OnTest([RequiresCover] Critter cr)
        {
            await Probe.Helper(cr);
            List<Entity> cover = Sync.Snapshot();
            await Task.Yield();

            if (!await Sync.Restore(cover)) {
                return;
            }
        }
    }
}";

        CheckFiles(failures, "a test caller that snapshots keeps a shipped widening",
                   new[] { ("Shipped.cs", Preamble + Shipped, (string?)null), ("Tests/ProbeTest.cs", TestCaller, null) });
        CheckFiles(failures, "a test caller marked as unshipped code does not decide",
                   new[] { ("Shipped.cs", Preamble + Shipped, (string?)null),
                           ("Tests/ProbeTest.cs", TestCaller, "fonline_sync.test_code") },
                   "FOSYNC015");

        // The rule reads the declaration, not the name: without the marker the same call says nothing
        CheckWithPreamble(failures,
                          "a widening that does not declare its cover exhaustive is not judged",
                          Preamble.Replace("[CoversOnlyArguments]", ""),
                          Head + @"
        [Event]
        public static async Task OnSomething([RequiresCover] Critter cr)
        {
            if (!await Sync.WidenNamed(cr)) {
                return;
            }
        }" + Tail);
    }

    private static void CheckFiles(List<string> failures, string name,
                                   (string Path, string Source, string? Option)[] files, params string[] expected)
    {
        string[] actual = RunFiles(files).Select(d => d.Id).OrderBy(id => id, StringComparer.Ordinal).ToArray();
        string[] wanted = expected.OrderBy(id => id, StringComparer.Ordinal).ToArray();

        if (!actual.SequenceEqual(wanted)) {
            failures.Add($"{name}: expected [{string.Join(", ", wanted)}] but got [{string.Join(", ", actual)}]");
        }
    }

    private static void Check(List<string> failures, string name, string snippet, params string[] expected)
    {
        CheckWithPreamble(failures, name, Preamble, snippet, expected);
    }

    private static void CheckWithPreamble(List<string> failures, string name, string preamble, string snippet,
                                          params string[] expected)
    {
        ImmutableArray<Diagnostic> reported = Run(preamble + snippet);
        string[] actual = reported.Select(d => d.Id).OrderBy(id => id, StringComparer.Ordinal).ToArray();
        string[] wanted = expected.OrderBy(id => id, StringComparer.Ordinal).ToArray();

        if (!actual.SequenceEqual(wanted)) {
            failures.Add($"{name}: expected [{string.Join(", ", wanted)}] but got [{string.Join(", ", actual)}]");
        }
    }

    private static void CheckConditionalCycles(List<string> failures)
    {
        string calls = string.Join(" ", Enumerable.Range(0, 11).Select(i => $"_ = Candidate{i}(cr, flag);"));
        string helpers = string.Join(
            Environment.NewLine,
            Enumerable.Range(0, 11).Select(
                i =>
                    $"static Task Candidate{i}(Critter cr, bool flag) {{ if (flag) {{ {calls} }} return Task.CompletedTask; }}"));
        string source = Preamble + @"
namespace LastFrontier
{
    using FOnline;
    using System.Threading.Tasks;
    public static class Probe
    {
" + helpers + @"
        static Task Pause() { return Task.CompletedTask; }

        public static async Task Caller([RequiresCover] Critter cr)
        {
            await Pause();
            await Candidate0(cr, false);
            cr.SendGroupInfo();
        }
    }
}";

        try {
            ImmutableArray<Diagnostic> reported = Run(source, TimeSpan.FromSeconds(10));

            if (reported.Length != 1 || reported[0].Id != "FOSYNC009") {
                failures.Add("Conditional cyclic helpers must not re-prove cover after an await");
            }
        }
        catch (TimeoutException) {
            failures.Add("Conditional cyclic helpers exceeded the analysis time budget");
        }
    }

    // Several files, each with its path and the .editorconfig keys that apply to it
    private static ImmutableArray<Diagnostic> RunFiles((string Path, string Source, string? Option)[] files)
    {
        var references = ((string?)AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") ?? string.Empty)
            .Split(System.IO.Path.PathSeparator)
            .Where(path => path.Length != 0)
            .Select(path => (MetadataReference)MetadataReference.CreateFromFile(path))
            .ToList();
        SyntaxTree[] trees = files.Select(file => CSharpSyntaxTree.ParseText(file.Source, path: file.Path)).ToArray();
        CSharpCompilation compilation =
            CSharpCompilation.Create("AnalyzerSelfTest",
                                     trees,
                                     references,
                                     new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));
        ImmutableArray<Diagnostic> compileErrors =
            compilation.GetDiagnostics().Where(d => d.Severity == DiagnosticSeverity.Error).ToImmutableArray();

        if (!compileErrors.IsEmpty) {
            throw new InvalidOperationException("analyzer self-test snippet does not compile: " + compileErrors[0]);
        }

        var options = new Dictionary<string, string>();

        foreach ((string path, string _, string? option) in files) {
            if (option != null) {
                options[path] = option;
            }
        }

        var analyzerOptions =
            new AnalyzerOptions(ImmutableArray<AdditionalText>.Empty, new PathOptionsProvider(options));
        CompilationWithAnalyzers withAnalyzers =
            compilation.WithAnalyzers(ImmutableArray.Create<DiagnosticAnalyzer>(new SyncCoverAnalyzer()),
                                      analyzerOptions);

        return withAnalyzers.GetAnalyzerDiagnosticsAsync().GetAwaiter().GetResult();
    }

    // Stands in for .editorconfig: one `key = true` per listed path
    private sealed class PathOptionsProvider : AnalyzerConfigOptionsProvider
    {
        private readonly Dictionary<string, string> Keys;

        public PathOptionsProvider(Dictionary<string, string> keys)
        {
            Keys = keys;
        }

        public override AnalyzerConfigOptions GlobalOptions => new KeyOptions(null);

        public override AnalyzerConfigOptions GetOptions(SyntaxTree tree)
        {
            return new KeyOptions(Keys.TryGetValue(tree.FilePath, out string? key) ? key : null);
        }

        public override AnalyzerConfigOptions GetOptions(AdditionalText textFile)
        {
            return new KeyOptions(null);
        }
    }

    private sealed class KeyOptions : AnalyzerConfigOptions
    {
        private readonly string? Key;

        public KeyOptions(string? key)
        {
            Key = key;
        }

        public override bool TryGetValue(string key, out string value)
        {
            value = "true";
            return Key != null && key == Key;
        }
    }

    private static ImmutableArray<Diagnostic> Run(string source, TimeSpan? timeout = null)
    {
        var references = ((string?)AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") ?? string.Empty)
            .Split(System.IO.Path.PathSeparator)
            .Where(path => path.Length != 0)
            .Select(path => (MetadataReference)MetadataReference.CreateFromFile(path))
            .ToList();

        CSharpCompilation compilation =
            CSharpCompilation.Create("AnalyzerSelfTest",
                                     new[] { CSharpSyntaxTree.ParseText(source) },
                                     references,
                                     new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));

        // A snippet that does not compile would make a diagnostic expectation meaningless
        ImmutableArray<Diagnostic> compileErrors =
            compilation.GetDiagnostics().Where(d => d.Severity == DiagnosticSeverity.Error).ToImmutableArray();

        if (!compileErrors.IsEmpty) {
            throw new InvalidOperationException("analyzer self-test snippet does not compile: " + compileErrors[0]);
        }

        CompilationWithAnalyzers withAnalyzers =
            compilation.WithAnalyzers(ImmutableArray.Create<DiagnosticAnalyzer>(new SyncCoverAnalyzer()));

        var diagnostics = withAnalyzers.GetAnalyzerDiagnosticsAsync();

        return (timeout.HasValue ? diagnostics.WaitAsync(timeout.Value) : diagnostics).GetAwaiter().GetResult();
    }
}
