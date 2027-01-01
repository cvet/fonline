---
layout: default
title: Entity Lifetime and Cover
locale: en
document_id: entity-lifetime
permalink: /Docs/en/contributing/coding-contracts/entity-lifetime.html
---

# Entity Lifetime and Cover

Server code may use an entity only while its thread holds a lock that covers the entity, and only while the entity is
alive. A script can end both: its handler may destroy any entity it covers, and a wait for locks lets other threads move
entities. The `entity-lifetime` audit proves from the source text that native server code follows these rules on every
path. A place that it cannot prove fails the audit, so entity methods check nothing at run time.

| State | Rule |
|---|---|
| Locked | A thread reads and writes the data of an entity only under a lock that covers it. Anything else is a data race |
| Not destroyed | Nobody uses an entity that has ended |
| Not being destroyed | An entity whose destruction has begun gets nothing new |
| Unchanged | Nobody goes on along a reference or an iterator into the data of an entity after these data may have changed |

This page gives the rules and the marks; the commands are in
[native source audits](../../how-to/project/native-source-audits.md#entity-lifetime-audit). The rules apply to the server
and to native project extensions. On the client a script call never destroys an entity
([client destruction](../../how-to/scripting/lifecycle-and-concurrency.md#client-destruction-happens-between-script-calls)),
and one thread does all the work, so client, mapper and tool code has no marks and is not audited.

## Hold the lock of the data you use

The audit starts from the data. Every field of a class with the mark `FO_LTA_ENTITY_STORAGE` needs the lock of its entity,
and so does everything that lies in such a field: records, lists, the elements of lists. These fields need no lock:

- atomic fields and mutexes;
- fields with `FO_TSA_GUARDED_BY`, because [a mutex protects them](#a-field-with-a-mutex);
- `const` fields;
- fields with `FO_LTA_ANY_THREAD`. Only a constructor may set such a field, or a function that has made the object itself
  and has shown it to nobody yet.

Not only the entity gets to an object behind a handle, such as `ptr` or `refcount_ptr`, so the class of that object needs a
rule of its own: the mark `FO_LTA_ENTITY_STORAGE`, or one of the ways above for each field. The same holds for objects behind
references, views and lists of handles. Put the mark on the class that the handle names. On a base class with virtual methods
it counts for all heirs. A number or a list behind a handle that nobody shares, such as `unique_ptr<int>`, is as safe as the
field itself. An object that several entities share is `const`, like the static content of a map in
`shared_ptr<const StaticMap>`.

A function that uses such data without taking the lock passes the question to its callers. The chain ends in a job or a
network handler, which takes the locks itself before the first use, or in a script export (`FO_SCRIPT_API`), for which the
script has taken them. Nothing is written on the function itself: when a caller has no lock, the finding names the caller and
the data that need it. A method that a library declares and may call itself has to take the lock too.

A thread holds its locks in a [sync context](../../explanation/runtime/server.md#entity-synchronization-and-locking). The
worker pool opens one for every job, and `ScopedSyncContext` opens a nested one. A job takes the lock first and then asks
whether the entity is still alive, because it may have waited for the lock:

```cpp
_workerPool->Submit([this, held = cr.hold_ref()]() FO_DEFERRED -> std::optional<timespan> {
    RequireCurrentSyncContext()->SyncEntity(held);

    if (!held->IsDestroyed()) {
        held->SendAndBroadcast_Moving();
    }

    return std::nullopt;
});
```

Cover comes in two kinds:

| Cover | Comes from | Ends |
|---|---|---|
| Own lock | `SyncEntity`, `SyncEntities`, `WidenEntities`, `EnsureEntitySynced`, creation of the entity | With the scope of its sync context, or with the next `SyncEntity` or `SyncEntities` of the same context |
| Through another entity | Its holder (the map of a critter, the critter of an item), or a list of a covered entity that names it | When scripts run or the thread waits for a lock, because the entity may get another holder then |

`SyncEntity` and `SyncEntities` give back what their context holds and take only what they are given, so pass everything you
need in one call. `WidenEntities` and `EnsureEntitySynced` add to the locks.

Keep the own lock of an entity that is needed after scripts:

```cpp
EnsureEntitySynced(cr); // A handler may take the critter off the map that covers it
OnCritterStopMoving.Fire(cr);

if (!cr->IsDestroyed()) {
    cr->SendAndBroadcast_Moving();
}
```

`EnsureEntitySynced` adds the lock of an entity that is covered already. It gives nothing away meanwhile, and throws when
the entity is not covered.

A wait for locks, also one in a nested scope, gives away all locks of the thread and takes them back at its end. The own
locks of the outer contexts are there again afterwards, but other threads have worked meanwhile, so every entity may have
ended. When a wait fails, the context that waited has no locks at all, not even those it had before. This is true of
`WidenEntities` as well; only `YieldLocks` has its locks back first. So a `catch` that goes on locks everything again, and a
`scope_exit` or a `scope_fail` that may run on this way uses nothing that needs a lock.

A new entity needs no lock while only the function that has made it knows it. Others know it as soon as scripts, an event, a
registry, a callback or a list that others can reach gets it, even inside another list or a capture, and even when its own
constructor gives it away. `EntityManager::Register...` takes its lock in the current sync context, so register it, or create
it through its manager, before that. A function that shows an entity of its caller to others does this in the scope of the
caller. The lock of a `ScopedSyncContext` of its own would end with the function, and the caller would go on without one.
Only `EntityManager` and `ServerEngine` can take such a lock directly, with `EnsureFreshEntitySynced`.

The engine is an entity too. One lock, the Game lock, protects its properties and the entities it holds. Take it where a
property is used, and give it back at the end of the same block:

```cpp
_engine->LockForPropertyAccess();
auto unlock_globals {scope_exit([this]() noexcept { _engine->UnlockForPropertyAccess(); })};
```

- Take the locks of ordinary entities first. A thread that waits for them below the Game lock may wait for one that waits for
  the Game lock.
- `LockForPropertyAccessShared()` is enough to read through a `const` object. No script may run below the shared lock.

Other fields of the engine class are not data of an entity. They are atomic, have a mutex of their own, or do not change
after the start.

### A field with a mutex

`FO_TSA_GUARDED_BY(_locker)` names the mutex of a field, of a static member or of a variable of a file. Clang asks for this
mutex, but does not look into constructors, destructors, `catch` handlers and functions with `FO_TSA_NO_ANALYSIS`, and does
not follow a reference to the field or its address. So the audit asks for it too, in every function that it follows:

```cpp
ptr<Part> part {_parts[index]}; // A name for the object: the guard and the use lead through the same one
scoped_lock locker {part->_locker};
part->_hits++;
```

- A mutex is held by a `scoped_lock`, `unique_lock` or `shared_lock` that has it as the only argument, from `lock()` to
  `unlock()` in the same function, and in a function or a lambda with `FO_TSA_REQUIRES(_locker)`. The condition of a `wait`
  needs that mark as well.
- `FO_TSA_REQUIRES` obliges every caller. A script export, a destructor and a callback that is kept or that a library calls
  cannot carry it: take a guard inside them.
- A `shared_lock` is enough only to read, and a call of a method that is not `const` counts as a change. `operator[]` of a
  map may add an element, so look the key up with `find`.
- Give a mutex back before scripts run, and before the thread waits for entities or for another thread. The audit does not
  look for deadlocks.
- A constructor and a destructor take the mutex like every other function. Often nobody else knows the object yet, or nobody
  knows it any more, but the guard costs almost nothing, and nobody has to find out whether a thread, a callback or a list
  has the object already. Only the first value of a field, in its declaration or in the list of the constructor, needs no
  mutex.
- All threads have a static variable in common, whatever is in it. One that changes needs a mutex with `FO_TSA_GUARDED_BY`,
  `thread_local` or an atomic type. An object needs nothing more when its class protects each of its fields in this way; what
  a field with `FO_LTA_ANY_THREAD` leads to is asked for as well. `const` is enough only when nothing behind it changes
  either: `static const shared_ptr<Cache>` is as open as one without `const`, so write
  `static const shared_ptr<const Cache>`. Behind a handle to a class with virtual methods an heir may have fields that
  change, so make that class `final`, keep the object itself in the variable, or give the variable a mutex.
- The fields of a set made with `FO_GLOBAL_DATA` follow the same rule. The macro settles only when the set is made and freed.
  Data that one thread alone uses are better in a local object of the function that this thread runs, as in the server
  applications.
- `FO_TSA_PT_GUARDED_BY` is refused. Mark a field of the object behind the pointer, or the pointer itself.

A field may have both a mutex and the mark `FO_LTA_ENTITY_STORAGE`. Whoever changes it holds the mutex and the lock of the
entity, so either of the two is enough to read it. A reference or an iterator into such a field ends with the next scripts,
like [every way into the data of an entity](#do-not-keep-a-way-into-the-data-of-an-entity).

### Check at run time only what comes from outside

Some code cannot know what it gets: a script passes an entity, a lookup by id returns one, a way up through the holders
has no fixed length. Check such an entity where it comes in, right before its first use:

| Check | Makes sure that |
|---|---|
| `ValidateEntityAccess(entity)` | the entity is covered and not destroyed |
| `entity->ValidateAccess()` | the entity is covered |

Both throw. Check nothing that is proved without it, because a reader would take the check for a doubt. The audit finds such
a check where the function itself has taken the lock, but not in a helper whose callers hold it. `EnsureEntitySynced` is not
such a check. It keeps the lock of an entity whose cover is known already.

A check answers for the variable that it gets. Put an element of a list into a variable of its own first: a check of
`list[i]` says nothing about `list[i]` in the next line. To keep the locks of a whole list, call
`EnsureEntitiesSynced(list)` and not a loop.

## Check entities again after scripts ran

An event (`Fire`), a script function (`ScriptFunc::Call`), an init script and every function that reaches one of them **runs
scripts**. After such a call every entity the function knows may have ended: `this`, parameters, locals and elements of
lists. Ask `IsDestroyed()` before the next use, or `IsDestroying()` when the use [gives the entity something
new](#give-nothing-to-an-entity-that-is-being-destroyed):

```cpp
auto item {CreateItem(pid, props)}; // OnItemInit runs here, and its handler may destroy the map

if (map->IsDestroying()) {
    _engine->ItemMngr.DestroyItem(item);
    return nullptr;
}

map->AddItem(item, hex, dir, nullptr);
```

- A use is a call of an entity method, an argument of a function that expects a live entity, or an event of that entity. The
  generated accessors of properties count as well, so read what you need before scripts run. Methods that touch only data
  without a lock, such as `GetId()` and `IsDestroyed()`, may be called at any time.
- Hold the entity through the call with `refcount_ptr`, `copy_hold_ref` or the caller's own hold. The question needs an
  object to ask ([references that outlive a call](#count-references-that-outlive-a-call)).
- Decide what the operation means when its entity is gone. Return, undo the unfinished part, or skip the element, but do
  not continue with half of the state changed.
- An entity from a registry, from a field without a mark or from a raw script pointer may have ended before the function
  started. Ask before the first use. The lists of holders and of neighbours, such as critters that see each other, need no
  question: an entity leaves them before it ends.
- Native code ends entities without scripts too. After `DestroyItem(item)` the item counts as ended, and so does every
  other name that may mean the same item.
- `FO_STRONG_ASSERT(!item->IsDestroyed())` is a claim and not a question, and it stops the server. The audit accepts it only
  where no script has run and nobody has waited since the entity was known to live. Elsewhere use `FO_VERIFY_AND_THROW`.
- In a `catch` block nothing is checked if scripts ran inside the `try`. `safe_call` swallows exceptions, so a check inside
  it proves nothing for the code behind it.
- After `MarkAsDestroying()` the function owns the destruction and finishes it.
- A script export receives live arguments: `NativeDataCaller` rejects destroyed ones unless the export allows them with
  `AllowDestroyedEntityArgs`. It keeps the elements of a list argument in memory during the call, but does not ask them.
- A part of an entity, such as its `Properties` or an event, ends together with it.

## Do not keep a way into the data of an entity

A reference to a field, a pointer to an element, a `span`, a `string_view`, an iterator and a range loop all lead into the
data of an entity. They stay right only until the data may change:

- when scripts run, also those below a [`WorldChangeBan`](#scripts-inside-native-work-leave-the-world-alone), which may still
  write properties;
- when the thread waits for a lock or a nested lock scope ends, because other threads work then.

Copy what is needed afterwards, or read the field again:

```cpp
auto items {copy_hold_ref(map->GetItems())}; // A handler may change the list of the map
EnsureEntitiesSynced(items); // or give an item to another holder

for (auto& item : items) {
    if (!item->IsDestroyed()) {
        OnItemCheck.Fire(item);
    }
}
```

A list with `static thread_local` is no copy of your own. Scripts may come into the same function on the same thread and fill
the list anew while the outer call still walks over it. The same is true of a list inside a `static thread_local` record and
of one that a method of a static object returns. Take a local list.

Never keep such a way in a field, a static variable, an object that others can reach or a callback that runs later. A
counted handle such as `refcount_ptr` or `shared_ptr` is no way into the data: it keeps its own object.

It keeps that object only while the handle itself exists. The unnamed result of a call ends with its statement, so give it a
name before you go on into the object:

```cpp
auto static_map {map->HoldStaticMap()}; // A handler may destroy the map, and its static content with it

for (const auto& item : static_map->GetStaticItems()) {
    OnStaticItemCheck.Fire(item);
}
```

The example visits the baked items only. `map->GetStaticItems()` also knows those that scripts have added or removed.

The same holds for every object without a name: `string_view title {strex("Window {}", index).str()};` leads into a text that
ends with the statement. A name helps only while the function runs. So return the handle or a copy, and not a way into the
object that a local handle keeps.

## Count references that outlive a call

An entity that has ended still answers `IsDestroyed()`, but only while something keeps its object in memory. A local variable
may use the hold of the caller. A place that outlives the call needs a `refcount_ptr` of its own: a field, also inside a
record or a list, a static variable, a capture of a callback that is kept for later, and everything in an object that
`safe_alloc` makes.

Plain handles are allowed there only in these places:

- a field with `FO_LTA_PROVIDES_COVER` or `FO_LTA_HOLDER_COVER`, because an entity leaves it before it ends;
- one single `ptr` or `nptr` that the constructor sets and nobody changes, when it names the entity that the object is a part
  of, or something that never ends, like the engine or a prototype. A static item is not such a thing: it goes together with
  the static content of its map;
- one single `ptr` or `nptr` that changes only together with a counted handle of the same entity in the field beside it;
- a capture that names an object which [ends the callback in time](#a-callback-that-leads-to-its-object).

For the second and the third of these the class is an entity or has `FO_LTA_ENTITY_STORAGE`, has a constructor of its own and
deletes copy and move, and the field is `const` or has `FO_LTA_ANY_THREAD`. A handle to the engine or to a prototype needs
none of this.

A player and its critter name each other through a **link**, an atomic pointer. Any thread may compare it without a lock, for
example to find out whether a critter has a player. The link of the critter keeps the player in memory, but whoever holds
the lock may cut the link and drop that reference between the read of the pointer and the use. So a use of the player needs
the lock of the critter, and so does a change of the link. Code without that lock takes a counted reference with
`Critter::GetPlayerForSend()`.

No code counts the references of an entity by hand: every `AddRef()`, `Release()`, `from_adopted_ref()`, `get_pp()` and
`release_ownership()` of one is a finding (`HandCountedEntity`). Counted handles do it, and two places have a tool of their
own:

- A link that keeps its entity in memory is an `atomic_refcount_nptr<T>`. It counts the entity itself, and `try_hold_ref()`
  gives any thread a reference of its own. `load()` only looks at the pointer.
- A script language counts its references itself. Its backend gives each of them away with `HandOverEntityRef(handle)` and
  takes it back with `TakeOverEntityRef(pointer)`. Only the files in `Source/Scripting/<Backend>/` may call these two
  (`ReferenceHandedOutsideBackend`).

An export with the tag `PassOwnership` needs neither: it returns `release_ownership()` directly.

### A callback that leads to its object

A callback that runs later, such as the body of a thread, may capture a bare `this` or a plain handle of its object only in
the cases below. They hold for objects of any class, not only for entities:

- it also captures `shared_from_this()`, `weak_from_this()` or another counted handle of the object;
- the object has the callback in a field of its own, and neither a method nor anybody else gives it on from there;
- the object is a part of something that never ends, like the engine, and stays there;
- the object ends the callback before any part of the object goes.

In all these cases but the first the callback would go on leading to the old object if somebody copied or moved the object.
So the class deletes its copy and move operations, unless a field that can be neither copied nor moved, such as a mutex or an
atomic one, forbids them already.

To end a callback means to join the thread that runs it, or to call a method of whoever keeps it that empties the field with
the callback, as `NetworkServerConnection::DropAsyncCallbacks()` does. That field has a mutex, and the callback is called
only under this mutex, so the method waits for a call that is running. Every way through the destructor meets this step:

```cpp
DebugServer::~DebugServer()
{
    safe_call([this] { Stop(); }); // May fail before it comes to the thread

    safe_call([this] {
        if (_thread.joinable()) {
            _thread.join();
        }
    });
}
```

- A `try` or a `safe_call` skips the rest when an earlier step in it fails, and the audit does not see that. Give each of
  these steps a `safe_call` of its own. First end whatever may give the callback away again.
- The parts of an heir go before the destructor of its base begins. So a class that overrides a method which the callback may
  reach, or that puts a callback of its own into the base, does the step in its own destructor, and the constructor of the
  base starts nothing.
- No destructor runs when a constructor fails. A constructor that gives a callback away has a `scope_fail` with the same step
  in front of that, even if the object itself never ends. Only a thread or a pool job that the last statement of the
  constructor starts needs none.
- The `thread` of the engine lets a running thread go when it is destroyed or gets another value. So refuse a second start:
  `FO_VERIFY_AND_THROW(!_thread.joinable(), "...")`. If the field with the thread has a mutex, the refusal and the start
  stand below the same guard.
- The field that leads to whoever keeps the callback is `const` or has `FO_LTA_ANY_THREAD`.

## Give nothing to an entity that is being destroyed

`MarkAsDestroying()` comes before the finish event, and only after the event the contents, the player and the neighbours of
the entity are taken away. What it gets in between may stay on a destroyed entity. A method that gives its entity something
new carries `FO_LTA_BEFORE_DESTRUCTION`. The mark stands on a parameter when the function gives something to its argument. At
every such call the audit wants an `IsDestroying()` that has answered no after scripts ran last. A method that reads, takes
something away or tells others about the entity has no such mark, because the destruction itself needs it.

Where an entity gets a new holder, and where two entities become neighbours or get linked, the audit wants this answer from
both of them. `SetParent` does not ask at run time.

A lookup still finds an entity that is being destroyed, and a script may pass one. So an export that adds something asks
first and throws. Reading stays allowed during the whole destruction.

A destruction has one owner. Ask `IsDestroying()` before `MarkAsDestroying()` or `MarkAsUnloading()`, because another thread
may have begun already. End what you have begun before every return: take the contents and the holder of the entity away,
call `MarkAsDestroyed()`, and only then `EntityManager::Unregister...`. An entity that is left in between can never be
destroyed again, so throw nothing in between either: ask everything before the first mark, and use `FO_STRONG_ASSERT` for
what only a mistake in the code could break.

## Keep lists and holders in agreement

The lock proof takes whatever a list of a covered entity names for covered too. At run time the lock covers an entity
through its holder, and `SetParent` sets the holder. Both must say the same at every moment:

1. An entity gets its holder first and then gets into the lists of that holder.
2. It leaves all these lists first and then loses the holder.
3. It leaves its old holder before it gets a new one. `SetParent` throws otherwise.
4. Neighbours, such as critters that see each other, have one holder and name each other. They forget each other before one
   of them leaves. Nothing may throw, run scripts or wait between the two halves of such a change, or the second half would
   come late or never.
5. An entity that has ended has no holder, holds nobody and is linked to nobody.
6. An entity of a class with `FO_LTA_FIXED_HOLDER` keeps its first holder to the end of its life.

The audit follows this order in every body. To show it who the holder is, compare the holders themselves:
`cr->GetParent() == map` proves it, and `cr->GetMapId() == map->GetId()` does not. An id is written apart from the holder, so
the two may disagree for a while.

A script [below a ban](#scripts-inside-native-work-leave-the-world-alone) cannot give an entity another holder, but it may
refresh what a critter sees or change the footprint of an item. So ask anew who is a neighbour after a property write.

Two checks at run time belong to the proof. `SetParent` refuses a second holder and a holder that the entity holds itself.
`Entity::VerifyDetached()` stops the server when an entity ends with a holder, while it still holds others, or while a
player and a critter are still linked.

## Scripts inside native work leave the world alone

Native code writes properties and asks predicates in many places. If a script could change the world there, each of these
places would need new checks. `WorldChangeBan` rules it out at run time. It covers

- native property writes, virtual property getters, property and prototype migrators;
- server visibility hooks and the gag callbacks of path search and of the search for an item on a hex;
- helper code of scripts that the engine calls while it converts a value or describes an exception, like `ToString`;
- destructors of AngelScript classes, and the comparison methods that an AngelScript `array` or `dict` calls;
- release functions of native script callbacks and modules, and the end of a script backend.

Below it a script cannot create, link or destroy entities, give them another holder, change the static items of a map,
generate map content, give locks away or wait for new ones. The attempt throws `WorldChangeBanException` into the script,
which does this work from an event or a time event instead. Property writes, walking on the same map and `Game.Lock` stay
allowed, so data may still change below a ban.

Each operation that changes the world calls `WorldChangeBan::VerifyInactive()` before its first change, on every way that
leads there. The audit proves that no script method and no callback reaches a change without that call. A script export, a
callback, a destructor, and a function whose address is taken or that a library calls, ask themselves. Any other function may
leave the question to its callers.

A property write made by a script has no ban of its own, because native code has nothing left to use after it. It is
still banned when the script itself runs inside one of the callbacks above.

## Callbacks

A lambda that runs inside the call that gets it has the locks of the code around it. A lambda that is kept runs later, from
a job, and has nothing: its entities are unchecked and not covered. The audit learns from the bodies of the called functions
which of the two it is. `FO_DEFERRED` tells the reader the same, and a wrong mark is a finding.

A call of a function object counts as a script launch, because nobody knows what is in it. For the same reason a new entity
needs its lock before it goes there. `FO_LTA_NO_SCRIPTS` on the object is a promise that whatever gets there runs no scripts,
ends no entity and leaves locks and holders alone. The audit checks everything that gets there: with the declaration, in
braces, as an argument, by an assignment or through a method of a container. It has to be a body that keeps the promise, or
come from another place with the same mark.

- The mark belongs on a function object, a function pointer or a library container of them. In a class of your own, mark the
  function object inside.
- A local reference or iterator to such a place has the promise of the place. Keep none in a field, a record or a static
  variable, return none, and take no pointer to it. A function that gets the place by reference has the mark on its
  parameter.
- Call a function with such a parameter by its name, because a call through a pointer hides what the parameter gets. For
  the same reason a lambda cannot have the mark on a parameter: give it a record with a marked field.

## Marks

The audit does not guess what a declaration means; the declaration says it. The marks are in `Source/Common/Common.h` and
are empty in every ordinary build. The prefix `FO_LTA_` stands for lifetime analysis. `FO_DEFERRED` has no prefix because
the lock audit reads it too.

| Mark | Place | Meaning |
|---|---|---|
| `FO_LTA_ENTITY_STORAGE` | class, field | Its fields are the data of an entity, and only the lock of that entity protects them. On a field with `FO_TSA_GUARDED_BY`: a change takes that lock as well as the mutex |
| `FO_LTA_ANY_THREAD` | field | It does not change once other threads can find the entity. It says nothing about the object behind a handle. On a callback: it takes the locks it needs itself |
| `FO_LTA_PROVIDES_COVER` | function, field | The entities it returns or names are covered by the lock of the object, or were created under the current context |
| `FO_LTA_HOLDER_COVER` | function, field | It leads to the holder of the object, or to others with the same holder |
| `FO_LTA_REQUIRES_COVER` | parameter of a script export | The caller holds the lock of the entity |
| `FO_LTA_FIXED_HOLDER` | entity class | It never moves from one holder to another |
| `FO_LTA_LOCKS_ITSELF` | entity class | Its own lock is taken around each use of its data, like the Game lock |
| `FO_LTA_WORLD_LOCKED` | function, callback parameter | It runs while every entity is locked |
| `FO_LTA_RUNS_SCRIPTS` | function declaration | The function reaches scripts. `--mode apply` writes and removes it; a missing or needless mark is a finding. A virtual method carries it on the base declaration |
| `FO_LTA_NO_SCRIPTS` | field, variable or parameter with a function object | The callback runs no script that could destroy an entity. A callback without the mark counts as a script launch |
| `FO_DEFERRED` | lambda | The callback runs later, from a job, and not inside the call that receives it |
| `FO_LTA_ACCEPTS_DESTROYED` | parameter, method | The function checks the entity itself, so a caller may pass a destroyed one, or call the method on it |
| `FO_LTA_BEFORE_DESTRUCTION` | method, parameter | It gives the entity something new, so the destruction of the entity must not have begun |
| `FO_LTA_OWNS_DESTRUCTION` | parameter | The function finishes a destruction that has already started |
| `FO_LTA_NEVER_DESTROYED` | entity class | A destruction of the object never begins, so nobody has to ask; only its memory has to be held. This is true of the engine, of prototypes and of static items |
| `FO_LTA_TRUSTED(assumption, print)` | function, class | The proofs take what it does at its word. The first argument names what they rely on, the second tells whether the text has changed since somebody last read it. See [what the proof takes on trust](#what-the-proof-takes-on-trust) |

After a change run `--mode apply` for `FO_LTA_RUNS_SCRIPTS` and place the other marks by hand, after reading the code that
they describe. The audit compares a mark with the code wherever the code shows the truth. For example, a list with
`FO_LTA_PROVIDES_COVER` has to follow the rules for holders, and a write to a field with `FO_LTA_ANY_THREAD` is allowed only
before others can find the entity.

## Cover marks on script exports

`FO_LTA_REQUIRES_COVER` and `FO_LTA_PROVIDES_COVER` become `[RequiresCover]` and `[return: ProvidesCover]` in the
managed API, and the managed analyzer rejects a script call that passes an entity it did not lock. The audit compares
the marks with the code:

- A parameter needs `FO_LTA_REQUIRES_COVER` when the export uses its data or reaches a check of its lock, directly or
  through any function it calls. A mark on a parameter that never gets there is a finding too. The export still checks the
  parameter at run time, because AngelScript, native scripts and tests call it without the managed analyzer.
- A function may carry `FO_LTA_PROVIDES_COVER` when everything it returns comes from storage of its receiver, from an
  argument with `FO_LTA_REQUIRES_COVER`, from a new entity or from another function with the mark.
- An export that returns a plain pointer returns something that its receiver or a covered argument holds. Whatever only the
  export itself holds needs a counted reference: give the export the tag `PassOwnership` and return `release_ownership()` of
  a counted handle. A list is `vector<refcount_ptr<...>>` and has no tag, because each scripting backend counts what is in
  it.

The receiver of a script method always needs cover and has no mark. The managed generator writes `[return: ProvidesCover]`
itself for the generated accessors of [entity holder
entries](../../explanation/entity-and-property-model/index.md#inner-entities-and-holders), because the holder covers the
entities that it owns.

## Write code that the audit can follow

What the audit cannot read is a finding (`UnfollowedEntityCode`), because an unread line would look like a clean one. Some
code is right and gets a finding all the same: the audit does not see why it is right. Write it in a form that shows it:

| Finding | Write instead |
|---|---|
| `list[i]` is asked in one line and used in the next | A name for the element, `ptr<Critter> cr {list[i]};` |
| A step of an iterator over entities, `erase` at an iterator | A loop over the list, `vec_remove_unique_value`, `std::erase_if` |
| `any_of`, `find_if` or `erase_if` has asked all elements, and a loop uses them | Ask in the loop that uses them |
| A loop over `{cr, target}` after `ValidateEntityAccess(target)` | `ValidateEntityAccess(entity)` in the loop |
| `std::copy`, `transform` or `fill` writes entities along an iterator, `std::tie` assigns them | A loop with `emplace_back`, `copy_hold_ref`, single assignments |
| A library gets a pointer to a method or a lambda with an `auto` parameter | A lambda whose parameter has a type |
| Only a handle names a list of entities: `unique_ptr<vector<ptr<Item>>>` | The list itself |
| An exception carries an entity | Its id |
| A `switch` or a loop over a range has a statement of its own in the head | The statement in front of it |
| Raw pointers or ids are compared to find out which entity it is | A comparison of the handles: `cr == target` |
| Neighbours are added with `map[id] = cr` and forgotten with `clear()` | `emplace` and `erase` for each of them, on both sides |
| One loop begins a destruction and another list ends it | The same list or the same getter in both loops |
| `vec_exists(list, cr)` or an id has shown that an entity is in a list | The element of the list itself, or a question to the entity |
| `if (found == cr)` has shown that both are the same, and only `cr` was checked | The name that was checked |
| An entity is used after the link or the holder that covered it is gone | `EnsureEntitySynced(cr)` before that |
| A part of the engine is read below the shared Game lock | A way to it that is `const`: `ptr<const ServerEngine>` |
| A job destroys an entity that has a holder | `SyncHolder(entity)` in a `ScopedSyncContext` of its own, or `ValidateEntityAccess` for both |
| An export with the tag `PassOwnership` returns a variable that holds `release_ownership()` | `return item.release_ownership();` |
| A field is an argument beside a call that runs scripts: `Send(cr->GetName(), Ask(cr))` | A variable for the answer in front of the call |
| A list from the caller is asked in one loop and its destruction begins in the next | The question right before the mark, in the same loop; leave out what is ending already |
| `slots.try_emplace(key).first->second = item` puts an entity into a marked map | `slots.emplace(key, item)` or `slots[key] = item` |
| A callback with `FO_LTA_NO_SCRIPTS` goes by its name into `emplace_back` or `insert_or_assign` | `std::move(body)`, or a parameter `const function<void()>& body` |
| A function puts a callback into a variable of its caller, and the caller runs it | One function that makes the callback and runs it |
| A library type makes an object whose constructor runs scripts or needs a lock: `std::pair<int, Mover> {1, cr}` | The object first: `Mover mover {cr};` |
| A class takes its constructors from a class template: `using Base<int>::Base;` | A constructor written out |
| A function puts a local handle into a list and returns `fog.get()` | `return _fogs.emplace_back(fog).get();` |
| Nobody sees whether a result leads into an object without a name: `const int& limit {LimitOf(*Capture())};` | A name for the handle, or a copy of the number |
| The order of a `set` or a `map` reads an entity | A list that `std::ranges::sort` puts in order |
| Nobody sees which function orders a container: `set<int, bool (*)(int, int)> sorted {order};` | A class, a lambda or a function by its name |
| A lambda is written inside a capture: `[step = []() { ... }]` | A name for the lambda in front, and a capture of this name |
| Names are given to the parts of an object: `static thread_local auto [first, second] {...};` | One name for the object |
| The threads of an object that may end are in a list | A field for each of them, or a counted handle of the object in their callbacks |
| The destructor takes a callback back with `_line->Listen({});` | A method that empties the field: `_line->Drop();` |
| A callback goes to an interface, and each implementation keeps it in a field of its own | The field, the setter and the method that empties it in their common base class |
| The thread of an object, or whoever keeps its callback, is reached through a helper, a getter, another variable or a part of the object | The field itself, in the method that starts it and in the destructor: `_worker = run_thread(...);`, `if (_line) { _line->Drop(); }` |
| A handle of a thread is moved out below a mutex and joined outside of it | A thread field without a mutex, which one thread alone starts and joins; only the flag that stops the work stands below the mutex |
| The destructor waits for a flag, a future or a condition variable | A thread of the object that it joins, or a counted handle of the object in the callback |
| A callback in a field of its object is copied into a thread of the same object: `_worker = run_thread("", _job);`. The constructor of an object that never ends copies it into a pool job: `submit_async("", _job);` | A thread or a job that calls the field: `_worker = run_thread("", [this]() FO_DEFERRED { _job(); });`, `submit_async("", [this]() FO_DEFERRED { _job(); });` |
| A guard of a second mutex stands between the refusal and the start of a thread whose field has a mutex | Both guards in front of the refusal, or a block of its own for the second guard and what it is needed for |
| Another class gives a thread or a callback away from a field with the same name | A name of its own for the field |
| An event is fired by another name: `auto& event {cr->OnMove};`, `event.Fire(cr);` | `cr->OnMove.Fire(cr);` |
| A flag, a pair or a `true` from a function says that a lock has been taken | A `return` in the `catch`, or a function that returns the locked entity or null |
| `EnsureItemTreeSynced(items)` has locked a list, and a later loop takes the items from their holder | `EnsureEntitySynced(item)` in that loop, right before it |

Keep entities out of these:

- a function that gets entities and whose body is in no audited file;
- a method of a class template that calls something on a value whose type only its instances know. Name the type of the
  value in a variable. A template that no code instantiates is not judged at all, except its virtual methods;
- a class whose base class is its own template argument;
- a function that a library or the compiler calls by itself, when it runs scripts or has to do with locks: a destructor, an
  operator, a comparator, `AddRef` and `Release`, a callback for log lines or exceptions that a library keeps;
- a pointer or a reference that leads to one of several variables, or to another one later;
- `goto`, a coroutine, a pointer to a member function that is chosen at run time, bytes that become an object with handles.

## Keep a reviewed exception in the code

Sometimes a use after scripts is right and the audit cannot see why. Put the reason next to the use:

```cpp
// FO_LTA_SUPPRESS: <why no handler can end this critter>
cr->SendAndBroadcast_Moving();
```

On a line of its own the marker covers the next line of code, and behind code it covers that line. A reason shorter than
eight characters and a marker without a finding both fail. Only a use after scripts and a script launch inside a callback
with `FO_LTA_NO_SCRIPTS` accept a reason. A lock, a list and a mark have to be corrected instead, and a marker above such a
finding is a finding too.

The [self-check](../../how-to/project/native-source-audits.md#entity-lifetime-audit) removes locks and checks one at a time
and reports each one that no proof needs. Some of them stay all the same, for example a refusal that has to come before the
first change. Say why in front of the statement; one comment covers statements in a row:

```cpp
// FO_LTA_KEEP: <why this stays although no proof needs it>
ValidateEntityAccess(member);
```

A script method with `FO_COVER_PRIMITIVE` or `FO_SINGLETON_LOCK` needs no such comment, because what it locks is for the
script. These comments and the marks are the only way to make an exception: the audit has no baseline.

## What the proof takes on trust

Tests or checks at run time answer for these:

- The lock primitives in `Source/Server/EntitySync.*` do what they promise. A context that holds the lock of an entity also
  keeps other threads from locking the holders above it, and it holds the lock of the critter or player linked to the
  entity, also after another context of the thread has moved or linked it (`Source/Tests/Test_EntitySync.cpp`).
- The script bridges check the cover of a receiver before they call its method, and `NativeDataCaller` rejects destroyed
  arguments.
- Some functions arrange something for all others. `RunScriptContext` gives each script call a scope of its own for locks,
  `SyncWholeWorld` locks every entity and the Game lock, `MarkAsDestroyed` checks that an entity has left all others, and
  `Entity::Release` frees an entity once, when its last counted reference has gone. Each of them
  carries `FO_LTA_TRUSTED(assumption, "print")` at its definition. The table `ASSUMPTIONS` in
  `BuildTools/native_source_audit/entity_lifetime_trust.py` says what each name stands for, and the print is made from the
  text of the function, or from the header and the source file of a class. A change of that text fails the audit
  (`UnreviewedTrustedCode`) until somebody has read it again and has written the new print into the mark. An assumption that
  no code carries is a finding as well (`AssumptionWithoutCode`).
- A list names an entity once, and an entity on several hexes leaves the same hexes that it got into. Asserts check the
  hexes.
- A player and a critter that are linked name each other.
- A custom entity uses the lock of its holder. `EntityManager::AttachCustomEntityToHolder` is the only place that gives it
  one.
- The last release of an object of an AngelScript class runs its destructor wherever that happens, and the audit does not
  see these places. A hook in the library runs every such destructor below a `WorldChangeBan`.

Nobody checks these, so keep them in mind in a review:

- Whether a script language gives back, once each, the references that its backend has handed over with
  `HandOverEntityRef()`.
- A forgotten `FO_LTA_BEFORE_DESTRUCTION`. By itself the audit sees only that an entity gets a holder, a neighbour or a link.
- A local `ptr` that outlives the last counted reference to its entity or static item.
- A way into an object after its local handle has ended with a block or has got another object, and a way that a method, an
  out parameter or a field has kept.
- An entity with a holder whose lists do not name it. The audit proves only the direction that the locks need: whoever is in
  a list has the owner of the list as its holder.
- Whether both sides agree where a relation stands in fields without a mark: attached critters and their master, off-map
  groups, spectators and the map that a player views. The locks and lives of these entities are proved.
- A pointer to something behind a mutex, used after the mutex has been released. Clang and the audit check the field and not
  what was taken from it.
- Data with a mutex after a `const_cast`, and in a copy of the whole object when its mutex lies outside of it. The audit does
  not see a mark inside a macro, and takes the mutexes of two base classes for one when they have the same name. It takes two
  classes of the same name in different namespaces for one, too.
- A field without a mark in a class that stores no data of an entity, even beside a mutex that guards other fields of that
  class. Nothing tells the audit which threads use the field.
- The first value of a field with a mutex when an earlier value in the same list has given the object away.
- What a class of a library or of `Essentials` changes below `const`, and what a constant function object changes in its
  captures.
- A `thread_local` variable whose address goes to another thread, and what a plain `thread_local` pointer leads to: others
  may know the object as well, and scripts that come in again may change a list in it.
- The order of the steps in a destructor: something that a thread uses goes before the `join()`, or gives a callback away
  again after it was taken back.
- The order of the fields: a part of an object calls a callback of that object in a thread of its own and joins this thread
  in its own destructor, and by then all fields behind the part are gone. Put the part behind the fields that the callback
  uses, or let the destructor of the object take the callback back first.
- A callback that another class copies into a field of its own out of the field where its object keeps it.
- An heir that the callback of its base reaches by a cast or by a pointer to a part of the heir.
- An exception, after a thread has started, in the constructor of the engine or of the owner of an object that never ends,
  and in the constructor of such an object itself after it has given a callback to a part from a library, such as a
  `work_thread` or a timer.
- An object that the engine lets go before it ends itself: a handle that is reset or gets another object, an element that a
  list or a map gives up. Its destructor, or whoever takes it out, has to end its callbacks.
- A local thread that the function joins on some of its ways only, or behind a step that may fail.
- An object that a function got as a handle or a reference and that a callback captures: the caller has to keep it for as
  long as the callback may run.
- The memory order of atomic fields, and two atomic fields that belong together.
- Scripts, a wait for entities and a wait for another thread below a mutex. Debug builds [notice two mutexes that are taken
  in different orders](thread-safety-analysis.md), but not this.
- What `FO_TSA_ASSERT_CAPABILITY` claims. The audit checks only that the function can throw and that nothing overrides it.
- The answer of `IsDestroyed()` for an entity that this thread does not hold: another thread may end the entity right after
  it. The audit asks for the lock where data is used, but not where a list with a mutex of its own changes, such as the list
  of event handlers. The script bridges check the lock before they add a handler.
- A destroyed entity that goes to an event. `Fire` accepts it. AngelScript handlers are not called then, while handlers in C#
  and in native libraries get it and fail when they use it.
- A direct read of a field of an entity that a function accepts with `FO_LTA_ACCEPTS_DESTROYED`. Calls of its methods are
  judged.
- An exception that a called function throws in the middle of a destruction.
- An entity that leaves the lists of its holder and keeps the holder, because the code returns or throws between the two.
  The lock of the holder covers it all the same, and `VerifyDetached` stops the server when that holder ends.
- Writes to an object of a class with `FO_LTA_NEVER_DESTROYED`, such as a prototype. Keep such objects `const`.
- A destructor that runs scripts or releases a lock, when the object is a temporary, a parameter or the variable of a loop.
  Destructors of other local objects are followed.
- Native code that changes a container and goes on with an iterator or a reference into it, or resets a handle and goes on
  with what the handle has kept, with no script in between.
- What an order does that stands only in the type of a container: `set<int, decltype([](int a, int b) { return a > b; })>`.
  Which function it is when `make_unique` or `emplace_back` gets a pointer to the order.
- A callback that keeps `weak_from_this()` beside `this`: it has to ask the weak handle first.
- Classes of foreign libraries and plain bytes (`span<uint8_t>`, `void*`) are taken for values without a way into entity
  data.
- The fields of a class whose base has a mutex. The transports keep fields there that only their own I/O thread uses.
- The fields of a derived class when a handle names its base and the base has no virtual methods, and whatever a function
  object in a field returns.
- Plain handles to new static items in a list that an export returns. Return `vector<refcount_ptr<StaticItem>>`.
- Which functions of Mono and AngelScript run scripts, and which library functions only keep a callback for later. The tables
  `RUNTIME_ENTRIES` in `entity_lifetime_flow.py` and `JOBS` in `entity_lifetime_callbacks.py` name them, both in
  `BuildTools/native_source_audit`. Compare them with the library after an update.
- Two things that the rule about bans does not count as a change of the world: an entity that is created or registered
  without a holder, and a stored list of ids.
- Code outside the audit: unit tests, generated files, the `.cpp` files of `Essentials` and `Frontend`, and script backends
  that the audited build leaves out. The same goes for a callback that an embedded client gives to the server.
