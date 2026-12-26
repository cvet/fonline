---
layout: default
title: Entity Lifetime and Cover
locale: en
document_id: entity-lifetime
permalink: /Docs/en/contributing/coding-contracts/entity-lifetime.html
---

# Entity Lifetime and Cover

A script can destroy any entity it covers, so a server function that fires an event may continue with an entity that no
longer exists. The `entity-lifetime` audit proves at build time that native server code checks its entities again after
such a call, and that the cover marks on script exports match the code behind them. This page gives the rules and the
marks; the commands are in [native source audits](../../how-to/project/native-source-audits.md#entity-lifetime-audit).

The rules apply to the server and to native project extensions. On the client a script call never destroys an entity
([client destruction](../../how-to/scripting/lifecycle-and-concurrency.md#client-destruction-happens-between-script-calls)).

## Check entities again after scripts ran

An event (`Fire`), a script function (`ScriptFunc::Call`), an init script and every function that reaches one of them
**runs scripts**. After such a call treat every entity the function knows as unchecked: `this`, parameters, locals and
elements of lists. Check it with `IsDestroyed()` or `IsDestroying()` before the next use:

```cpp
auto item {CreateItem(pid, props)}; // OnItemInit runs here, and its handler may destroy the map

if (map->IsDestroyed()) {
    _engine->ItemMngr.DestroyItem(item);
    return nullptr;
}

map->AddItem(item, hex, dir, nullptr);
```

- A use is a call of an entity method whose `FO_VALIDATE_ENTITY` lists `NOT_DESTROYED`, passing the entity to a function
  that expects a live one, or firing an event of that entity. Reading and writing properties of a destroyed entity is
  allowed.
- Hold the entity through the call with `refcount_ptr`, `copy_hold_ref` or the caller's own hold. The check needs an
  object to ask.
- Decide what the operation means when its entity is gone. Return, undo the unfinished part, or skip the element, but do
  not continue with half of the state changed.
- A script export receives live arguments: `NativeDataCaller` rejects destroyed ones. Elements of a list argument are not
  checked by it.
- In a `catch` block nothing is checked if scripts ran inside the `try`.
- A callback kept for later (`Submit`, `ScheduleDelayedCallback`) starts with unchecked entities.
- After `MarkAsDestroying()` the function owns the destruction and finishes it.

## Marks

The audit reads each file on its own and does not guess what a function of another file does. The declaration says it.
The marks are in `Source/Common/Common.h` and are empty in every ordinary build. The prefix `FO_LTA_` stands for lifetime
analysis. `FO_DEFERRED` has no prefix because the lock audit reads it too.

| Mark | Place | Meaning |
|---|---|---|
| `FO_LTA_RUNS_SCRIPTS` | function declaration | The function reaches scripts. `--mode apply` writes and removes it; a missing or needless mark is a finding. A virtual method carries it on the base declaration |
| `FO_LTA_NO_SCRIPTS` | field or parameter with a function object | The callback runs no script that could destroy an entity. A callback without the mark counts as a script launch |
| `FO_DEFERRED` | lambda | The callback runs later, from a job, and not inside the call that receives it |
| `FO_LTA_ACCEPTS_DESTROYED` | parameter | The function checks the entity itself, so a caller may pass a destroyed one |
| `FO_LTA_OWNS_DESTRUCTION` | parameter | The function finishes a destruction that has already started |
| `FO_LTA_NEVER_DESTROYED` | entity class | The object lives for the whole session, like `ServerEngine` |
| `FO_LTA_REQUIRES_COVER` | parameter of a script export | The caller holds the lock of the entity |
| `FO_LTA_PROVIDES_COVER` | function | The returned entities are covered by the lock of the receiver, or were created under the current context |

After a change run `--mode apply` for `FO_LTA_RUNS_SCRIPTS` and place the other marks by hand, after reading the code that
they describe.

## Property writes and predicates cannot destroy

Native code writes properties and asks predicates in many places. Scripts reached that way must not destroy entities, so
no check is needed after them. `EntityDestructionBan` enforces it at run time. It covers native property writes, virtual
property getters, property and prototype migrators, server visibility hooks and the gag callbacks of path search. Every
destruction entry point verifies the ban before it changes anything and throws `EntityDestructionBanException` into the
script that asked. The script destroys the entity from an event or a time event instead.

A property write made by a script is not banned: native code has nothing left to use after it.

## Cover marks on script exports

`FO_LTA_REQUIRES_COVER` and `FO_LTA_PROVIDES_COVER` become `[RequiresCover]` and `[return: ProvidesCover]` in the
managed API, and the managed analyzer rejects a script call that passes an entity it did not lock. The audit compares
the marks with the code:

- A parameter needs `FO_LTA_REQUIRES_COVER` when the export reaches `ValidateAccess()` with it, directly, through a property
  accessor or through any function it calls. A mark on a parameter that never gets there is a finding too.
- A function may carry `FO_LTA_PROVIDES_COVER` when everything it returns comes from storage of its receiver, from an
  argument with `FO_LTA_REQUIRES_COVER`, from a new entity or from another function with the mark.

The receiver of a script method always needs cover and has no mark. The managed generator adds the same promise to the
generated accessors of [entity holder entries](../../explanation/entity-and-property-model/index.md#inner-entities-and-holders): an entity a holder
owns is covered by the holder.

## Keep a reviewed exception in the code

Sometimes the code is right and the audit cannot see why. Put the reason next to the use:

```cpp
// FO_LTA_SUPPRESS: a pre-load handler changes only the critter that is being loaded
map->AddCritter(cr);
```

The marker covers its own line and the next line of code. A reason shorter than eight characters and a marker without a
finding both fail. Mark and cover findings have no suppression: correct the declaration.

## What stays unproved

- An entity taken from a registry, a parent or a list of a live entity is accepted as live at that moment.
- Another thread cannot destroy an entity while this one holds its lock. `FO_VALIDATE_ENTITY(LOCKED)` and
  `FO_VALIDATE_ENTITY_ACCESS_VALUE` check the lock at run time.
- Cover inside engine code is proved only for the parameters and results of script exports. Code that takes locks itself
  with `SyncEntities`, jobs and network handlers rely on the run-time check and on the
  [`sync-scope` audit](../../how-to/project/native-safety-audits.md). That is why the check stays in every build.
- `NOT_DESTROYING` is a run-time check only.
- A borrowed pointer that outlives its owner without a hold is not detected.
