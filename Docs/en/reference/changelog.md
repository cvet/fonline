---
layout: default
title: Engine Changelog
locale: en
document_id: engine-changelog
permalink: /Docs/en/reference/changelog.html
---

# Engine Changelog

Developer-visible FOnline changes and migration notes are maintained here in English and Russian. The current development version is owned by [VERSION](https://github.com/cvet/fonline/blob/master/VERSION). [Versioning and release rules](../how-to/release/versioning.md) define CalVer, release dates, immutable tags, and compatibility boundaries.

## Unreleased

### Added

- The `entity-lifetime` audit proves at build time that native server code uses an entity only under a lock that covers it and only while the entity is not destroyed, and that an entity whose destruction has begun gets nothing new. In every class of the server it also judges data with `FO_TSA_GUARDED_BY`, static variables, and callbacks that keep a bare `this`. It follows every path through the server and the native code of the project. The audit runs in the `validate` workflow and with `validate.sh entity-lifetime`. It has no baseline file: comments and marks in the code say what it has to accept. The rules and the marks (`FO_LTA_RUNS_SCRIPTS`, `FO_LTA_PROVIDES_COVER`, `FO_DEFERRED` and others) are in [Entity Lifetime and Cover](../contributing/coding-contracts/entity-lifetime.md), the commands in [native source audits](../how-to/project/native-source-audits.md#entity-lifetime-audit).
- The same audit derives `FO_LTA_REQUIRES_COVER` and `FO_LTA_PROVIDES_COVER` of the server script exports from the code. 79 parameters now carry the first mark instead of three, for example both critters of `Game.GetDistance` and the entity of every `Game.Destroy*` function. The generated accessors of entity holder entries declare that the records they return are covered.
- The managed cover analyzer keeps the cover of a collection through `Where`, `First`, `OrderBy`, `ToList` and similar operators, through `Find` and `FindAll` of `List<T>`, and through collection literals. It no longer reports an entity that is set to `null` beside the `await` that lost its cover.

- `atomic_refcount_nptr<T>` is a counted pointer that threads share: any thread can take a reference of its own from it, and the last one frees the object. `ServerEntity` and `Critter` use it for the links to the holder and to the player.

### Changed

- The macros `FO_VALIDATE_ENTITY` and `FO_VALIDATE_ENTITY_ACCESS_VALUE` are removed. Methods of server entities no longer check at run time what the audit has proved. Code that gets an entity from a script or from a lookup calls `ValidateEntityAccess(entity)`, which now refuses a destroyed entity too.
- A callback that the engine runs inside its own operation cannot change the world. It cannot create, move, link or destroy server entities, cannot change the static items of a map or generate map content, and can neither give locks away nor wait for new ones. This covers setters and reactions of a property that native code writes, getters of virtual properties, property and prototype migrators, server visibility hooks, the `gag` callbacks of path search and of the search for an item on a hex, destructors of AngelScript classes, comparisons of AngelScript objects that an `array` or a `dict` makes, destructors of the objects that a native script library has captured in a callback or keeps in a module, and script code that the engine calls while it converts a value or describes an exception, for example `ToString`. The attempt throws `WorldChangeBanException` into the callback before anything has changed. Setters and reactions of a property that a script or a client writes are not limited. See [property callbacks that cannot change the world](../how-to/scripting/lifecycle-and-concurrency.md#property-callbacks-that-cannot-change-the-world).
- `Critter.GetMovingContext()` and `Critter.MoveToHex()` give a server script a copy of the movement plan. The copy does not change when the critter moves on or stops.
- `Critter.MoveToHex()` answers only for the movement that it has planned itself. When a handler stops, redirects or destroys the critter before the call returns, the script gets this plan as a stopped one. It used to get the plan of the handler.
- A server script needs `Game.Lock()` to use entities that `Game` itself holds. Without it the call throws `Game data access without the Game lock`. The lock used to be required but was not checked.
- A server script cannot write properties of prototypes and static items, because every thread reads them without a lock. It also cannot move or destroy a static item, make it persistent or put something into it. Such a call throws an exception.
- The server saves a written property value and sends it to the clients before script reactions run. Script reactions used to run first. Only the value of an item property is still sent after them.
- A transforming setter that destroys its entity ends the write with the exception `Property setter destroyed the entity before the value was stored`, and nothing is stored. When a reaction destroys the entity, the value stays stored and the later reactions do not run. The write used to go on with the destroyed entity in both cases.
- A setter or a reaction cannot wait for entity locks while a script writes a property of `Game`. The wait throws an exception. The write holds the Game lock until the reactions have ended, so two threads could block each other for good there.
- A setter or a reaction of a `Game` property that a script writes cannot destroy or unload a critter, destroy or regenerate a map or destroy a location. The call throws before it changes anything, because it could need a lock halfway.
- A reaction that throws no longer breaks off the operation of the engine that writes the property. The exception is reported, the value is stored, the other reactions run and the operation comes to its end. An item, a critter or a player could stay halfway between two holders before. A write from a script still throws.
- The job of the player closes a connection whose output has failed. A failure of the compression, the secure channel or the transport used to reach the code that sends, for example in the middle of a move.
- A lasting job of the server goes on after a run that has failed: the exception is reported and the next run starts 100 ms later. This holds for the jobs of players, movements and time events, for the game time, the health file and the sync points. Such a job used to end for good. `WorkerPool` repeats every job that has a key.
- A lock request that gives up after too many attempts throws `EntitySyncRetriesExhaustedException`, which is derived from `EntitySyncException`.
- `Game.LastEntityId` accepts no reactions: it has the flag `NoPostSetter`, because the engine must not hand out an ID whose range has not been saved.
- A server script can write `Hidden` of an item in an inventory while it holds only the lock of the item. It needs the lock of the critter too only if the project shows the item to others. The write used to need both locks for every item and threw an exception when the value had already changed.
- Moving an item to a critter, a map or a container that is being destroyed throws an exception before anything changes. The item used to leave its holder and stay without one.
- When a script stops or restarts the movement of a critter in a reaction to `Hex`, `HexOffset`, `Dir`, `MovingSpeed` or `IsMoving`, the current step ends there. A stop whose reaction has started a new movement does not fire `Game.OnCritterStopMoving`.
- `Critter.IsSee`, `Critter.GetVisibilityMode` and `Game.DbHasEntity` need no lock of their argument.
- A script that destroys a map or a location no longer needs the locks of the players who watch it. The engine takes them itself, one after another.
- In a server script in AngelScript, the `Has<Component>` properties of an entity need the lock of the entity, as its other properties do. The components of `Game` need no `Game.Lock()`.
- A server script in AngelScript needs the lock of an entity to fire its events, and the locks of a custom entity and of its holder to destroy it with `Game.Destroy` or `Game.DestroyAll`. Managed scripts needed them before.
- A call in AngelScript that goes on after a suspension is the first one of its own call stack. A stack trace ends with the text of the calls that stood around it when it was first suspended, at most 32 frames. A debugger step at its end no longer goes back to the caller.
- AngelScript refuses a delegate as a getter or a setter of a property: pass a global function to `SetPropertyGetter` and `AddPropertySetter`. The script compiler reports it.
- `Yield` throws `Can't yield in a comparison or a destructor` in `opCmp`, `opEquals` and destructors of AngelScript classes.
- `RunScriptGC()` on an AngelScript server only asks for a search for cyclic garbage. The server makes the search while no worker thread runs a script, and also without a request when enough new objects have come. It no longer searches at the end of script calls.
- A native script library registers global functions and remote call handlers only until the script modules are initialized. A later registration throws an exception, because every thread reads these tables without a lock.
- The host of native script libraries refuses a destroyed entity with `Native script entity is destroyed` when a library reads or writes its property, calls its method or uses its event. A library can still ask for the info and the name of such an entity and unsubscribe from its events. A property read in a visibility hook checks the lock of the entity like any other read.
- A native transport gives the address of the peer to the constructor `NetworkServerConnection(settings, {.Host = host, .Port = port})`. The address and the settings of a connection are constant.
- `MapManager::GetStaticMap()` returns `shared_ptr<const StaticMap>`. Nobody changes the baked content after it has been read, so native code gets static items as `const`, and `StaticMap::CritterBillet` is a record with the id, the prototype, the properties, the hex and the direction instead of a critter.
- `Map::GetStaticItems()` and its siblings give native code static items in counted handles, `refcount_ptr<const StaticItem>`. `ScriptArray` and `ScriptDict` are not copied by a constructor or an assignment any more; `CopyFrom()` copies their contents.
- `GlobalSettings::GetCustomSetting()` returns a copy of the value and `FindCustomSetting()` an `optional<any_t>`. `Properties::StoredData::Data` is a vector and no longer a pointer to one. `ScriptSystem::FindFunc()`, `GetCallback()` and `ScriptFunc` work with `const ScriptFuncDesc`.
- `AppRender::MAX_ATLAS_WIDTH` and `AppRender::MAX_ATLAS_HEIGHT` are atomic. `AppRender::MAX_BONES` is removed, because nothing used it.
- An entity has to leave its holder, its contents and its links before it ends. `Entity::VerifyDetached()` checks this at the end of each life and stops the server otherwise.
- The run-time check that the current thread covers an entity costs about half as much: it no longer counts references when the entity's own lock is held.
- The cover marks of native script exports are renamed: `FO_REQUIRES_COVER` is now `FO_LTA_REQUIRES_COVER` and `FO_PROVIDES_COVER` is now `FO_LTA_PROVIDES_COVER`. All marks of the lifetime analysis share the prefix `FO_LTA_`. The managed attributes `[RequiresCover]` and `[ProvidesCover]` keep their names.

### Fixed

- Server threads no longer use the same data at once in the places that the audit found. They were lists of event handlers and time events, movement plans read by scripts, spectators of a map, engine properties such as the synchronized time, custom settings, the baked content of a map, the choice of a random text variant, custom entities held by `Game`, and the number of exceptions in the window of the server. A thread that sends to the player of a critter, or works with an off-map group or attached critters, now keeps them in memory meanwhile.
- The server no longer throws in the middle of an operation, hangs or stops when an event handler destroys an entity that the operation still uses. This was possible when an item was added, moved or refreshed, a critter attached or transferred, a map generated or regenerated, a location created, a player logged in and a movement stopped.
- Two threads no longer work with the same entity at once after a nested call has waited for locks. During the wait another thread could link a player to a critter or give an entity another holder, and the outer call then went on with locks that no longer kept others away. Now it gets the locks that match the new links and holders.
- A wait for entity locks that ends because the server stops no longer takes the locks away from the outer calls of the same thread.
- The destruction of a critter, a map or a location comes to its end when a wait for the locks of a holder or of a spectator is aborted or gives up. The entity used to stay half destroyed.
- A critter no longer gets onto a map whose destruction has begun while the critter was being loaded.
- `ServerEngine::Lock()` with a time limit no longer leaves the server stopped when the limit runs out just as the lock is given.
- A map no longer stays unreadable for good when its background read could not be started.
- A managed exception whose `Message` or `ToString` throws is reported with the name of its class. The second exception used to pass through native code of the engine.
- A failure of the AngelScript debugger no longer breaks off the script at which it stands. An AngelScript setter that throws no longer leaks the value, and a function that throws no longer leaks an array or a dictionary that it was given to change.
- A native exception whose text is not valid UTF-8 no longer looks like success to managed code.
- A critter that is unloaded while it moves and is loaded again at once can move again. It used to stand still for good.
- A player who watches a map gets its later changes after one update of the view has failed.
- A failed load of a critter or a container no longer leaves items in memory that belong to another holder, and generated map content no longer leaves an item there whose map or holder ends while the item is created.
- Map content with a multihex item that reaches beyond the target map is refused before anything has been created.
- The mapper keeps an edit whose reaction throws, together with its undo step. The property used to change without one.
- A custom entity no longer uses the lock of a holder that has already been freed. The Game lock no longer stays taken for good after a call that held the last reference to an entity of `Game`.
- The server no longer stops when the destruction of an item begins while the events of its removal or creation run. The move returns `null`, and `CreateItem` throws `Item destroyed during init`.
- The server no longer stops when the finish event of a critter, an item or a map leaves its caller without a lock that covers the entity.
- A critter can be unloaded when its unload event moves it to a map that the caller has not locked. The unload used to fail half way, and the critter could never be unloaded again.
- An item that is being destroyed no longer comes back with its critter that is unloaded meanwhile. A critter that a script destroys during its load no longer comes back when the load fails.
- A critter can be loaded again after a load that failed while another thread was destroying one of its items. The saved critter used to name the destroyed item, and no later load could succeed.
- A static item that was loaded at run time stays in memory while its own function unloads it.
- `Map.Regenerate` throws `Map content destruction made no progress` when scripts keep adding content to the map while it is being cleared. The server used to stop.
- A damaged file with the static content of a map no longer crashes the server while it loads a saved map. The start fails with an error, and the log names the map.
- A property value is saved even if sending it to a client fails.
- The riders of a vehicle or a mount no longer stay one step behind it when a handler ends its movement, or when the rest of a player's stop request is refused.
- The TCP and UDP transports no longer leave data unsent until the next send when one thread adds it just as another one finishes sending. The in-process transport no longer swaps two batches that two threads send at once.
- The server no longer uses the sockets of its connections after their I/O context has ended at shutdown.
- The Windows service `<Game>_ServerService` no longer initializes the application a second time, which stopped it at every start. It now reads its settings from the registered command line and from the start parameters. The start parameters win, except for `Common.UserWritablePath`. After a failed start or a panic of the database the service reports exit code 1, and the last lines of its log are no longer lost. It reports its start to Windows before it initializes itself, and it stops the server when Windows shuts down.
- When a handler of `OnItemOnMapDisappeared` destroys the item, the other observers on the map still hear that it is gone. Their clients used to keep showing it.
- A `NetworkServer` that is destroyed without a shutdown waits for its thread. The thread used to go on with freed memory.
- A connection whose setup fails closes its transport, and the transport no longer calls functions of the freed connection.
- A property handler that throws while a critter is attached, or gets or loses its player, no longer leaves half of the link behind. Such a critter could not be detached or destroyed any more.
- A new connection no longer logs in to a player that is logging out or being destroyed. The login is refused with `Existing player is logging out and cannot reconnect` and has to be repeated. The logout used to end the new session too.
- An unloaded entity with time events no longer stays in memory until the server stops.
- A player's critter that is already being unloaded or destroyed when its map goes leaves the map without entering an off-map group. `Game.OnMapCritterOut` still fires, but `Game.OnOffMapCritterIn` and `Game.OnOffMapCritterOut` no longer follow for such a critter.
- Everybody who is connected when the server stops gets the disconnect reason `ServerShutdown`, also before the login. A real connection used to end with `ClientClosed`.
- `Game.DestroyMap`, `Game.DestroyLocation` and `Map.Regenerate` throw an exception while a player's critter on that map is being transferred or its view is being updated, for example in `OnMapCritterIn`. The map stays as it was. The server used to stop, because the player's critter could not leave the map.
- The managed analyzer no longer takes a conditional acquisition for a proof. A helper that starts with `if (near && !await Sync.Widen(cr)) { return; }` used to count as one that gives the caller its cover back.
- A component or event handle in AngelScript keeps its entity in memory. A script that kept only such a handle could use freed memory.
- A resumed AngelScript call and the call that started it no longer use the same context from two threads. A resume that was planned for a call that has ended no longer wakes another one.
- `GetContextExceptionCount()` in AngelScript starts at zero for every call. It used to include the exceptions of earlier calls.
- An exception in a comparison or a destructor of an AngelScript class gets into the log. It used to be lost or to replace the exception of the call around it.
- The garbage collector of AngelScript no longer reads objects that scripts of other threads are changing.
- A native script library may give back its last reference to an entity inside a reaction, a method or an event of that entity. The engine used to go on with freed memory.
- A list of entities that an engine function returns to a native script library keeps them in memory until the library has its own references. They could be freed before the library read the list.

### Migration

- A project with native server code adds `native_source_audit.py entity-lifetime` to its checks and deletes `FO_VALIDATE_ENTITY` and `FO_VALIDATE_ENTITY_ACCESS_VALUE`. Call `ValidateEntityAccess(entity)` for the entity arguments of script exports instead, and mark a method that used `NOT_DESTROYING` with `FO_LTA_BEFORE_DESTRUCTION`. Then run the audit once with `--mode apply` and place the other marks by hand.
- A callback listed under Changed that creates, moves, links or destroys an entity or waits for entity locks must do it from an event or a time event instead. Run the gameplay tests: the exception names the reason.
- A server script that keeps a `MovingContext` to learn how a movement ended asks the critter instead: `IsMoving()`, `GetMovingState()` or `GetLastMovingRevision()`.
- A server script that corrects a property value in a reaction does it in a transforming by-reference setter instead, because the clients have already got the first value when the reaction runs. A script that hides an entity in a reaction hides it before it writes the public property.
- A setter or a reaction of a property of `Game` that waits for entity locks starts a time event and takes the locks there.
- Native code that has to learn about a failed reaction or a failed save of an engine property calls `Properties::SetValue()` itself below a `WorldChangeBan`: `Set<Property>()` opens the ban as well, but only reports the failure.
- Lock the entity before a server script in AngelScript reads `Has<Component>`.
- A native transport of a project passes host and port to the constructor of `NetworkServerConnection` and no longer assigns `_host` and `_port`. Native code that keeps the result of `GetStaticMap()` or `FindFunc()` changes its type to `shared_ptr<const StaticMap>` and `nptr<const ScriptFuncDesc>`.
- Replace `FO_REQUIRES_COVER` with `FO_LTA_REQUIRES_COVER` and `FO_PROVIDES_COVER` with `FO_LTA_PROVIDES_COVER` in the native sources of the project. The old names no longer exist, so a source that still uses them does not compile.
- The managed analysis of server scripts reports more calls with `FOSYNC002` and `FOSYNC009`. Lock the entity before the call, or declare `[RequiresCover]` on the helper that receives it. Only `FO_LTA_REQUIRES_COVER` parameters that the engine already checked at run time are reported, so no working call changes its behavior.

## Current - 2027-01-01

### Added

- Add signed content-update manifests, external artifact sources and their server script API, an extensible transport hook, UDP fast downloads, SHA-256 integrity checks with resumable transfers, and incremental `.fores` resource patches. See the [client updater](../explanation/runtime/client-updater.md) contract.
- Server scripts can steer external update sources: `Game.OnContentUpdateSourceDegraded` reports a source that clients failed to use, `Game.GetContentUpdateSource` returns its state and feedback counters, and `Game.OnContentUpdateSourceSelect` narrows and orders the providers offered to one connecting player. Direct server delivery stays available in every case.
- Command-line logs and the agent settings tool always mask `ServerNetwork.UpdateManifestSigningKey`, even when a project replaces `Common.SecretSettingTokens`.
- A client that loses the server connection while it downloads from a mirror or over UDP keeps the transfer, reconnects and finishes the update. An error right after such a transfer ends the update as failed instead of closing the client.
- The update screen lines about mirrors, the fast channel and the update list can be translated with new keys of the `Updater` collection.
- An exported method can return `vector<refcount_ptr<T>>` of a native type with `ExportRefType ... RefCounted` too, so the objects stay alive until the script has its array.

### Migration

- Rebuild every native role and extension, regenerate script bindings, and rebake matching resources for the updater integration. Updater protocol 6, manifest format 6, and `MigrationRule Version 0 0 108` require a coordinated client/server update. Production deployments enabling `Network.UpdateManifestSignatureRequired` must configure trusted public keys and the server signing key before serving updates. No persisted entity-data migration is required.

## 2027.1.2-dev - 2027-01-01

### Added

- `Render.Backend` names the graphics backend: `OpenGL`, `Direct3D`, `Vulkan` or `SDLGpu`. An empty value takes the preferred backend of the platform. An unknown word and a backend that is not in the build stop the start, but not when a player wrote them.
- The bake checks every setting that takes a word, in the root config and in each sub-config, and stops at an unknown word.
- `Packaging.MsiUriScheme` is the link scheme that the Windows installer registers. An empty value registers none.
- `Game.OnCritterAnimationDrivenBone(cr, boneName, elapsed, bodyTurn, angle)` on the client and in Mapper lets a project turn bones of a critter model on top of the playing clip: steering wheels, skis, turrets. The model description names such a bone with `DrivenBone <bone> <axis> <max-degrees>`. See [driven bones](../how-to/content/model-format.md#mounted-riders-ik-and-driven-bones).
- A property may name a function of any type: `ScriptFuncType = callback(<result>, <arguments>)`. The server bake checks the authored name against that type for project properties and for entities placed on a map.
- `Critter.GetTopScreenPos(pos)` on the client gives the middle of the top edge of the critter's view rectangle in screen pixels.
- Native code may call `MapView::GetMapCompositeRect(draw_area, target_size)` to composite its own map-sized surface.

### Changed

- The settings of the Engine are regrouped: one group covers one subject and has one recipient. 183 names stay, 121 change, 34 settings are gone and one is new. `Hex`, `Animation`, `Timer`, `Input` and `CritterView` disappear. `Script`, `Movement`, `ClientMovement`, `ServerMovement`, `Window`, `Model`, `Updater` and `ServerWindow` are new. The [settings guide](../how-to/migration/engine-settings.md) has the tables.
- An old name stops the bake, the server and every tool, and the message names the replacement. A client skips an old name in the options that a player saved, and a packaged client also on its command line, so nothing on a player's machine stops the game. The check lasts until 31 December 2027 and now includes `Render.ModelDirectDraw`. A project cannot declare a setting under an old name until then.
- A client profile holds only `Common` and `Client` groups. Settings of the baker, the script build and Mapper no longer reach players. `Packaging.*` and `Android.*` stand in no profile, so a signing password does not travel in a server package.
- The packager reads its settings from the project config with the selected sub-config and resolves `$ENV{}`, `$FILE{}`, `$TARGET_ENV{}` and `$TARGET_FILE{}` in all of them. A setting that is missing there or begins with `+` stops the package. `package.py include` requires `-config`.
- Scripts of every backend see the settings of their own side only. AngelScript showed all of them before.
- Outside the game world a model rests in the first `Anim` entry of its description, and the bounds of this clip give its frame in the interface. See [the model format](../how-to/content/model-format.md).
- `Render.FrameRateCap` replaces `Render.FixedFPS` and `Render.Sleep`: 0 means no cap and gives up the processor after every frame.
- `ServerNetwork.PingPeriodMs` and `Server.FrameTimePeriodUs` must be above 0, and `ServerNetwork.MaxMessagesPerProcessPass` must not be negative. The server refuses to start otherwise.
- An unpackaged start without the baker library logs a warning while a bake output exists. It opened an error dialog before.
- `Game.SetUserConfig` refuses an old name. A saved value that the current program does not accept is skipped at the next start with a warning instead of stopping it. The same holds for the command line of a packaged client. `ClientNetwork.ProxyType` is never skipped: an old number becomes its word, and the connection refuses an unknown word.
- Projects own the sight range of a critter and the queries built on it, the fog and attack zones of the map, the functions named by static items, the steering of models, the position of name text, the time without a player and the last controlled critter. The Engine keeps the mechanisms under them: visibility rules, map render events, `Game.OnStaticItemWalk`, driven bones, property reactions.
- `RotationBone <bone> <share>` names every bone that turns with the look and its share of the turn. The settings `Render.HeadBone`, `Render.LegBones`, `Render.CritterBodyTurnFactor` and `Render.CritterHeadTurnFactor` are gone. Bones outside the turned part always follow the movement clip.
- `Map.SetDayColors(mapDayColor, mapLightCapacity, globalLightCapacity)` lost the global colour, which nothing drew.
- An unknown flag in a property declaration stops the bake. It was ignored before. Every error in a declaration names the file and the line.

### Removed

- The script enumeration value `CritterAnimationContext.Preview`, which no event ever carried.
- The refusal of `Baking.ResourcesDir`, `CacheResources`, `PlatformBinaries`, `ClientResources` and `ServerResources`. It ended with its date, and these names are unknown project settings now.
- Native `RenderType::Metal`, `GlobalSettings::Draw` and the build flag `FO_HAVE_METAL`. There was no Metal renderer.
- `Critter.LookDistance`, `Map.GetCrittersWhoSeeHex`, `Map.GetCrittersWhoSeePath`, native `GeometryHelper::IntersectCircleLine`.
- `FogLayer`, `Map.AddFog`, `Map.RebuildFog`, `EffectType.Fog`, `EffectType.FlushFog`, `Game.OnRenderMap_BeforeFog`, `Game.OnRenderMap_AfterFog`, `Game.OnRenderMap_AfterSpritesAndFog`, the core effects `Primitive_Fog.fofx` and `Flush_Fog.fofx`.
- `Item.StaticScript`, `Item.TriggerScript`, `Game.CallStaticItemFunction`, the markers `ItemStatic` and `ItemTrigger`.
- `Critter.GetSteerAngle` and the model token `SteerBone`.
- `Critter.GetPlayerOfflineTime`, `Player.LastControlledCritterId`, `Critter.NameOffset`, `Critter.GetTextPos`.
- `Game.PlayVideo`, `Game.IsVideoPlaying`, `Map.RunSpritePattern`, `SpritePattern`, `EffectType.RainSprite`, `Map.GlobalDayColor`, the property flags `Historical` and `Quest`, `Game.HistoryRecordsId`, the built-in `History` collection.
- `Game.GetAllNpc` and the server method `Critter.RefreshView`, which repeated `Game.GetCritters` and `Critter.RefreshVisibility`.

### Fixed

- The mask of indoor areas follows a change of the window size. Weather covered the wrong part of a roof before.
- Mapper no longer writes its window size into the options of the game client.
- The packager ignored sub-configs for web pages, compression levels and the installer, and it looked for Android values in a client profile that has none. An Android package got the application id of the template.
- `DataBase.OpLogPath` without the extension `.oplog` gave one file for the pending and for the committed log. The committed log is `<name>-committed<extension>` for any name.
- `Model.Quality = Automatic` follows a frame cap that changes while the client runs.
- `Packaging.BundleCompressLevel` applies to every entry of a ZIP bundle. Linux executables, the files of a portable package and the files of `package.py include` took the zlib default level before, so the ZIP of a project with a lower level grows.
- The bake log no longer shows the value of an unknown setting, and the error about an unclosed `$` reference no longer quotes the value.
- The error about an unknown scope in `Agent.Tokens` names only the label of the entry. It quoted the word before, and a misplaced secret could stand there.
- A script may dismount, replace or destroy a mounted critter, or release the animation event callback, while the pose of the model is being calculated. The client used freed memory.

### Migration

For `2027.1.1-dev` to `2027.1.2-dev` on all platforms, search native extensions, scripts, configuration, prototypes, maps and model descriptions for the removed names above. Rebuild all roles even when the searches are empty.

1. **Settings.** Follow the [settings guide](../how-to/migration/engine-settings.md): save the baked profiles, replace the names, convert the values, bake and compare. Keep the old start arguments of a server for a rollback. Five changes are not visible in the table of names. A partial project config needs lines for `ServerNetwork.PingPeriodMs` and `Server.FrameTimePeriodUs`, for example `10000` and `1000`. `Common.SecretSettingTokens` lost the default `dbstorage`, because `DataBase.Storage` is always hidden. JSON storage keeps the indent 4 and Mongo storage the character `:`; a project that used another character rewrites its stored keys first. Agent hosts of embedded clients listen on `Agent.Port + N`. Native code uses `FrameBalancer(enabled, frame_rate_cap)` with `SetFrameRateCap`, `BakingContextOptions::DryRun` and `GameTimer(ptr<CommonSettings>)`.

2. **Saved values and project metadata.** The Engine has no migration rules for these names, because a rule would forbid a project to declare them and would drop the stored values. Declare the properties you keep, with the same name, type and flags:

```angelscript
///@ Property Critter Common int32 LookDistance Mutable OwnerSync Persistent
///@ Property Critter Common int16 NameOffset Mutable PublicSync Persistent
///@ Property Player Server ident LastControlledCritterId Mutable Persistent
///@ MigrationRule Property Item Rename SceneryScript StaticScript
///@ Property Item Server hstring StaticScript Mutable Persistent ScriptFuncType = callback(bool, Critter, StaticItem, Item, any)
///@ Property Item Server hstring TriggerScript Mutable Persistent ScriptFuncType = callback(void, Critter, StaticItem, bool, mdir)
```

   For a name you drop, declare the matching rule instead, for example `///@ MigrationRule Property Critter Remove LookDistance`. Nothing else retires `EffectType.RainSprite`, `EffectType.Fog`, `EffectType.FlushFog`, `Map.GlobalDayColor` and `Game.HistoryRecordsId`: use `///@ MigrationRule Enum EffectType RainSprite None` and `///@ MigrationRule Property Map Remove GlobalDayColor` with the respective names. The numbers of `CritterProperty`, `ItemProperty`, `MapProperty`, `GameProperty` and `PlayerProperty` after a removed value, and all project properties, move down. Use the generated names. Convert raw numeric copies through the old name table before loading them with the new metadata.

3. **Sight.** Call `cr.RefreshVisibility()` in a setter of your range property: the Engine no longer recomputes sight for any critter property. Replace the queries with a loop over `map.GetCritters(findType)`. A hex is seen when `Game.GetDistance(cr.Hex, hex) <= range + radius`. A path is seen when the distance from the critter to the segment is less than the range, so touching does not count. A native extension that claims visibility hooks in `ServerInitHook` should return early while the Engine unit tests run.

4. **Fog.** A project without fog deletes `View.DisableFog`. A project with fog draws it from a native extension. Subscribe to `OnRenderMap_AfterFlatSprites` for a zone under standing sprites and to `OnRenderMap_AfterSprites` with `Low` priority for fog above them. Rasterize with `SpriteManager::DrawPoints` into your own render target of the map target's size and composite it over `MapView::GetMapCompositeRect`. Copy the two core effects if you use them and list them as required resources. The former radius without an explicit value was `LookDistance + 1`. Replace `OnRenderMap_AfterSpritesAndFog` with `OnRenderMap_AfterSprites` and `Lowest` priority.

5. **Functions of static items.** Subscribe to `Game.OnStaticItemWalk`, call the function named by the item by its name (`ScriptFunc.Invoke` in C#, `Invoke` in AngelScript), then check that the critter kept its place and the item is still on the map before doing more. Replace `Game.CallStaticItemFunction` with your own call. In C# declare your own marker attributes with `[EntryPointMarker]` and register them from `[ScriptFuncRegistrar]`. In AngelScript add `ItemTrigger` and `ItemStatic` to `AngelScript.ExtraDirectCallBlockingAttributes`. Rewrite the short values of `ScriptFuncType`: `ItemInit` is `callback(void, Item, bool)`, and `CritterInit`, `MapInit` and `LocationInit` follow the same pattern. The flag belongs to a property that holds one name, not to an array or a dictionary. The [map transition example](../how-to/mechanics/map-transition.md) shows the event.

6. **Models.** In every description with `RotationBone <bone>` write `RotationBone <bone> <old body factor>` and `RotationBone <head bone> <old head factor>`. The defaults were 0.6 and 0.4. Compare the old `Render.LegBones` with the bones that no rotation bone carries: one that was missing from the list now follows the movement clip and gives its clip events. Replace `SteerBone` with `DrivenBone`, arguments unchanged, and subscribe to `Game.OnCritterAnimationDrivenBone` on the client and in Mapper. This handler repeats the former steering:

```csharp
[Event]
internal static void OnDrivenBone([RequiresCover] Critter cr, hstring boneName, timespan elapsed, float bodyTurn, ref float angle)
{
    bool attack = MathF.Abs(bodyTurn) > MathF.Abs(angle) || bodyTurn * angle < 0.0f;
    angle += (bodyTurn - angle) * (1.0f - MathF.Exp(-elapsed.nanoseconds / 1e9f / (attack ? 0.06f : 0.35f)));
}
```

   Without a handler the bone keeps its clip pose. If other code needs the angle, let the handler store it.

7. **Players and names.** Store the time without a player in a `Server nanotime` property from a deferred setter of `CritterProperty.IsPlayerOffline`, and the last critter from a deferred setter of `PlayerProperty.ControlledCritterId` when the id is not zero. Attaching writes `IsPlayerOffline = false` and then the id, detaching writes zero and then `IsPlayerOffline = true`. `GetTextPos` is `GetTopScreenPos` plus the offsets of the project.

8. **Unused parts.** A journal of property changes is a property setter that writes records: stop the old build cleanly, add `History:Int` to `DataBase.CustomCollections` and declare `Game.HistoryRecordsId` to continue the numbers. Fullscreen video is a `VideoPlayback` drawn over the whole screen, with the queue and the music in the project. Replace sprite patterns with `MapSpriteHolder` sprites refreshed on `Game.OnRenderMap_Rebuild`, `Game.GetAllNpc()` with `Game.GetCritters(CritterFindType.NonPlayers)` filtered by prototype, and `cr.RefreshView()` on the server with `cr.RefreshVisibility()`. Delete unknown property flags that the bake reports.

9. **Correction to step 6 of `2026.1.305-dev`.** Declare the kept key as `///@ Property Item Common any ContainerStack Mutable NoSync Persistent`. The printed line has no sync mode, so the bake stops with `Mutable common property has no explicit sync mode`.

## 2027.1.1-dev - 2027-01-01

### Fixed

- After a transfer within one map the player's client no longer keeps the critters and items that the new place does not show. The server forgot what the player had seen but did not tell the client to remove it, so they stood where they had last been seen until the player saw them again or left the map.
- A critter that nobody sees and that is far behind its route no longer keeps the map until it has made up every step. It makes one step at a time and lets the work that has become due go first, so players and the critters they see wait less on a busy map.

### Migration

- **Scope.** The change follows `2027.1.0-dev` and concerns only the server. The script API, resources, saved data and the network protocol stay the same.
- **Steps.** Rebuild the server. A client script may now get `OnCritterOut` and `OnItemMapOut` right after such a transfer.
- **Rollback.** Return to the previous server build.
- **Acceptance.** `WatcherSeesTheWalkInAnyOrderOfMessages` passes: after the transfer the client has neither the critter nor the item out of sight and keeps those still in sight. `OverdueRouteNobodySeesTakesTurnsWithOtherWork` passes: an overdue route without an observer takes turns with other work and still reaches its end.

## 2027.1.0-dev - 2027-01-01

### Removed

- Compatibility that was dated to the end of 2026 is gone, as its markers require:
  - `PreChannelClient`: the server no longer answers a client from before the secure channel with an "updater outdated" message. Its plaintext stream is rejected without an answer, like any other malformed input.
  - `FofrmLegacyDescriptor`, `FofrmLegacyMotionKeys` and `FofrmWholeCollectionSource`: old FOFRM names still fail the bake, now with the general message about unsupported sections and keys instead of a hint about the replacement.
  - `RetiredBakingDirectorySettings`: `Baking.ResourcesDir`, `Baking.CacheResources`, `Baking.PlatformBinaries`, `Baking.ClientResources` and `Baking.ServerResources` are no longer refused. They become ordinary custom settings without an effect.
  - `RetiredDatabaseOptions`: `FO_DISABLE_MONGO` and `FO_DISABLE_SQLITE` have no message of their own. `SetOption` and `SetOptionValues` refuse them as undeclared options, and a cache entry or environment variable with such a name is ignored.
- The `test_model_description_schema4` marker. The test of the baked model description now writes an unknown schema number, so it needs no date.

### Migration

- **Scope.** The change follows `2026.1.314-dev`. It concerns projects that still carry the old names above and players with a client from before the secure channel.
- **Steps.** Replace the directory settings with `Common.ResourcesPath`, `Common.CachePath` and `Common.PlatformBinariesPath`, and select databases with `FO_DATABASE_MONGO` and `FO_DATABASE_SQLITE`. Write FOFRM files with the current names. Give players with a very old client the full client package.
- **Rollback.** Restore the removed refusals with a new reviewed date.
- **Acceptance.** `BuildTools/temporary_compat.py` reports no error, and the tests tagged for FOFRM, settings and the secure channel pass.

## 2026.1.314-dev - 2026-12-31

### Changed

- The slow-link updater tests no longer fail on a slow disk. They count server timeouts up to the client frame that finishes the pack. That frame checks the pack and moves it into place without answering pings, and on a busy Windows machine it took longer than the short timeout of the test.
- The movement tests hold on a busy machine. They wait for the walk in the game time of the player, not only in real time, and compare the drawn places with each other instead of requiring the server to keep the same pace.

### Migration

- **Scope.** The change follows `2026.1.313-dev` and concerns only the Engine's own unit tests.
- **Steps.** None.
- **Rollback.** Count timeouts up to the `promoted downloaded file` log line again.
- **Acceptance.** `ClientUpdaterKeepsASlowUdpDownloadAliveAcrossPingIntervals`, `ServerKeepsAnUpdaterConnectionThatStillTakesASlowResponse` and the tests tagged `[movement]` pass.

## 2026.1.313-dev - 2026-12-31

### Changed

- The `validate` jobs that run the unit tests stop after 150 minutes. A test that never ended held the workflow until the six-hour limit of GitHub, and every push in that time cancelled the run that waited behind it, so several versions stayed unchecked.

### Fixed

- The example configs that name every setting name `ManagedScript.DataSectionStringLength` too. The setting came with `2026.1.312-dev` without them and without the new count of translated descriptions, and three BuildTools tests failed.

### Migration

- **Scope.** The change follows `2026.1.312-dev` and concerns only the Engine's own GitHub workflow and examples.
- **Steps.** None. A project that copied the workflow can set `timeout-minutes` on its test jobs above their longest normal time.
- **Rollback.** Remove `timeout-minutes` from the test jobs in `validate.yml`.
- **Acceptance.** The test jobs finish within the limit, which leaves half as much again over the longest normal run.

## 2026.1.312-dev - 2026-12-31

### Added

- `ManagedScript.DataSectionStringLength`, `0` by default, moves string literals longer than the given number of characters out of the user string heap of the script assemblies. The heap is limited to 16 MB, and a script assembly beyond it failed to compile with `CS8103`. See [string literals and the heap limit](../how-to/scripting/managed-csharp.md#string-literals-and-the-heap-limit).

### Changed

- The CoreScripts scans of a script assembly at startup and at shutdown leave out the types in which the compiler stores literals and array data. Startup no longer runs their static constructors.

### Migration

- **Scope.** The change follows `2026.1.311-dev`. It adds one bake setting and changes no existing one. The script API, resources, saved data and the network protocol stay the same.
- **Steps.** None. With the default `0` the generated project is the same as before. A project whose script build stops on `CS8103` sets the length in the sub-config that compiles its tests, for example `ManagedScript.DataSectionStringLength = 100`, and bakes again.
- **Rollback.** Remove the setting and bake. The scripts compile only if their literals fit the heap again.
- **Acceptance.** The script assemblies compile, the server starts, and the shutdown report counts no literal storage among the statics out of reach.

## 2026.1.311-dev - 2026-12-31

### Fixed

- A critter that was on its way when a server snapshot was taken goes on from the hex it had reached. The rebuilt plan counted no steps as made, so the first movement update after the restore found the critter off its route and stopped it. The regression came with `2026.1.308-dev`.
- The engine unit tests pass in the validation project again. The tests of player movement claim the critter visibility hook, which `TestServerExtension.cpp` had already claimed, so their server did not start and kept its port from every later one. Under unit tests the extension now claims no hook, and the map operation tests bring the visibility rule they need.
- A build with native scripting compiles without a unity build again. `NativeScriptValues.h` keeps owning references to entities, so it now includes `Entity.h` instead of declaring the class. The error came with `2026.1.310-dev`.

### Migration

- **Scope.** The change follows `2026.1.310-dev` and concerns the server and the engine unit tests.
- **Steps.**
  1. Rebuild the server. Resources, the script API, the snapshot format, saved data and the network protocol do not change.
  2. If a project runs the engine unit tests with its own `ServerInitHook`, let the hook return early while `IsTestingInProgress` is set, or leave the critter visibility hook unclaimed there.
- **Rollback.** Restore the previous server. Snapshots stay readable both ways.
- **Acceptance.** `MovingContextGoesOnFromTheHexOfARebuiltPlan`, `ServerEngineSnapshotRestoresTimerAndLeasedMovementExecution` and `AngelScriptMapReentrantEvents` pass, and so does the whole unit-test run.

## 2026.1.310-dev - 2026-12-31

### Added

- The server event `Game.OnMapGenerate(map, staticItems, dynamicItems)` runs before a new or regenerated map receives its critters and items. A handler edits two lists of placement templates, so one map asset can produce differently furnished instances and the server creates only what was chosen. Placements of other maps can join the lists. See [item selection during generation](../explanation/maps-and-movement.md#item-selection-during-generation).
- `Game.GetDynamicItemBilletsForProtoMap(proto)` returns the dynamic placements of a map prototype, including inventories and container contents.

### Changed

- `Map.RemovedStaticItemIds` also records the static items that a generation left out. They stay away after regeneration and restoration.
- `Map.Regenerate()` clears the map after the new selection is accepted, not before, and throws when a handler calls it from inside a running generation of the same map. `Location.Regenerate()` skips a map that a script destroyed on the way.
- `Game.UnloadStaticMap(mapPid)` also returns `false` while any map is being created or is choosing its items.
- Entity lists in Managed event arguments cross as one block of pointers. A handler of a list with 2,000 items needs four crossings where it needed more than 2,000.

### Fixed

- A script can no longer change a `StaticItem`. Every map of the prototype shares it, so one property write changed them all. Property writes, `SetupScript` and `AddItem` now throw `Static item is shared between maps and cannot be changed`, and `MakePersistent` refuses such an item too.
- The edits of one event handler to mutable collection arguments apply together or not at all in Managed and native C++, and in AngelScript when the engine or another backend fires the event. A Managed handler that threw used to leave the edits it had made so far, and a null in place of one collection did not stop the others.
- A restored map hides its removed static items before `OnLocationInit` runs. They used to stay visible until the map's own initialization, and removing one of them again saved its ID twice.
- `Map.Regenerate()` no longer ends the server process when a finish handler of a critter or an item standing on the map destroys the map or keeps filling it. The call throws instead. If a handler moves the critters and items still to be cleared to another map, they survive; they used to be destroyed there.
- `Game.DestroyMap` and `Game.DestroyLocation` can be called from `OnItemFinish` of an item that lies on the map. This used to end the server process.
- `Map.RemoveStaticItem(staticItem)` rejects an item of another map even when both maps use the same ID. It used to remove this map's own item.
- `Game.UnloadStaticMap` can no longer free map content that `Game.GetStaticItemsForProtoMap` or `Game.GetProtoCrittersForProtoMap` is reading on another thread.

### Migration

- **Introducing version and scope.** `2026.1.310-dev`, following `2026.1.309-dev`. It affects map generation on the server, event arguments in all script backends, the generated script API and the compatibility hash.
- **Detection.** Search server scripts for property writes and `SetupScript`, `AddItem` or `MakePersistent` calls on a `StaticItem`: results of `Game.GetStaticItemsForProtoMap` and the `Map.GetStaticItem*` methods, and the first argument of static item callbacks. Search exit, finish and init handlers for `Map.Regenerate()` calls that can run while the same map is being regenerated. Both cases compile and fail at run time.
- **Steps.** Change live items instead of templates. To vary one placement per map, leave it out in `OnMapGenerate` and create an ordinary item in `OnMapInit`. Start a nested regeneration from a time event. Then rebuild the server, client, Mapper and baker from one revision and rebake all resources.
- **Data, network and rollback.** Saved maps need no conversion: the removal list keeps its format. Items left out during generation stay absent after a rollback, because the older server reads the same list. The compatibility marker advances from `0 0 105` to `0 0 106` and the generated compatibility hash changes, so deploy all roles together.
- **Acceptance.** `MapGenerateFiltersBilletsAndAddsStaticItemsBeforeSpawning`, `MapGenerateRejectsSelectionBeforeChangingTheMap`, `MapRegenerationNeedsLocationCoverOnlyForHandlers`, `MapRegenerationToleratesFinishHandlers`, `MapRemovesOnlyItsOwnStaticItems` and `ManagedEventListsCrossAsBlocksAndApplyTogether` pass.

## 2026.1.309-dev - 2026-12-31

### Fixed

- `Test_ServerMoveReconciliation.cpp` passes the formatting check of `validate`. Its wrapped lambda and one-line test sections did not match what `format-source` writes.
- The movement tests compile, in a unity build too. `Test_ClientServerMovement.cpp` names the test namespace for `MakeClientEngine` and `WaitForServerStart` and captures its constant hexes in the lambdas that use them, and `Test_ServerMoveReconciliation.cpp` no longer declares an unused `server`.

### Migration

- **Scope.** The change follows `2026.1.308-dev` and touches only two test sources of the movement.
- **Steps.** None. Shipped binaries, resources, the script API, saved data and the network protocol do not change.
- **Rollback.** Restore the previous file.
- **Acceptance.** `python3 BuildTools/buildtools.py format-source` leaves the tree unchanged, and the engine unit tests build and pass, also with `FO_UNITY_BUILD=ON`.

## 2026.1.308-dev - 2026-12-31

### Added

- `Critter.ReleaseDirectMove()` on the client lets go of a direction held with `MoveToDir()`. The movement made for that direction ends, and one the server has ordered since plays on. `StopMove()` ends either. See [held-direction movement](../explanation/runtime/client.md#held-direction-movement).
- `Game.SimulateLinkDelay(delayMs, jitterMs)` on the client changes the emulated delay of a live connection. `Network.ArtificalLags` and `Network.ArtificalLagsJitter` give the delay a client starts with. See [network latency emulation](../troubleshooting/debugging.md#network-latency-emulation).

### Changed

- When the server has a backlog and no player input is ready, a movement that a player sees or watches in a map view can go ahead of older work, from the moment it comes into sight until nobody sees it any more. After each such advance the next worker takes the oldest ready job. This reduces the distance a critter can slide back when the server interrupts its route.
- With `Network.MoveSyncTrace` enabled, `move_start` reports whether a player could see the movement at the start. The `stop` event reports the progress processed by the server and the time on the movement clock.
- A connection goes ahead of older work only when it has input. The periodic runs of idle connections wait their turn. Messages that a run leaves unread are input for the next one.
- The client numbers its movement orders, and each movement state names the newest order it takes into account. A state sent before the server read a newer order no longer replaces what the player does. The server answers every order that it does not carry out. See [numbered orders](../explanation/authority-and-networking/index.md#movement-orders-are-numbered-and-refusals-are-answered).
- The start of a plan, a stop and an arrival are checked by one rule against where the critter's own movement had it at that moment. The difference comes out of one allowance, `Server.MoveBridgeCatchUpMaxMs`. See [what a player may claim](../explanation/runtime/server.md#what-a-player-may-claim).
- The critter's hex changes where the critter is drawn, at the middle between two hexes of its route, wherever in its first hex the route starts. The steps used to share the way from the start evenly, so orders repeated on the way took the hex ahead of the picture, at up to twice the critter's speed. See [movement contexts](../explanation/maps-and-movement.md#movement-contexts).
- The server disconnects a client whose plan is longer than `Geometry.MaxPathFindLength`, is not straight between its control steps or has control steps but no steps. A winding plan was walked in the time of the straight line between its ends.

### Fixed

- A stop, an arrival or a late order walks the critter hex by hex, so triggers, blocked hexes and movement events on its way are not skipped. A stop could take the critter along the whole rest of its route at once.
- After a stall of a player's link the server walks each replaced route only up to the moment the player left it. Every one of them was walked up to the present.
- Observers catch up with a run that was held through a stall, and a late renewal no longer takes the server ahead of the player.
- A changed speed keeps the steps that the critter still owes.
- An order given before the player saw a teleport no longer leads the critter back. What the game does to the critter while an order is being carried out, such as a stop or a teleport, voids the order, and the player is told.
- A message counts as late only as far as its connection has been silent (`LinkSilenceTracker`). One silence accounts for four orders at most that take back steps already made, and an order never reaches back behind a change of speed or behind what the game last did to a standing critter. A modified client that repeated an old time stamp could decide the last seconds of its way anew with every order.
- A way longer than four hexes that the server has to put in front of a plan is told to the player, and a direction held that far from the critter is refused. An order that fails after it has led the critter part of the way tells the other players where the critter stands.
- A direction held into the edge of the map leads along it as along a wall, with a control step at every turn, and stops there without `Slide`. The trace turned aside without a control step, so the critter was drawn on a straight line that its hexes did not follow.
- A critter that a trigger or a handler stops on a step stays at the edge it came over. It kept the offset of the hex it had left and was drawn up to a hex away.
- A run into a wall that begins off the middle of a hex ends on the server too. The server waited just before the end until the key was released.
- A held direction follows a turn at once while a route from the server plays. The turn waited for the end of that route.
- When the server corrects a held direction, the player goes on from the place it names. A corrected way ends with the direction, and a released direction no longer leaves the player's copy walking alone.
- The route that the server returns for the player's own vehicle is played like the player's own.
- A route that passes its start hex again no longer jumps there.
- A critter with a multihex footprint is not re-homed to a hex that its whole body could not step into.
- A route that starts right after a transfer or an attachment takes its own place in the queue. The job of the former route used to stand in for it.
- The server takes the facing from an arrival report that comes after its own arrival or that it does not accept. A player's critter went on facing the way it did before the walk until its player's next order.
- A client whose window is hidden with `Render.HeadlessWindow` keeps the keys that `frontend.input` holds down. With a real renderer it lost them on the next frame, because the system never focuses a hidden window.

### Migration

- **Scope.** The change follows `2026.1.307-dev` and concerns the server and the client on every platform.
- **Steps.**
  1. Rebuild the server, all clients and the resources, and deploy them together. `CritterMove`, `CritterPos`, `CritterMoveSpeed`, `CritterMoveLease`, `SendCritterMove`, `SendStopCritterMove` and, for a moving critter, `AddCritter` have new layouts. The compatibility marker is `0 0 105`, so an older client is turned away as outdated.
  2. Check a project that sets `Server.MoveBridgeCatchUpMaxMs` to 0. A stop or an arrival away from the server's position is then corrected or passed over instead of being accepted.
  3. Check server scripts that stop a player's critter or call `Player.RefreshCritterMoving()`. A newer order of the player stays in force. To keep the critter from moving, refuse the orders in `Game.OnPlayerMoveCritter`.
  4. Update tools that read the `MOVESYNC` trace. There are new fields, the outcome `over_allowance` and the event `outdated_recv`. See [the trace](../explanation/authority-and-networking/index.md#movement-synchronization-trace). In the report of `BuildTools/move_sync_analysis.py`, `server.speedChangeDiscardedMs` is now `server.speedChangeOwedMs`; the [new keys](../how-to/project/content-and-diagnostics-tools.md#run-the-analyzer) tell refusals and granted claims.
  5. In native code, replace the `MovingContext` constructor that takes a whole time with the shorter one and a call to `SetWholeTime()`. Replace `UpdateCurrentTimeToNextHex()` with `EnterNextHex()`, which returns the next hex to enter.
- **Rollback.** Return the server, the clients and the resources to the previous revision together. Stored data does not change.
- **Acceptance.** The engine unit tests pass, among them `ServerWalksWhatThePlayerCouldHaveWalked`, `ServerAnswersOrdersItDoesNotCarryOut`, `NewerOrderOutlivesWhatTheServerDidBeforeIt`, `WatcherCatchesUpAfterAStall` and `HonestPlayerIsNeverCorrected`.

## 2026.1.307-dev - 2026-12-30

### Added

- `bitmap_font_to_ttf.py --strike` adds a bitmap font drawn for another size to the same face, and `--outlines` takes the outlines from another face instead of tracing the pixels. See [Converting bitmap fonts](../how-to/content/font-format.md#converting-bitmap-fonts).

### Changed

- `Fonts/FOnline-Regular.ttf`, the default font, is drawn by hand at 9, 10, 11, 12, 13 and 14 pixels instead of 10 alone, and its outlines are redrawn for every other size. At 10 pixels the letters of the original drawing are unchanged, while accented Latin, Greek and the remaining Cyrillic letters, which were a scaled-down substitute, are drawn in its style. Line metrics are the same at every size.

### Migration

- **Scope.** The change follows `2026.1.306-dev` and touches the default font and its converter.
- **Steps.** Rebake the Embedded pack. Letter widths differ at 9 and 11-14 pixels, and in the redrawn letters at 10: check the texts that were fitted to those sizes. The compressed font is larger, so a project that sets `FO_EMBEDDED_DATA_CAPACITY` checks that the Embedded pack still fits. Existing converter commands work unchanged.
- **Rollback.** Restore the previous `FOnline-Regular.ttf` and rebake.
- **Acceptance.** `python3 -m pytest BuildTools/tests/test_bitmap_font_to_ttf.py` passes, and interface text at every used size is sharp and fits its controls.

## 2026.1.306-dev - 2026-12-30

### Fixed

- The [container example](../how-to/mechanics/container-transfer.md) shows `TryPut` and `TryTake` as two excerpts. They were printed as one block after another function had appeared between them in the source, so the recipe check failed.

### Migration

- **Scope.** The change follows `2026.1.305-dev` and touches only the documentation.
- **Steps.** None. Shipped binaries, resources, the script API, saved data and the network protocol do not change.
- **Rollback.** Restore the previous page.
- **Acceptance.** `python3 -m pytest BuildTools/tests/test_mechanics_recipes.py` passes.

## 2026.1.305-dev - 2026-12-30

### Added

- `Item.RefreshVisibility()` works for an inventory item as well. It asks the visibility rule about every item of the critter again and replaces the inventory that observers see. See [inventory delivery](../explanation/authority-and-networking/index.md#change-routing).
- Server events `Game.OnItemInvIn(cr, item)` and `Game.OnItemInvOut(cr, item)` report every item that enters or leaves the inventory of a live critter.
- A project decides which inventory items observers see. A native script library claims the rule with `SetInventoryItemVisibilityHook` and a native extension with `ServerHooks::SetInventoryItemVisibility`. See [visibility rules](../explanation/runtime/server.md#bounded-map-views).
- The client has `Critter.GetItems(protoId)` too. Before, only the server had it.

### Changed

- Projects own equipment rules, moves within one inventory and their notifications. The Engine tracks the holder of an item and signals when it changes. An equipment slot is an ordinary project property. The [equipment example](../how-to/mechanics/equip-slot.md) shows an exchange of two items.
- Projects own the grouping of items inside a container. The Engine records which container holds an item, `Item.GetItems()` returns all of its contents, and `Item.ContainerStack` is gone. The [container example](../how-to/mechanics/container-transfer.md) groups contents by a project property.

### Fixed

- Mapper treats an item that a map file puts into an inventory or a container like any other held item. Deleting such an item through `Game.DeleteEntity`, `Game.DeleteEntities` or the `mapper.delete` agent tool, or changing its `Dir` or `PicMap`, failed with `Lookup failed in vec`.
- Mapper redraws a critter when the items that it holds change and after a map is loaded. If this redraw fails, Mapper reports the error, keeps the edit and opens the map.

### Migration

For `2026.1.304-dev` to `2026.1.305-dev` on all platforms, search native extensions, AngelScript, Managed C#, configuration, prototypes and maps for `CritterItemSlot`, `CritterSlot`, `CritSlot`, `ChangeItemSlot`, `MoveItemLocally`, `OnCritterItemMoved`, `CritterMoveItem`, `GetItem(`, `Send_MoveItem`, `ContainerStack`, `GetAllInnerItems` and `AddMapperInnerItem`. Check each `GetItem` receiver and argument type. Rebuild all roles even when the searches are empty.

1. **Saved values and project metadata.** Engine no longer declares `CritterItemSlot : uint8`, `Item.CritterSlot`, `ItemProperty.CritterSlot` or the two legacy stored-name rules. For existing equipment, move the following lines to the project once. Keep all other values and numbers, including a project's `Main = 1`. The shared metadata works for every script backend.

```angelscript
///@ Enum CritterItemSlot Inventory = 0
///@ Enum CritterItemSlot Outside = 255
///@ MigrationRule Property Item Rename CritSlot CritterSlot
///@ MigrationRule Property Item Rename Slot CritterSlot
///@ Property Item Common CritterItemSlot CritterSlot Mutable PublicSync Persistent
```

   `PublicSync` shows the slot to every client that receives the item. Use `OwnerSync` if observers do not need it. The Engine no longer resets the slot. An item keeps the value when it leaves an inventory, and `Game.CloneItem`, a map or a prototype can give one to a new item. Clear it in `Game.OnItemInvOut`, and in `Game.OnItemInit` when `firstTime` is true. Restore retains stored values. The `Next slot` button is gone from Mapper. The inspector edits the value instead, and it shows only the properties that the project's `Game.OnInspectorProperties` handler returns. Return `ItemProperty.CritterSlot` there for an item whose `Ownership` is `CritterInventory`. Keep `CritterSlot = Main` in maps only if that value exists. For starting equipment apply a separate project rule in `Game.OnItemInvIn`. Script references without declarations fail to compile and an unknown property or enum in text fails to bake. A missing property can be skipped during database restore, so verify the declarations before opening the database.

   Removing `Item.CritterSlot` and `Item.ContainerStack` shifts the built-in `ItemProperty` indices: `ContainerId` moves down by one, the 38 properties after `ContainerStack` and all project properties by two. Use the generated names. Convert any raw numeric copies through the old name table before loading them with the new metadata.

2. **Policy and visibility.** Remove `Critter.CritterSlotEnabled` (default `true true`), `Critter.CritterSlotMultiItem` (`true false`) and `Critter.CritterSlotSendData` (`false true`) from all profiles. Implement the enabled and shared positions in the project. Reject disabled positions before a move and migrate any saved occupants before retiring a position. By default the owner receives every non-hidden item and observers receive none. To retain public equipment, claim the inventory visibility rule. A native script library calls `ctx.SetInventoryItemVisibilityHook(fn)` and a native extension calls `server->Hooks.SetInventoryItemVisibility(owner, fn)` in `ServerInitHook`. The function receives the item and should reproduce the enabled and public flags for its current position. After changing a value that the function reads, the slot included, call `item.RefreshVisibility()`. `HasAllVisibilityHooks()` now requires this rule too. A project that checks it without public equipment claims the rule with a function that returns false. `Item.IsPublic()` uses the same decision. Every recipient sees all `PublicSync` properties of that item. Check for obsolete settings explicitly, including generated configurations. The bake reports a leftover one only as `Unknown setting <name> = <value>` in its log.

3. **Server.** Replace `cr.ChangeItemSlot(itemId, slot)` with a project operation. Validate ownership and both destinations, write the displaced item first and the moving item second, call `item.RefreshVisibility()` once if observers see equipment, then fire project events. The owner receives the writes in this order. Fire the project event of the displaced item first as well if handlers rely on the previous swap order. Replace server `Game.OnCritterItemMoved(cr, item, fromSlot)` membership cases with `Game.OnItemInvIn(cr, item)` and `Game.OnItemInvOut(cr, item)`. On exit `CritterId` is zero, `Ownership` is `Nowhere` and the item still has its project values. If the previous owner is already `Destroying`, the Engine skips `OnItemInvOut`, so clear the slot in `OnCritterFinish` too if that handler transfers items to a live critter. A saved inventory loads directly, without these events.

4. **Client and Mapper.** Remove `cr.MoveItemLocally(itemId, swapItemId, toSlot)` and client `Game.OnCritterItemMoved(cr, item, fromSlot, toSlot, localCall)`. Use the existing client `OnItemInvIn(item)` and `OnItemInvOut(item)` for membership. Request moves through a project remote call. Render the delivered values and use a project notification for actions that require the complete result. The values of an exchange arrive one by one, so the setter of the first item runs before the second item changes. The Engine no longer predicts a drop or swap. Native `AddMapperInvItem(id, proto, props)` reads project properties. `AddReceivedInvItem(id, proto, props_data)` no longer takes a slot.

5. **Selection.** On server, client and Mapper, replace `cr.GetItem(protoId)` and `cr.GetItem(proto)` with `cr.GetItems(protoId)` and `cr.GetItems(proto.ProtoId)`. To preserve the previous selection, validate a supplied id with `Game.GetProtoItem` first, return the first match in `Inventory`, otherwise the last match or null. The plural lookup alone returns an empty list for an unknown id. `GetItem(ident)` and `GetItem(ItemProperty, int32)` keep their meaning. Native callers of `GetItemByPidInvPriority` and `GetInvItemBySlot` select from `GetInvItems()` by project data. Unmigrated calls fail overload resolution.

6. **Container contents.** Drop the last argument of `Game.MoveItem(item, toCont, stackId)`, `Game.MoveItems(items, toCont, stackId)` and `container.AddItem(pid, stackId)`, and replace `container.GetItems(stackId)` with `container.GetItems()`. If every call passed an empty key, nothing else changes. If a project groups items by the key, declare a project property, write it before the move and filter `container.GetItems()` by it. To keep the stored values, declare the property under the same name:

```angelscript
///@ Property Item Common any ContainerStack Mutable Persistent
```

   Otherwise declare `///@ MigrationRule Property Item Remove ContainerStack`. The Engine no longer clears the key when an item leaves its container, so a project that keeps the property clears it itself. A second `Game.MoveItem` into the same container is now always a no-op, including a move that only changed the key: write the project property instead. Native callers use `AddItemToContainer(item)`, `ItemManager::MoveItem(item, to_cont)`, `AddMapperInnerItem(id, proto, props)` and `GetInnerItems()`, which returns an empty list for an empty container and replaces `GetAllInnerItems()`. `ItemView::AddReceivedInnerItem` had no callers and is removed. Mapper copies the property with the other values of an item, and the unsynchronized placement exception of the map format no longer covers it, so a map that authors the project property needs a synchronized or server-only declaration.

7. **Delivery and rollback.** `NetMessage::CritterInventory` replaces `CritterMoveItem` at 93. The compatibility marker advances from `0 0 103` to `0 0 104` and `FO_NATIVE_SCRIPT_ABI_VERSION` from 12 to 13. Rebuild prebuilt native script libraries for every target. Replace native `Send_MoveItem` and `SendAndBroadcast_MoveItem` paths with the [inventory update](../explanation/authority-and-networking/#change-routing). Reconfigure, regenerate native bindings, rebuild the server, client, Mapper, tools and extensions, regenerate script metadata, compile every used backend, force a full rebake and repackage. Deploy or roll back one matched set. The updater version stays unchanged. Back up saves first. With the declarations above, the stored names and numbers stay valid without a bulk rewrite. On an isolated copy test a missing field, both old keys, current values, restart, a two-item exchange, a hidden item and the last public item leaving. Verify the owner and an observer separately. Retain the backup for rollback.

## 2026.1.304-dev - 2026-12-30

### Fixed

- Unit tests no longer fail only because the machine is busy. `Threading` gives a sleep more attempts, for up to 10 seconds, before it reports a missed limit. The slow-link updater tests count server timeouts up to the end of the download. After that the client checks the pack without answering pings, and a loaded machine could let a short test timeout expire.

### Migration

- **Scope.** The change follows `2026.1.303-dev` and touches only the Engine unit tests.
- **Steps.** None. Shipped binaries, resources, the script API, saved data and the network protocol do not change.
- **Rollback.** Restore the previous test sources.
- **Acceptance.** `Threading`, `ClientUpdaterKeepsASlowUdpDownloadAliveAcrossPingIntervals` and `ServerKeepsAnUpdaterConnectionThatStillTakesASlowResponse` pass, and the limits on sleep precision stay the same.

## 2026.1.303-dev - 2026-12-29

### Fixed

- Light now varies smoothly across the strips of a standing item. Both sides of each cut sample the same two footprint hexes, including where the visible outline turns. The item's `Corner` still selects the light beyond the outer edges.

### Migration

- **Scope.** This change follows `2026.1.302-dev` and affects native map rendering in the client and Mapper.
- **Steps.** Rebuild both targets and any native code using `MapSprite`. Its layout and the signature of `SetClipX` changed. Existing two-argument calls compile unchanged. No project edits or resource rebake are required.
- **Data, network and rollback.** Sprite geometry, saved data, the script API and the network protocol are unchanged. To roll back, restore the previous matching native binaries.
- **Acceptance.** Move a light past a wide item and refresh its sprites. The two vertices on each side of a cut retain matching colors. `MapViewGeometryItemDrawsStrips` and `MapSpriteClipDrawsOnlyItsColumns` cover the light bindings and vertex colors.

## 2026.1.302-dev - 2026-12-29

### Fixed

- A mounted rider with a weapon or another attachment is drawn whole again. The mount's sprite frame took the all-animation envelope of every rider attachment instead of the box for the clip that is playing. One clip that throws a weapon could ask for a frame past `Render.ModelSpriteMaxTextureWidth`, and the crop to that limit cut off the right and bottom part of the model.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.301-dev`. It affects the client sprite frame of models that carry a mounted model.
- **Steps.** Rebuild the client. Resources need no rebake.
- **Data, network and rollback.** Persisted data, the network protocol and compatibility markers do not change. `Game.GetDrawCritter3dBounds(...)` now returns a smaller `drawRect` for a mount whose rider has attachments; `viewRect` is unchanged.
- **Acceptance.** `MountedRiderReservesItsAttachmentsForThePlayingClipOnly` checks that a rider on a seat at the root of an equal model needs the same frame as that model on its own.

## 2026.1.301-dev - 2026-12-28

### Fixed

- Linux builds compile again: `posix::start_another_instance` reads its command line with the Engine `getline`, which accepts the Engine string type.
- The legacy `Docs/FrontendAndRendering.md` route links to the "Light of wide scenery" section, and a client comment fits the two-line limit. The documentation regressions and the native comment check pass again.
- The two-client test pump waits at least 20 seconds. It used to stop after 2000 passes, about four seconds on a fast machine, before the walk of `ObserverKeepsTheDrawnPlaceWhenAPlanStartedAheadArrives` could end.
- The exception-safety baseline classifies the six client relaunch and updater text functions added in `2026.1.300-dev`.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.300-dev`. It affects the Linux platform layer, documentation, one source comment, a unit-test helper and an audit baseline.
- **Steps.** Rebuild the client and the server on Linux.
- **Data, network and rollback.** Behavior, persisted data, the network protocol and compatibility markers do not change.
- **Acceptance.** `test_canonical_russian_and_legacy_routes_are_owned` and `check_native_source_layout.py --comments` pass. The Linux targets build, and the integration unit tests that use `PumpClientsUntil` pass.

## 2026.1.300-dev - 2026-12-28

### Changed

- After a native or engine configuration update the client starts itself again instead of waiting for the player. The runtime publishes the update, starts the same executable with the same command line and exits; the new process waits for it to finish. Three restarts in a row at most, then the update screen asks the player to restart. Headless clients still only exit.
- `platform::start_another_instance` starts the current executable once more on Windows, Linux and macOS.
- Every updater message can be translated. The update screen and the final message boxes read the `Updater` collection of the `Embedded` pack in `Client.Language`, as the disk space messages already did. A line that the embedded font cannot draw stays in English on the update screen; the restart request then uses a system message box.

### Migration

- No project, save, wire or ABI migration is required, and installed hosts need no replacement. The restart lives in the runtime library, so the update that delivers it still asks the player to restart, and later ones apply by themselves. A launcher or test that watches the client process must expect it to exit with success and leave a new process behind; the `FO_CLIENT_RELAUNCH` environment variable is reserved for this handover.
- Without the new `Updater` keys the client shows the built-in English messages. To translate them, add the keys listed in the client updater guide to the project's `Updater` texts, put the address of the full client package there, and repackage the client. Rebuild the client host and runtime together.

## 2026.1.299-dev - 2026-12-28

- An item that has left the client map no longer takes clicks while it fades out. `MapView::GetItemAtScreen` and the picks built on it skip a finishing item, so the item under it is selected at once.
- Client `map.GetItemsOnHex(hex)` no longer returns finishing items: the server has already removed them from the hex. Critter lookups are unchanged.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.298-dev`. It affects client hit testing and the client `map.GetItemsOnHex` method.
- **Steps.** Rebuild the client. Check client scripts that looked for a fading item through `map.GetItemsOnHex`: keep the item reference from the removal event instead. Resources and settings do not change.
- **Data, network and rollback.** Persisted data, the network protocol and compatibility markers do not change.
- **Acceptance.** `FinishingItemLetsTheClickThrough` covers a finishing wall over a floor item, then the finishing floor item, for the item pick, the entity pick and the hex lookup.

## 2026.1.298-dev - 2026-12-28

### Changed

- A critter that another player or an NPC moves no longer jumps when its new movement plan arrives already under way. The server clock can tick between the start of a plan and its sending, and the client then placed the visible copy at the server's position at once. Now the copy starts from where it is drawn and catches up at `Client.MoveCatchUpRate`. Only a critter that has just come into sight is placed at the plan's progress, unless it stands at the plan's start.
- A copy that joined the plan further along no longer catches up the steps it has already walked.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.297-dev`. It affects how the client plays the movement of critters other than the player's own.
- **Steps.** Rebuild the client. Resources, settings and scripts do not change.
- **Data, network and rollback.** Persisted data, the network protocol and compatibility markers do not change.
- **Acceptance.** `ObserverKeepsTheDrawnPlaceWhenAPlanStartedAheadArrives` covers copies one hex ahead of the plan, behind it and beside it, for a plan 1 ms and 300 ms under way.

## 2026.1.297-dev - 2026-12-28

### Changed

- A corpse or loot lying on the foot of a large static picture, such as a rock, is no longer cut by it. Its ground bands sort in front of the item whose foot is under the body. A picture whose foot is no longer than one row, such as a wall, still hides what lies behind it.
- Static standing scenery wider than two hexes, without sprite geometry and not marked as a wall, takes light from every hex of its row. Wide pictures standing side by side no longer differ in brightness at their common edge.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.296-dev`. It affects client map rendering only.
- **Steps.** Rebuild the client. Native code that calls `MapSprite::SetGroundBand` passes the new `sort_shift` argument, equal to `row_shift` for a band that is not raised. Resources, settings and scripts do not change.
- **Data, network and rollback.** Persisted data, the network protocol and compatibility markers do not change.
- **Acceptance.** `MapViewGroundBandsLieOnTheFootOfAStandingPicture`, `MapViewWideSceneryIsLitAlongItsRow` and the `WidePicturesOfOneRowShareTheLightOfTheirCommonEdge` section of `MapSpriteClipDrawsOnlyItsColumns` cover the change.

## 2026.1.296-dev - 2026-12-28

### Fixed

- The network unit tests skip a port that another process holds on the loopback address. Windows starts a wildcard listener on such a port without an error, and the other process receives the connections of the test. The `NetworkServerWebSocketsRefusesHttpBodyBeforeReadingIt` test now also prints the response it received.

### Migration

- No project migration is required because only a test source changed.

## 2026.1.295-dev - 2026-12-28

### Changed

- Two test sources changed in `2026.1.293-dev` follow the repository formatter again, so the `Check formatting` job passes. Engine behavior is unchanged.
- The MongoDB C driver archive test passes `BUILD_TESTING=OFF`, as the engine build does. Since `2026.1.292-dev` the vendored driver keeps its upstream defaults, so a build without this option looked for the pruned driver tests.

### Migration

- No project migration is required because only test sources changed.

## 2026.1.294-dev - 2026-12-27

### Changed

- Both gamepad sticks use a radial dead zone. Equal deflections now have equal strength on axes and diagonals. Changing the active device exposes one disconnected frame so that clients can release held controls.

### Migration

- Rebuild the frontend. No project, save, wire or ABI migration is required. The snapshot keeps its fields, units and ranges. Projects that apply an additional dead zone should test diagonal input and release held actions on disconnection. Reverting the frontend restores per-axis filtering and immediate device replacement.

## 2026.1.293-dev - 2026-12-27

### Changed

- Client scripts can call `Critter.HoldDirectMove()` before map processing to hold local `MoveToDir` playback for one frame while awaiting a server decision. It sends no stop. If the plan continues, it gradually recovers the deferred time.
- When a client reports the same stop the server already applied, the server no longer echoes the position. A late echo could interrupt a new move. A difference in facing alone now gets a direction update.

### Migration

- No script or saved data migration is required. The optional method preserves the meaning of existing movement calls. Code generation includes the new export in `FO_COMPATIBILITY_VERSION`. Rebuild all roles, regenerate bindings and rebake resources together. Deploy or roll back the matching binaries and resources as a set. Message layouts and the manual `MigrationRule Version` marker are unchanged.

## 2026.1.292-dev - 2026-12-27

### Changed

- AngelScript, SPARK and WebSocket++ are vendored from engine-maintained public forks: [cvet/fonline-angelscript](https://github.com/cvet/fonline-angelscript), [cvet/fonline-spark](https://github.com/cvet/fonline-spark) and [cvet/fonline-websocketpp](https://github.com/cvet/fonline-websocketpp). The engine's AngelScript changes are too extensive for the original project to accept, the original SPARK is no longer developed, and the original WebSocket++ is largely dormant. `ThirdParty/README.md` pins the fork tags, and [ThirdParty Maintenance](../contributing/third-party/index.md) describes the fork workflow.
- Complete the Effekseer update to 1.80.8. The previous update recorded this version, but most vendored sources, including the simulation runtime, were still those of 1.80.6. The runtime now checks the bounds of every value it reads from a compiled effect, so a truncated or malformed `.efk` fails to load instead of reading past its data. The new external coordinate conversion of 1.80.8 stays off; the engine keeps the right-handed simulation it used before.
- WebSocket++ (fork tag `0.8.2-fo.3`) reuses the per-connection handler memory again: current Asio ignores the old allocation hooks, so handlers used Asio's default allocation. The `listen(host, service)` error is named `invalid_host_service` again, as in the original library.
- AngelScript (fork tag `2.39.0-wip-fo.2`) stops the CMake configuration when a target needs an assembler and none works. The original script misspelled `FATAL_ERROR` and continued with a message.
- The engine sets the zlib, SPIRV-Cross and MongoDB C driver build options itself instead of patching the defaults of the vendored CMake files. The built targets are the same.

### Fixed

- Two SPARK headers keep their copyright notice and formulas in UTF-8. The vendored copy had replaced the non-ASCII characters, turning "Frédéric" into "Frederic" and "O(n²)" into "O(n)".
- Effekseer's unaligned allocation fallback for Emscripten applies only before 1.38, the version it was written for. The condition also matched every 2.x and 3.x release. The pinned Emscripten 7.0.1 was not affected.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.291-dev`. It affects native code that uses the vendored libraries directly; scripts, content, settings and `.efkproj` sources are unchanged.
- **Steps.** Native code that names `websocketpp::transport::asio::error::invalid_host_context` must use `invalid_host_service`. A build that configured AngelScript without a working assembler must install one. Rebuild the client, the server and the baker.
- **Data, network and rollback.** The `.efk` format, network protocol, persisted data and compatibility markers do not change, so no rebake is required. Rolling back needs only the previous engine revision.
- **Acceptance.** The Effekseer runtime, particle baker and network server tests cover the updated libraries.

## 2026.1.291-dev - 2026-12-27

### Changed

- Server item tests check that clones retain live properties without inheriting their holder, rejected operations preserve nested contents, and an item moved between sections of the same container returns in its new section after reload.

### Migration

- No project changes are required. Only tests and their documentation changed. The runtime, stored data and network protocol are unchanged.

## 2026.1.290-dev - 2026-12-27

### Changed

- Raw `.fotxt` text entries name their collection and language in their key instead of the file name: the complete key of an entry is `Collection Language Key1 [Key2 [Key3]]`, and a section header `[Part1 Part2 ...]` prefixes its space-separated parts to the key of every entry after it up to the next header, so `[Items engl]` followed by `Knife Desc = "A plain knife."` is the entry `Items engl Knife Desc`. A file may hold any collections and languages, headers may repeat, and several files may contribute to one collection and language. The Engine no longer reads the file name, so a raw file may be named freely; `<TextPack>.<Language>.fotxt` is now only a project convention. `ParseFotxt` reads the sections and returns `FotxtEntry` records with the new fields `Collection` and `Language`; `Key1` to `Key4` are the parts after the language. An entry whose complete key lacks a collection, a language and `Key1` fails with `Text entry key must name a collection, a language and a key`, and more than four parts after the language fail with `Text entry key has more than four parts after its collection and language` (it was `Text entry key has more than four parts`). The diagnostic `Text file declares a section, text files have no sections` is removed.
- `TextPack::LoadFromFotxt(string_view source, string_view collection, string_view source_name)` is removed. `TextPack::LoadFromFotxtEntries(vector<FotxtEntry> entries, string_view source_name)` loses its `collection` parameter: it keys each entry by its own `Collection` and throws `Text pack entries belong to several languages` when the entries are not of one language. Parse with `ParseFotxt` and group the entries by language before loading them.
- `TextBaker` reads every raw `.fotxt` file of its resource pack, groups the entries by collection and language and merges the files of one collection and language in file order. A complete key that another file already declares for the same collection and language fails with `Text key is declared by several text files` (a key repeated within one file stays a variant), and a collection without entries in the first `Baking.BakeLanguages` language fails with `Text collection has no entries in the default language` (the old check, `Default language not found`, required a base-language file named for each collection). Entries of a language outside `Baking.BakeLanguages` are skipped with the warning `Unsupported language <language> in text file <file>`. The freshness check of each language output uses the files that add entries to that language or its fallback chain. The file name check `Text filename must contain pack name and language suffix` is removed.
- `ProtoTextBaker` reads every raw `.fotxt` file of its resource pack and takes the language and collection of each entry from its key: the entries of the `Baking.ProtoTextPacks` collections that the binder leaves in their pack join that pack in their language. The intersection diagnostic `Raw text entries of pack <Pack> language <language> repeat prototype text keys` becomes `Raw text entries of pack <Pack> language <language> repeat keys of another text source`, because it now also covers a key that two raw files of the pack declare.
- `RawTextSource` loses its `Pack` and `Language` fields and keeps `Path` and `Context`: the collection and language of an entry are `entry.Collection` and `entry.Language`. `RawTextBinder` and `TextBakingRules::BindRawText` keep the `(const FotxtEntry& entry, const RawTextSource& source)` signature.
- `BuildTools/fo_formats.py` follows the format: `parse_fotxt(text, path=...)` and `read_fotxt(path)` return a `TextFile` (`entries`, `issues`, `path`, `packs()` grouped by collection and language, and `values(collection, language, key1, ...)`), `TextEntry` adds `language`, `text_baker_entries(text_file, proto_text_delegated, rules, delegated_packs=..., languages=...)` selects the entries `TextBaker` loads, and the new `bake_text_packs(text_files, languages)` assembles and normalizes the packs with the new `TEXT_KEY_REPEATED` and `MISSING_DEFAULT_LANGUAGE` codes. `collect_prototype_texts` takes `raw_files` of `TextFile` values and reports `UNSUPPORTED_LANGUAGE` per file and language; a raw text binder module registers `binder(entry)`. `text_pack_name`, `parse_text_pack` and `read_text_pack` are removed. `project_text_packs` and `project_prototype_text_packs` list every `.fotxt` file whatever its name, and `project_text_baker_packs` returns one `TextFile` per file. The `text` command prints `collection` and `language` for each entry.
- `BuildTools/check_text_packs.py` reads every `.fotxt` file whatever its name, assembles the packs of a root by collection and language and reports the new rule `repeated-key` for a key that another file of the root declares; the rules `invalid-file-name` and `duplicate-pack-file` are removed, `unknown-language` is reported once per file and language, and an `orphan-pack` of the base language now says that baking fails. Report lines, JSON output and baselines write the complete key, `Collection Language Key1 [Key2 [Key3]]`, and `Collection Language` for a pack finding.
- `BuildTools/convert_fotxt_syntax.py` also gives a raw file without any section header the `[<TextPack> <Language>]` section of its `<TextPack>.<Language>.fotxt` name as its first line, and `--check` lists files without a section.
- Documentation: the text guide describes the [complete key and sections](../how-to/content/text-and-localization.md#raw-fotxt-syntax), [migrating from file-named packs](../how-to/content/text-and-localization.md#migrating-from-file-named-packs), the grouping of `TextBaker` and the new binder signature; the text-format reference, the format-reading guide, the text pack lint guide and the baking explanation follow.
- Contribution rules: `master` is updated by rebase only. Unpublished local commits move onto the fetched `origin/master` without a merge commit; published commits, including pushed merge commits, stay immutable.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.289-dev`. It affects the `Baker` role (`TextBaker`, `ProtoTextBaker`, `TextBakingRules`), the common `ParseFotxt` and `TextPack` reader used by every tool that loads raw `.fotxt`, native project extensions that register a raw text binder, and the BuildTools modules `fo_formats.py`, `check_text_packs.py` and `convert_fotxt_syntax.py`. The baked `.fotxt-bin` and `.fotxt-bin-server` formats and names, runtime keys and lookup, `$Text`, `Baking.ProtoTextPacks`, `Baking.ClientTextCollections`, the scripting backends, the network protocol and persisted data are unchanged.
- **Raw `.fotxt` files.** Old meaning: the name `<TextPack>.<Language>.fotxt` gave the collection and language of every entry, a name of another shape failed the bake and a section header was an error. New meaning: each entry's complete key names them, usually through a section. An unconverted file fails the bake at its first entry with `Text entry key must name a collection, a language and a key` (an entry with three or more key parts would read its first two parts as the collection and language; the converter must therefore run before any bake). Detection: `python Engine/BuildTools/convert_fotxt_syntax.py --check <dirs or files>` lists every file without a section and exits with 1. Transformation: run `python Engine/BuildTools/convert_fotxt_syntax.py <dirs or files>` over every directory with raw `.fotxt` files, including the prototype text packs; it inserts `[<TextPack> <Language>]`, taken from the name, as the first line, keeping a byte order mark before it and the file's line endings, and leaves a file that already has a section unchanged, so the command is idempotent. Before: `Texts/Game.engl.fotxt` holding `Welcome = "Hello"`; after: the same file holding `[Game engl]` and then `Welcome = "Hello"`. A file whose name is not `<TextPack>.<Language>.fotxt` is reported and left unchanged; write its section by hand. The key tuple, collection, language, entry and variant order and the baked texts are invariant for a converted file; only the source line numbers in diagnostics move down by one. Prove absence with `--check` exiting with 0 and with a bake whose text outputs are byte-identical to the previous bake.
- **Files that shared a collection and language.** Two files that the old name check let through for one pack and language, such as `Texts/Game.engl.fotxt` and `Extra/Game.engl.fotxt` in two input directories, used to bake only one of them, depending on file order. Now both contribute, and a complete key in both fails with `Text key is declared by several text files`; keep one of the two declarations. A collection that has entries only in non-default languages fails with `Text collection has no entries in the default language`; author its default-language entries.
- **Native text binders.** A binder that reads `source.Pack` or `source.Language` no longer compiles (`RawTextSource` has no member `Pack` or `Language`), and neither does code that initializes `RawTextSource {.Pack = ..., .Language = ...}`. Replace `source.Pack` by `entry.Collection` and `source.Language` by `entry.Language`, and drop the two initializers; `source.Path` and `source.Context` keep their meaning. A binder that bound every entry of a pack file to its type keeps its meaning by testing `entry.Collection`. Calls of `TextPack::LoadFromFotxt(source, collection, name)` no longer compile: call `ParseFotxt(source, name)` and pass the entries of one language to `LoadFromFotxtEntries(entries, name)`; calls of `LoadFromFotxtEntries(entries, collection, name)` drop the collection argument, which now comes from the keys. Search: `git grep -n "RawTextSource\|source\.Pack\|source\.Language\|LoadFromFotxt\b\|LoadFromFotxtEntries"`.
- **`fo_formats.py` and `check_text_packs.py`.** Project tools calling `parse_text_pack`, `read_text_pack` or `text_pack_name` fail with `AttributeError`; read files with `read_fotxt(path)` or `parse_fotxt(text, path=...)` and use `TextFile.packs()` or `TextFile.values(...)`, or each entry's `collection` and `language`. A text rules module's binder takes only `entry`. Code reading `collect_prototype_texts`, `text_baker_entries` or `project_text_baker_packs` results now receives `TextFile` values. Search: `git grep -n "parse_text_pack\|read_text_pack\|text_pack_name\|bind_raw_text\|set_raw_text_binder"`. A `check_text_packs.py` baseline keyed `Key1 [Key2 [Key3]]` reports every exemption as `stale-exemption`: prefix each key with its collection and language (`"key": "Game russ Intro"`), and replace `invalid-file-name` and `duplicate-pack-file` exemptions, which are now unknown rules, by fixing the files.
- **Order.** Convert the raw files, update tool baselines, rebuild the `Baker` and every native consumer of `TextPack` and `TextBakingRules`, run the project's text checks, then rebake every resource pack with texts or prototypes. The raw file write times invalidate the text outputs, so no cache removal is needed.
- **Data, network and compatibility.** No persisted data, `MigrationRule`, compatibility marker or baked format changes; server and client resources from one bake stay interchangeable with those of the previous Engine for the same converted texts.
- **Acceptance.** A raw file without a section must fail the bake with `Text entry key must name a collection, a language and a key`; converted files must bake to byte-identical `.fotxt-bin` and `.fotxt-bin-server` outputs; a key repeated by two files and a collection without default-language entries must fail with their diagnostics; a project binder must still bind the same entries, so prototype names and descriptions stay present in every language through the ordinary text lookup.

## 2026.1.289-dev - 2026-12-27

### Changed

- The documentation translation test counts the description of `Server.MoveBridgeCatchUpMaxMs`, so the documentation job passes again. Runtime behavior is unchanged.

### Migration

- No migration is required. Settings, native and Managed APIs, resource formats, save data, the network protocol and compatibility markers are unchanged.

## 2026.1.288-dev - 2026-12-27

### Changed

- The server's copy of a running player no longer falls behind for the rest of the run. When a new movement plan starts further on than the server holds the critter, the server walks the way between at once, with the usual blocking checks, triggers and visibility updates, and then plays the plan as sent. Before, that way was put in front of the plan and walked again, so every turn could add to the lag and the critter jumped back by all of it when the server stopped it. `Server.MoveBridgeCatchUpMaxMs` bounds the walking time gained this way; it comes back at a quarter of real time.
- The divergence log line of `Process_Move` also reports `caught_up`, `held_direction` and `late_ms`, and its `server_hex` is the position before the catch-up. The `move_req` line of the `MOVESYNC` trace has a new `caught_up` field, and `move_sync_analysis.py` summarizes it as `caughtUp` and `caughtUpRequests`.

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.287-dev`. It affects the server side of player movement; the client and the wire protocol are unchanged.
- **Steps.** Add `Server.MoveBridgeCatchUpMaxMs = 2000` to a main config that lists every setting. `0` restores the previous behavior. A tool that parses the `Process_Move` divergence line must accept the three new fields; `bridge` there still counts all the missing hexes, while in the `MOVESYNC` trace it counts only those put in front of the plan.
- **Data, network and rollback.** Persisted data and compatibility markers do not change. Rolling back needs only the removal of the setting.
- **Acceptance.** `ServerCritterMovePositionReconciliation` covers a plan walked from where the player stands, a way longer than the allowance and the allowance's return.

## 2026.1.287-dev - 2026-12-27

### Changed

- The client checks the combined size of new downloads before starting them. On a full volume the updater can display the game's embedded translation and the additional space to free, rounded up after subtracting free bytes.

### Migration

- Rebuild the client runtime and host. Existing projects keep an English fallback. To localize the dialog, bake the optional `Updater` collection into `Embedded` as described in [Client updater](../explanation/runtime/client-updater.md) and repackage the client. The native `MakeDiskSpaceMessage` formatter accepts an optional second template argument. Recompile direct callers and update any tests comparing the old English wording. Save data, resource formats, settings and the network protocol are unchanged.

## 2026.1.286-dev - 2026-12-26

### Changed

- Native source generation preserves line boundaries and shares its incremental dependencies across build and bake targets.
- Mono Debug and Release use separate P/Invoke tables. Changing a shim archive or symbol reader refreshes its table. The Managed assembly timestamp now includes analyzer sources and release records.
- A standalone Managed build takes the bake output lock and invalidates the previous package selection before writing. Incremental baking tracks conversion settings and aggregate inputs, including text outputs supplied by language fallback.
- TextBaker checks the first-language file of each collection before writing and reports the missing language and collection together.

### Migration

- Reconfigure, rebuild the tools and run a complete bake before packaging. The previous internal content selection is invalidated automatically. After compiling Managed scripts separately, bake again to publish a matching manifest. Supply the missing base file for any incomplete collection. Complete collections, saved games, network compatibility and runtime resource formats need no changes.

## 2026.1.285-dev - 2026-12-26

### Changed

- Client updates over UDP use most of the link instead of a fixed 64 KiB per round trip, and packet loss no longer stops them. `UdpOrderedChannel` resends a packet as soon as three later sends have arrived, keeps the timeout for the end of a stream, and spreads its sends over the round trip. `UdpSendWindow` adapts the bytes in flight to the loss and queueing delay of the link, from 16 KiB up to `Network.UdpWindowSize`, whose default grows from `65536` to `1048576`. A `KeepAlive` reports up to 2,048 packets past the 32 bits of the header. The UDP client and server ask for socket buffers of twice the window. In the unit model of a 10 MB/s link the speed at 60 ms and 0, 1 and 5% of loss grows from 1023, 508 and 25 KB/s to about 7700, 6900 and 7000 KB/s, and at 250 ms from 256, 174 and 21 KB/s to about 2800, 2600 and 2500 KB/s. Clients built before this version gain most of it too, because the server is the sender: about 2070, 1950 and 750 KB/s at 60 ms, and 1800, 570 and 200 KB/s at 250 ms.
- `Network.UdpRedundancy` copies accompany only new data that fits the send window. A long stream no longer carries them.

### Migration

- **Introducing version and scope.** The adaptive send window lands in the version that replaces this entry's `Current` heading, on top of `2026.1.284-dev`. It affects `UdpOrderedChannel`, `UdpPacketInfo` and the new `UdpSendWindow` (`Source/Common/NetworkUdp.h`), `udp_socket::set_buffer_size()` (`Source/Essentials/NetSockets.h`), the UDP server and the UDP client. TCP, WebSockets and the interthread transport are unchanged.
- **`Network.UdpWindowSize`.** It is still the most unacknowledged bytes a sender keeps, in bytes. The channel used to fill it at once, and now it is the ceiling of the adaptive window. A main config that sets it keeps its own value.
- **Steps.** Set `Network.UdpWindowSize = 1048576` in every config that carries the old default `65536`, as the four example configs do; with the old value the speed stays bounded by 64 KiB per round trip. Keep the window below `ServerNetwork.MaxUdpReorderAhead` packets of `Network.UdpPacketSize`, or the server drops what a client sends ahead. Native code passes the current time to `UdpOrderedChannel::CanAcceptPayload()`.
- **Data, network and rollback.** No setting is added or renamed. The packet format and `UDP_PACKET_VERSION` 2 stay, because older peers ignore the payload of a `KeepAlive`. Old and new clients and servers work together, and a rollback needs no other change.
- **Acceptance.** `NetworkUdp::LossRecovery` covers the resend by later deliveries, reordering, the extended acknowledgements, a peer that reports only the header bits and the pacing. `NetworkUdp::SendWindow` covers the growth and shrinking of the window. `NetworkUdp::BulkThroughput` bounds the speed and the extra packets on fast, lossy and slow links.

## 2026.1.284-dev - 2026-12-26

### Changed

- The tutorials distinguish the starter server from the multiplayer game and trace a content edit and a failing test. The API index links directly to the method, event and property groups for each receiver.
- The guides connect startup, entity visibility, remote actions, persistence, map editing, package selection and upgrades to their implementation and verification steps.

### Migration

- No game migration is required. Only documentation, its navigation, reference rendering and tests change. Existing document IDs, addresses and runtime contracts are preserved.

## 2026.1.283-dev - 2026-12-26

### Changed

- Two test sources changed in `2026.1.282-dev` follow the repository formatter again, so the `Check formatting` job passes. Engine behavior is unchanged.

### Migration

- No project migration is required because only test source layout changed.

## 2026.1.282-dev - 2026-12-26

### Changed

- Only the engine can fire an `ExportEvent`. For these events the [native C++ API](../how-to/scripting/native-cpp.md) now exposes only `Subscribe` and `Unsubscribe`. AngelScript and Managed C# already limit scripts to managing subscriptions. Project events keep `Fire`. A global event can use every argument slot in C++ because its handlers receive no extra owner argument.
- Managed C# passes a dictionary to the engine in one traversal per conversion. Property writes, callback results and mutable event arguments keep keys paired with their values in enumeration order.
- The Managed and native manifests use the same metadata spelling for full method and event signatures. Their hashes distinguish arrays from dictionaries and mutable arguments from inputs. They also account for whether arguments and results admit `null`, nested callback signatures and ownership transfer on return. A matching frame size alone cannot establish compatibility.

### Fixed

- Removing a subscription matches both its issuer and its token. AngelScript and C# `UnsubscribeAll()` leave other backends and engine observers subscribed. A retired native script token cannot remove a later subscription in the same instance. Changes during dispatch take effect on the next firing.
- An AngelScript handler can replace a mutable array or dictionary. Calls from another backend release temporary collections even if the handler throws. A delayed resume or retry left by a rejected `Yield` cannot resume another call that reused the same context.
- Reading a virtual list property in C# evaluates its getter once even when the result exceeds the initial buffer. The list remains a detached copy.

### Migration

- When upgrading from `2026.1.281-dev` or earlier, run `rg -n 'Fire|GlobalEvent|EntityEvent' Scripts` and check included C++ helpers too. Since native scripting arrived in `2026.1.237-dev`, both global and entity wrappers exposed `bool Fire(const Args&...)` even for engine notifications. Compiling that call on an `ExportEvent` now fails the `CanFire` constraint. Direct host calls fail with `Only the engine can fire an exported event`.
- Keep `import NativeApi;`. For actual server startup, remove `game.OnStart().Fire();` and register `game.OnStart().Subscribe(OnReady);` in the module initializer with a `void OnReady()` handler. Let the server raise it. To signal a separate project action, declare `///@ Event Server Game OnProjectReady()`, move its subscribers to `game.OnProjectReady().Subscribe(OnReady);` and call `game.OnProjectReady().Fire();` at that action. Use `auto event {game.OnStart()};` for a stored subscription view. Project event priorities, mutable arguments and the `true` result for a stopped chain are unchanged.
- In native extensions, search for `SubscriptionOwner`. If a registration sets it to a nonzero value, change `entity->UnsubscribeEvent(name, token)` to `entity->UnsubscribeEvent(name, token, owner)` with that same value. The default owner is zero for engine observers. To clear just that owner's handlers use `entity->UnsubscribeAllEvent(name, owner)`. Keep native script tokens local to their issuing instance. AngelScript and C# need no syntax changes. Check that clearing one backend leaves other observers active on the next firing.
- For C++ extensions using `MakeNativeScriptTypeSignature(type)` from `NativeScriptManifest.h`, include `ScriptSystem.h` and call `MakeScriptTypeSignature(type)`. The old name no longer resolves. The result still spells a dictionary of arrays as `hstring=>int32[]`, for example. Use `MakeScriptArgsSignature(args)` for the whole argument list, including nullability.
- `MigrationRule Version` advances from `0 0 102` to `0 0 103` and `MANAGED_ABI_GENERATOR_IDENTITY` from 10 to 11. The Managed and native manifest hashes include each event's `Exported` flag. `FO_NATIVE_SCRIPT_ABI_VERSION` stays at 12. Reconfigure and rebuild the engine and baker, regenerate bindings and rebake all enabled roles together. Replace prebuilt script libraries for every target, relink static clients and repackage. Deploy or roll back binaries, assemblies, libraries and resources as one set. Settings, resource formats, network messages and stored properties are unchanged. No saved data conversion is needed.

## 2026.1.281-dev - 2026-12-26

### Fixed

- When a critter joins another off-map group, its client removes the former group members before receiving the new ones. The server checks cover for both groups after the exit event and before sending membership changes.
- A nested visibility refresh during item placement no longer sends the same appearance twice. A map item property update skips observers that an earlier callback destroyed or moved to another map.

### Migration

- No data, script API or protocol migration is required. Callers of `Critter.TransferToOffMapGroup` must hold both groups during regrouping. Cover both groups before calling and preserve that cover through exit handlers.

## 2026.1.280-dev - 2026-12-26

### Fixed

- Pathfinding keeps shorter routes through costly obstacles when a cheaper detour would exceed the step limit. Critter placement stays within the requested search radius. A distant observer no longer sees a path because of integer overflow.
- Removing a map item clears visibility for every observer even when the first disappearance handler destroys the item. A walk handler can remove another trigger, static or not, before its turn in the same step. A trigger item destroyed or taken off the map by an earlier handler no longer receives `OnCritterWalk`. One moved from under the critter or no longer marked as a trigger does not receive the entry.
- Text layout counts the gaps between lines and applies bottom skips before clipping. Tiled drawing uses the active frame of an animated sprite. Axial selection in Mapper includes the starting row.
- The frame rate includes the frame that ends the measurement interval and accounts for elapsed time. The time event manager releases an owner when its last event leaves the registry.

### Migration

- No project migration is required. Script signatures, settings, saved data, resource formats and network messages are unchanged.

## 2026.1.279-dev - 2026-12-26

### Added

- `Item.CompleteFade()` ends the current fade of a map item at once and shows its target alpha. A client script can use it when a received item replaces another one on the same hex, for example the remains of a broken barrel, so the hex does not look empty while the replacement fades in. A finishing item keeps its fade-out.
- `MapSpriteHolder.LitParticle` lights a particle sprite that is drawn directly into the scene. Such particles keep their authored colors in any light, so at night snow, dust and steam looked as bright as by day. With the field set before `Map.DrawMapSprite`, the client multiplies the effect by the day color and the light of its hex, the way it lights ordinary sprites. `NoLight` keeps the authored colors.

### Changed

- When a few map sprites are added, moved to another hex or removed, the client puts only those sprites into their places in the draw order. It used to sort all sprites of the map again in every such frame, so any moving picture or short particle effect cost as much as a full sort. The draw order itself does not change.

### Migration

- Rebuild the client, Mapper and Particle Viewer, regenerate the script bindings and rebake client scripts. Items that do not call `Item.CompleteFade` fade as before, and `LitParticle` is `false` by default, so existing effects look as before. Resources and saved data are unaffected.
- A custom particle backend must implement `ParticleRuntimeSystem::SetTint(ucolor)`: multiply the color of every live and future particle by the tint, where white leaves the authored colors. A class derived from `Sprite` that overrides `DrawInScene` takes the tint as its third argument.

## 2026.1.278-dev - 2026-12-26

### Fixed

- `Game.GetLocation` and `Game.GetMap` by prototype no longer return a location or map that is being destroyed. The lookup by identifier already skipped such entities. The occurrence index now counts only live entities.
- The client login tests read server script globals only while the server is stopped, so ThreadSanitizer no longer reports a race with a worker.
- The geometry viewer tests also clear the saved figure offset, so a value left by an earlier run no longer reaches the next one.
- Builds without native scripting compile again with Visual C++ 19.51. The metadata check for a native script library was a loop that always threw on its first record, which C4702 reports as unreachable code. The error itself is unchanged.

### Migration

- No project migration is required.

## 2026.1.277-dev - 2026-12-25

### Fixed

- Unit test builds with Managed C# compile again with Clang. The property callback test indexed its lists with a signed slot, which `-Wconversion` rejects.

### Migration

- No project migration is required.

## 2026.1.276-dev - 2026-12-25

### Fixed

- The client no longer crashes when a sprite update starts other sprites, for example when a footstep event of a model plays a particle effect. `SpriteManager::BeginScene` walked its update registry while such a start inserted into it. Started sprites still update in the same pass, a sprite restarted during its final update stays registered, and a sprite created at the address of a released one is no longer skipped.

### Migration

- No project migration is required.

## 2026.1.275-dev - 2026-12-25

### Added

- [Native C++ Scripting](../how-to/scripting/native-cpp.md) is a guide to gameplay modules in C++20: enabling the backend, modules and roles, the generated `NativeApi`, game hooks, prebuilt libraries, packaging, debugging and limits. The backend existed, but several pages still called it a reserved placeholder.

### Changed

- The guides were checked against the current sources. The scripting overview and the backend choice now compare AngelScript, Managed C# and native C++. Pages on the server, the client, persistence, networking, rendering, baking, updates, releases and coding contracts no longer describe renamed or removed interfaces.
- The effect format reference lists `dxbc` as a baked shader flavor. It used to list `hlsl`, which the baker only uses as an intermediate step.
- The native extension reference lists the geometry viewer among the applications that link the common, client and baker roles.
- A `Transform` migration rule whose function exists in no enabled script backend stops the server at startup. A build without a language backend used to report it only when a document needed the rule. See [data migrations](../how-to/project/data-migrations.md).
- The `validate` workflow builds the Linux server and client with `FO_NATIVE_SCRIPTING` in the new `native-scripting` job.

### Fixed

- A server build with both AngelScript and Managed C# loads `Transform` migration rules. Each backend required every function in its own scripts, so such a server didn't start. Now either language can define a function, but not both.
- The Content Showcase package check accepts the `Resources-<index>.data` bundles that the packager writes. It still expected one `Resources.data`.

### Migration

- Define each `Transform` function in exactly one language. No other project migration is required.

## 2026.1.274-dev - 2026-12-25

### Added

- `RunUnitTests` can run its shards at the same time. `FO_TEST_SHARD_JOBS` sets how many Catch2 shards of `FO_TEST_SHARD_COUNT` run in parallel, and each shard keeps its user data in a directory of its own. See [running unit tests](../contributing/testing/index.md).

### Migration

- No project migration is required. Without `FO_TEST_SHARD_JOBS` the shards still run one after another.

## 2026.1.273-dev - 2026-12-25

### Fixed

- The engine unit tests compile as a unity build again. Helpers with one name in several test namespaces are called by their full name in `ClientEngine`, `ClientServerIntegration` and `EntityLifecycle`.

### Migration

- No project migration is required.

## 2026.1.272-dev - 2026-12-25

### Fixed

- The engine unit tests build again with Visual C++ 19.51. This compiler sees that `FAIL` never returns and reported the fallback `return` after it in a `GeometryViewer` test as unreachable code.
- The documentation checks pass again: they expect the current number of API descriptions and the lifecycle state that replaced the two destruction flags of an entity. The managed shutdown test no longer declares its wrapper cache stub twice.

### Migration

- No project migration is required.

## 2026.1.271-dev - 2026-12-25

### Added

- `Critter.ReleaseExplicitPersistence(map)` withdraws only the critter's own persistence request. On a persistent map the critter stays saved together with the map; on a temporary map it becomes temporary with everything it holds. The caller covers the critter, its current map and its persistent descendants in advance. Another map, or a descendant with a request of its own, is rejected before anything changes. The method is experimental. See [releasing explicit persistence](../explanation/entity-and-property-model/index.md#releasing-explicit-critter-persistence).
- `DataBase::UpdateFields` saves several fields of a record as one change. The server saves this way the fields that a property migration changed in an entity, a player or the global data, so an interruption no longer leaves a half-migrated record.
- The property flag `NoPostSetter` refuses post-set callbacks. `Property::AddPostSetter` has a new argument `ignore_restriction`, with which the engine adds its own callbacks to such a property. See [property flags](../explanation/entity-and-property-model/index.md#property-runtime).
- `ServerEntity::MarkAsUnloading` and `ServerEntity::IsUnloading` describe a server entity that leaves memory and keeps its database record. It already reports `IsDestroying`, but the changes of its persistent properties are saved until `MarkAsDestroying`. `Game.UnloadCritter` uses this state. See [critter unload](../how-to/scripting/lifecycle-and-concurrency.md#persistence-during-critter-unload).
- An exported method can return `vector<refcount_ptr<T>>` of entities, so they stay alive until the script has its array.
- `TextPack::GetFallbackLanguage` returns the language that a baked language falls back to, and `BakeLanguages.fallback_chain` in `fo_formats.py` returns the whole chain.

### Changed

- A prototype text in a language comes from the nearest prototype that defines it in that language or in one the language falls back to. A child that overrides a description only in the base language no longer shows the parent's wording in a dependent language, such as an adult edition. The rule is the same for `$Text` fields and for bound `.fotxt` entries. See [prototype text](../how-to/content/text-and-localization.md#prototype-text-fields).
- `Game.GetCritters(CritterFindType.Any)` returns every registered critter without reading its properties and needs no cover. See [registry scans](../how-to/scripting/lifecycle-and-concurrency.md#registry-handles-and-filtered-critter-scans).
- `Map.GetPathLength(fromHex, toHex, cut)` returns 0 when both hexes are the same. It used to return 1 unless `cut` was positive.
- `Game.SetUserConfig` writes to the directory that the client loaded its settings from and raises an exception when the write fails.
- An application stops at startup with an error when its local configuration can't be read, the cache path is not a directory, or the configured writable cache directory can't be created. It used to go on without the saved settings and without a word about it. See [configuration](settings/configuration-and-data-sources.md).
- `CacheStorage::GetDataBounded` reports an entry whose path can't be checked as `Failed`, not `Missing`.
- Scripts can no longer subscribe to the ID lists that the engine maintains: `Location.MapIds`, `Map.CritterIds`, `Map.ItemIds`, `Map.RemovedStaticItemIds`, `Critter.ItemIds`, `Item.InnerItemIds` and the `<Entry>Ids` list of a custom holder entry. A subscription throws `Property does not accept post-setters`. An error in such a callback used to leave the saved lists and the saved entities out of step. See [post-set reactions](../how-to/scripting/lifecycle-and-concurrency.md#property-transformation-versus-post-set-reactions).

### Fixed

- Recovery stops when MongoDB fails to read a record for the replay of the journal. The error used to pass for a missing record.
- The JSON storage reports a collection directory that it can't open, instead of treating it as empty.
- A key listing of a failed database raises an exception, as a read does, and both also raise it when the failure happens while they run. They could miss a change that the failed write had moved to the recovery journal.
- A failed read wakes an idle commit thread, so the database reconnects at once. It used to reject every other read until the next write. Without the operation log, a write that follows a failed read is carried out as usual instead of stopping the server.
- A database panic releases the threads that wait in `WaitCommitChanges()` and `CreateSnapshot()`. Stopping the commit thread no longer retries a change that can't be saved after the panic until the process is terminated.
- Changes queued after `DataBase::ClearChanges()` are kept when the backend is still writing an earlier one. The first of them used to be dropped.
- `MakePersistent` raises an exception when a callback of `ExplicitlyPersistent` destroys the entity or its map. It used to go on and recreate the deleted records. See [persistence callbacks](../how-to/scripting/lifecycle-and-concurrency.md#persistence-property-callbacks).
- The changes that a `Game.OnCritterUnload` handler makes to the critter's own persistent properties before it returns are saved. They used to be lost. See [critter unload](../how-to/scripting/lifecycle-and-concurrency.md#persistence-during-critter-unload).
- A filtered `Game.GetCritters` and any `Game.GetAllNpc` raise a script exception when a registered critter is not covered. The process used to end.
- A handler of `Game.OnCritterAnimationPlaybackInit` or `Game.OnCritterAnimationProcess` can stop or replace the animation, change the model or take a rider off. The interrupted step ends there. It used to go on with a freed model or with an outdated choice.
- A critter that gets another model ends its current action and starts the next queued one. The action was chosen for the previous model, and the new one may have no frames for it.
- The pathfinding gag callback can move, remove and add items: the search asks about a snapshot of the cell and takes the result from its current state. It used to walk the list that the callback was changing. A gag item that appears in the cell during the check raises an error.
- An item on a map keeps its previous sprite when a new one can't be set up, and `Item.SetAnimPhase` rejects a phase that is not finite.
- A remote call that fails while the client writes it no longer blocks the messages after it: the complete messages stay and only the unfinished one is dropped. `NetOutBuffer::ResetBuf` and a failed start of a message drop the unfinished message too.
- The client keeps the current settings when an update moves the cache to another directory, and copies them there.
- A leading `+` of a setting only selects appending: `+$ENV{NAME}` no longer adds the plus to the value. A value that a built-in setting rejects leaves the previous one in place.
- A `shared_ptr` can be reset or reassigned from the destructor of the object it releases.
- An application is linked again when the archives of the managed runtime or its ready marker change. Building the browser runtime on a Windows host no longer passes options that the MSVC compiler and assembler reject.
- A run split with `FO_TEST_SHARD_COUNT` executes every unit test. Catch2 shuffles the tests with a new seed in each process, so the shards overlapped, and four shards left out about a third of the tests. All shards now get one `--rng-seed`.

### Migration

- Rebuild the server, the client, the mapper and the tools together and rebake all resources: the compatibility marker is `0.0.102`. Roll back the binaries together with their resources.
- Check the prototypes that override a text only in a base language. Every language that falls back to it now shows the child's own text; where the parent's wording was intended, add it to the child.
- Native code that calls `Server_Game_GetCritters`, `Server_Game_GetMaps`, `Server_Game_GetLocations`, `Server_Game_GetAllItems` or `Server_Game_GetOnlinePlayers` gets `vector<refcount_ptr<T>>` instead of `vector<ptr<T>>`. Script signatures stay the same.
- Review the `Game.OnCritterUnload` handlers: what they change in the critter's persistent properties now stays in its record. Changes made after a suspension are still not saved.
- Replace the script callbacks of the engine ID lists, such as `Map.CritterIds` or `Critter.ItemIds`, with events: `Game.OnMapCritterIn`, `Game.OnMapCritterOut`, `Game.OnCritterItemMoved`, `Game.OnItemInit` or `Game.OnItemFinish`.
- Handle the exception of `Game.SetUserConfig` where a failed write must not interrupt the script, and check the scripts that expect `Map.GetPathLength` to return 1 for one and the same hex.
- A prepared browser runtime is rebuilt once, because its ready marker changed.
- Stored data needs no conversion.

## 2026.1.270-dev - 2026-12-25

### Fixed

- A `Debug` build of the managed scripting backend compiles with Clang 21 and newer. A helper that only the overrun report of other configurations uses is now marked as such, so `-Wunneeded-internal-declaration` no longer stops the build.
- The coverage report works with Clang 20 and newer. Vendored libraries are no longer instrumented: these compilers write a coverage mapping for FreeType that `llvm-cov` cannot read, and it rejected the whole binary with `truncated coverage data`. Reports already excluded vendored sources, so their contents do not change.

### Migration

- No project migration is required.

## 2026.1.269-dev - 2026-12-24

### Fixed

- A stack overflow on Linux writes its crash report again. Since 2026.1.263-dev the compiler probes the stack in every large prologue, so an overflow faults on the first instruction of a new unwind row. The crash handler took the row before it, read the guard page and died without a report.
- The test of an updater whose server never comes back waits for the whole series of reconnects. It counted loop steps, which gave about twelve seconds on Linux, while the client gives up later. The test now checks that the client makes exactly five attempts.

### Migration

- No project migration is required.

## 2026.1.268-dev - 2026-12-24

### Added

- `UpdaterResult::NotEnoughDiskSpace` and `Updater::GetDiskShortage()`. `DiskSpace.h` owns `DiskSpaceShortage`, `DiskSpaceException`, the space checks and the player message.
- `fs::disk_write_file::is_out_of_space()` tells a full volume or an exhausted quota from any other failed operation.

### Fixed

- A client whose disk is full says how much space the game needs and how much is available. The updater used to answer with `Client update failed. Please install the latest full client package.`, and a client that could not unpack its script runtime ended with a crash report.
- A self-update that a full disk stops after the download, while the runtime is put in place, shows the same message instead of closing silently.
- `fs::disk_write_file::preallocate` fails on Linux and Android when the volume is full. It used to fall back to a sparse file and report success.

### Migration

- `ShowUpdaterFailure` takes the disk shortage as its second argument; pass `Updater::GetDiskShortage()`, read before the updater is destroyed. Code that switches over `UpdaterResult` handles `NotEnoughDiskSpace`, which was `Failed` before.
- Restoring script runtimes to a full volume throws `DiskSpaceException` instead of `ScriptSystemException`. No script signature, setting, save, network or package format changed.

## 2026.1.267-dev - 2026-12-24

### Changed

- The client updater survives a lost connection. It connects again and continues from the bytes on disk, and ends with `ConnectionFailed` only after five attempts in a row that saved nothing new. Before, every drop ended the run and the player had to start the client again. A first connection that fails still ends the run at once.

### Fixed

- The server no longer drops an updater client that still receives data. While the peer takes an updater response, the ping and inactivity watchdogs wait for it; ordered UDP reports that progress from acknowledgements and TCP from the parts of a batch that the system accepted. Before, a response that took longer than `ServerNetwork.ClientPingTime` ended in a ping timeout.
- One small updater response that arrived within a round trip no longer raises the response size straight to `Network.UpdateFileMaxPortionSize`. Each response is at most twice the size of the last one that arrived.

### Migration

- No project migration is required: the wire protocol, settings and persisted data are unchanged. The server-side fixes also help installed clients; the reconnect works once the client runs this version. A project that lowered `Network.UpdateFileMaxPortionSize` only against ping timeouts may restore its value.

## 2026.1.266-dev - 2026-12-24

### Fixed

- Projects with AngelScript build with Xcode again. The SDK exported its headers as ordinary ones, so a warning inside `angelscript.h` stopped the macOS and iOS builds. The Engine now exports them only as system headers on every platform.
- The exception safety audit passes again. Its baseline did not match two functions of the TCP server transport that now name `asio::async_read` and `asio::async_write` in full. Their guarantees are unchanged.

### Migration

- No project migration is required.

## 2026.1.265-dev - 2026-12-24

### Fixed

- The TCP server transport writes to a socket and closes it only on its network thread. A worker thread could start a write while the network thread closed the same socket after the client had disconnected, which was a data race. Data sent right before a disconnect still leaves first.
- The `Debug` web client builds again. Its standard library rejected an implicit conversion in the lock order check, and the conversion warning is now an error.
- `Debug` builds with Xcode no longer define `_LIBCPP_HARDENING_MODE` a second time. Xcode sets the stricter debug mode there itself, so the macOS build stopped with `macro redefined`.
- Unit tests build with `FO_UNITY_BUILD` again. Two test files defined the macro `MAKE_SERVER` differently, and the warning about it is now an error.
- The code coverage build compiles with GCC again. Two test loops copied a pair on every step, and the warning about it is now an error.
- `validate_project_interface.cmake` expects the 68 options and 10 helpers that the project interface has had since `FO_FUZZING` and `AddSystemIncludeDirectories`.
- Unit tests listen on ports 22000–29999 instead of 42000–49999. The old ports belong to the range from which Linux takes ports for outgoing connections, so a foreign connection could own one, and the test failed after 30 seconds with `Address already in use`.
- `test_runtime_compiler_isolation.py` keeps the logs of the compiler server and of the build apart. In one shared log the two processes sometimes overwrote the line that the test looks for.
- `test_connection_and_line_limits_close_the_connection` sends the long line to a host of its own. The first host sometimes had not yet released the place of the closed client and answered `Too many agent connections`.
- `ModelAnimationUsesProjectLocomotionAndFrozenPose` limits the time of the short frames between the compared poses. A delay of about a third of a second before the first pose made two poses coincide and failed the test, as the ThreadSanitizer job did.
- The sanitizer jobs of `validate.yml` no longer fail after all tests have passed. The step stopped its memory report loop with a command that returned an error when the loop had already ended.

### Migration

- No project migration is required: no script signature, setting, save, network or package format changed. The TCP transport keeps the order of data and disconnects.

## 2026.1.264-dev - 2026-12-24

### Fixed

- `native_source_audit.py explicit-local-types` and `local-variables` skip a local that is brace-initialized from a lambda, as they already skipped `auto name = [] ...`. `clang-query` 20 crashes when it dumps such a lambda with a `catch (...)` handler, so one local ended the whole audit without a result. The body of the lambda is still audited.
- 28 locals in Engine sources and tests that the audit did not reach before name their type or drop a redundant `const`.
- Two test files no longer move the same local in several Catch2 sections or name a local after moving it, which `use-after-move` reported. Test behavior is unchanged.

### Migration

- No project migration is required: no script signature, setting, save, network or package format changed. A project that runs these audits over its own sources may see findings in files where the tool used to crash.

## 2026.1.263-dev - 2026-12-24

### Added

- `FO_FUZZING` generates `<dev-name>_Fuzzing`, a libFuzzer application for the parsers of external data: network message framing and typed reads, UDP packets, the secure channel, configuration files and the text form of property values. The `RunFuzzing` target and `BuildTools/run_fuzzing.py` run every target and keep the corpus; `validate.sh fuzzing` and the `fuzzing` job of `validate.yml` do it under AddressSanitizer and UBSan. The option needs Clang on a non-Windows host.
- `native_safety_audit.py lock-annotations` rejects a mutex that no `FO_TSA_*` attribute names and every `std::` mutex or lock outside Essentials and the native script SDK.
- `Debug*` and sanitizer builds, except `San_Thread`, check the order of `fo::` locks at run time (`FO_LOCK_ORDER_CHECK`). The first acquisition that closes a cycle stops the process with the stack of the opposite acquisition, and so does a repeated lock of a non-recursive mutex.
- `fo::recursive_mutex`, `FO_TSA_REENTRANT_CAPABILITY`, `FO_LIFETIME_BOUND` and `FO_LIFETIME_POINTER`. The lifetime attributes mark the `unique_*` pointers, `string` and `strex`. Every supported Clang rejects an assigned or returned view that outlives its owner; Clang 23 also rejects one that brace initialization takes from a temporary (`-Wlifetime-safety-permissive`).
- The `newest-clang` CI job and the `linux-newest-clang` validator build every application and the unit tests with Clang 23 and run the tests. `prepare-workspace.sh newest-clang-packages` installs that compiler. Shipped Linux binaries keep Clang 20.
- `full-unit-tests` is a build target of `buildtools.py`: every application of `full` together with the unit tests.
- `AddSystemIncludeDirectories` adds the include directories of vendored libraries, whose warnings are not reported.

### Changed

- Every compiler warning in an Engine target is an error: `/W4 /WX` on MSVC, `-Wall -Wextra -Wconversion -Wshadow` and further groups with `-Werror` on GCC and Clang. The flags also cover project sources added through `AddEngineSources`. Vendored targets do not receive them.
- The native script baker compiles modules with `-Wall -Wextra -Wconversion -Wno-sign-conversion -Wshadow` on GCC and Clang. Until now only MSVC had a warning level.
- Clang builds also treat the `beta`, `reference-return` and, where the compiler knows it, `pointer` groups of Thread Safety Analysis as errors. Locks that the analysis could not see, among them the time event manager, the thread pool and the managed runtime, now carry annotations.
- `Debug*`, sanitizer and coverage builds check the preconditions of the standard library. `San_Undefined` and `San_Address_Undefined` also check Engine and project sources with `float-divide-by-zero` and `local-bounds`.
- Linux binaries link with full RELRO and immediate binding (`-z relro -z now`) and compile with `-fstack-clash-protection`; optimized configurations without a sanitizer also use `_FORTIFY_SOURCE=3`. Benchmarks of properties, configuration files, path finding and client map access show no measurable cost. The stack protector stays off: it slowed the same benchmarks by about 6%.

### Fixed

- `strex` conversions of a floating-point text to an integer no longer overflow when the value lies at the upper bound of a 64-bit type; the result is the bound.
- `NetInBuffer::Read<bool>` rejects a byte other than 0 and 1. Such a byte from a peer used to produce an invalid `bool`.
- `type.getMethodDeclaration` in AngelScript returns an empty string for a negative index instead of dereferencing null.
- The particle editor keeps the capacity of a SPARK group at 1 or more; a negative number used to become a huge unsigned capacity.
- A run split with `FO_TEST_SHARD_COUNT` executes every unit test. Catch2 shuffles the tests with a new seed in each process, so the shards overlapped: the four shards of the ThreadSanitizer job left out about a third of the tests. All shards now get one `--rng-seed`.
- The Direct3D renderer unbinds the extra model textures after a draw. The call passed a view count of 0, so they stayed bound.
- The Linux baker library contains `RenderDrawBuffer::CheckAllocBuf`. The symbol was missing, so the library called the copy in the host executable, and a host without one would crash on that call. Runtime modules now link with `-z defs`, which rejects a missing symbol.

### Migration

- Project sources added through `AddEngineSources` now fail to build on a warning. Fix the warnings; most of them are implicit narrowings, which take `numeric_cast`. Add the headers of vendored libraries with `AddSystemIncludeDirectories` instead of `AddIncludeDirectories`.
- Native script modules get the new warning level on GCC and Clang, and a warning fails the bake, as it already did on MSVC.
- Clang may report a view or pointer that outlives a temporary smart pointer or string, and Clang 23 reports more of them. Keep the owner in a variable, or use `strvex` for a view into the source text.
- A `Debug` or sanitizer build may stop on a lock order that production tolerates. Choose one order and declare it with `FO_TSA_ACQUIRED_BEFORE`.
- Pass the project native directories to the new audit: `native_safety_audit.py lock-annotations --scope <dir>`. Replace `std::` mutexes with the `fo::` ones and annotate the state they guard.
- No script signature, save, network or package format changed.

## 2026.1.262-dev - 2026-12-24

### Changed

- `format-content` needs about a quarter of the former processor time for prototypes that are already formatted. A file whose text does not change is no longer parsed twice more to compare its meaning, and the configuration reader in `BuildTools/fo_formats.py` walks a line character by character only when the line holds a `#`. Every tool that reads configuration files through that reader gets faster too.

### Migration

- No project migration is required. The formatting result, the meaning check of a rewritten file and the exit codes stay the same.

## 2026.1.261-dev - 2026-12-23

### Changed

- `Application` begins and ends every frame itself. `RunMainLoop(frame)` calls the frame function between the two, directly and without wrappers. The function must be `noexcept`, which the compiler checks, also in `WebRelated::StartMainLoop()`. A failed begin or end of a frame now ends the process in Mapper and the viewers too; they used to report it and go on.
- After a quit request `Application` stops the loop on iOS and Web too, and `RunMainLoop(frame, finish)` calls the optional `finish` once on every platform. Only the Web client used to stop its loop and clean up; now the iOS client cleans up as well, and Mapper and the viewers stop their frames.
- The server window and the headless server with embedded clients run through `RunMainLoop(frame)` too, so `Render.FixedFPS`, `Render.Sleep` and `Game.SetFrameRateCap(fps)` pace them. Both loops used to run without any pacing of their own.
- The Web client creates its application in `main`, like every other Web application, and no longer waits for the persistent data in a startup frame of its own. The `preRun` hook that every Web target links loads that data before `main`. See [Web debugging](../how-to/platforms/web-debugging.md#persistent-data).
- The embedded client and the loadable client runtime library share one frame and one cleanup, `ClientFrame()` and `CleanupClient()` in `Source/Client/ClientMainLoop.cpp`, instead of keeping a copy each. An exception of a client that shuts down no longer ends the process of the library runtime. The update messages of both now start with `Client runtime:` in the log, instead of `Client runtime embedded:` and `Client runtime DLL:`.

### Removed

- Public `Application::BeginFrame()` and `Application::EndFrame()`. They are private now.
- `ClientRuntimeHostResult::LoadedBuildHash`, which nothing read.

### Migration

- Only native code with its own main loop or frame function changes; look for `BeginFrame(`, `EndFrame(`, `RunMainLoop(` and `StartMainLoop(`. The compiler reports every affected use: a call of a private member, or a frame function that cannot be converted to `void (*)() noexcept`. Declare the frame function `noexcept`, handle its exceptions inside and remove its `BeginFrame()`/`EndFrame()` calls. A loop of its own becomes a frame function for `GetApp()->RunMainLoop(frame)`. Cleanup that has to follow a quit on iOS and Web goes into the second argument, which is `noexcept` too.
- A project that relied on an unpaced server window or headless server with embedded clients sets `Render.FixedFPS = 0`, `Render.VSync = False` and `Render.Sleep = -1` for it. A tool that searches the client log for the update messages looks for the new prefix.
- A page that does not link `BuildTools/web/persistent-data.js` through `SetupApplicationTarget` loads the browser files before `main` itself.
- Rebuild the native targets. No script signature, setting, save, network, client runtime ABI or package format changed.

## 2026.1.260-dev - 2026-12-23

### Fixed

- The comment above `WebExitImpl` is one line, so the native comment check accepts it next to the formatter marker. The blank line that separated them did not reach `2026.1.259-dev`, and the check still counted three lines.

### Migration

- No project migration is required. Only a comment changes.

## 2026.1.259-dev - 2026-12-23

### Added

- `ManagedScript.InterpreterOnly` runs managed scripts through the Mono interpreter on a desktop, so the cost an interpreter-only target such as Web pays can be profiled with the native tools. It is off by default and does not change the Web client, which always interprets. See [Diagnostics and debugging](../how-to/scripting/managed-csharp.md#diagnostics-and-debugging).

### Changed

- The Web target builds and links with native WebAssembly exceptions instead of the JavaScript exception model. Native code and calls between C# and the Engine no longer pass through JavaScript trampolines, and the client module is smaller. The browser minimum becomes Chrome 95, Firefox 100 and Safari 15.4.
- `WebRelated::StartMainLoop()` returns to its caller, and `exit_app()` stops a page with a WebAssembly trap. Neither leaves native code through a JavaScript exception anymore. See [Main loop, audio, and input](../how-to/platforms/web-debugging.md#main-loop-audio-and-input).
- Repeated access to an entity from client scripts reuses a cached wrapper, component access no longer creates its wrapper through reflection, and entity `==` compares pointers in place. This matters most where scripts are interpreted.
- Client and mapper scripts read a virtual property of a scalar, `hstring` or value type by calling its registered getter directly, without two crossings into native code. An exception of the getter reaches the reading script unchanged. See [Managed C# scripting](../how-to/scripting/managed-csharp.md).
- A list of one concrete entity, prototype or fixed type crosses between native code and scripts as one block of pointers, and a collection returned by an Engine method is no longer copied item by item a second time.
- An Engine method that takes up to two strings or returns one no longer boxes its other arguments, and reading an empty list or dictionary property no longer calls back into scripts to create it.
- Reading a property that is a list of `string` or `any`, or a dictionary of fixed-size values or lists, enters scripts once instead of once per key and element. See [Managed C# scripting](../how-to/scripting/managed-csharp.md).
- An ordinary entry from native code into scripts takes no lock and makes no `dynamic_cast`, and `ManagedScript.OverrunReportTime = 0` also spares the clock reads around every entry.
- `Invariant.Verify` and the `==` of entities and generated value types can be inlined by Mono, which the interpreter needs most.
- Rounding a floating-point value to an integer (`iround`) no longer calls the C library, and the browser build reads its clock without 64-bit conversions. Vector map drawing takes less processor time in the browser.
- The Web client gives every draw a small uniform buffer of its own instead of one shared 4 MB buffer, and no longer waits for the GPU process on every frame to query GL errors. Chrome on Windows copied the whole shared buffer for each draw, which limited the frame rate even on a fast GPU. See [Rendering](../explanation/rendering/index.md).
- The null renderer postpones a render-target clear until the pixels are needed and accepts textures of up to 4096 pixels per side, like common GPU backends.
- The agent instructions in `AGENTS.md` name the signatures they forbid: `Co-Authored-By` trailers and tool attribution such as "Generated with ..." stay out of commit messages, pull request descriptions and tags, whatever the tool or harness adds by default.

### Fixed

- C# scripts can read and write a property of type `any[]`. Its elements were treated as plain strings, so a read failed and a write stored damaged text.
- The process termination test compiles again. It checks the ordinary exit through the Android branch, because the Web client no longer exits through the C library.
- The formatter marker of `WebExitImpl` stands apart from the comment above it. Together they made a three-line comment, which the native comment check rejects.
- UndefinedBehaviorSanitizer builds leave out the two tests that take every descriptor from the process. The sanitizer opens a pipe to check a pointer, so it ended the whole test run there.
- MemorySanitizer builds leave out the test that renews the certificate of a running listener. LibreSSL takes random bytes from libc and hashes in assembler, so the sanitizer reported its buffers as uninitialized.
- The oversized request test in `test_agent_protocol.py` sends the shortest rejected line. A longer one left unread bytes in the socket, so the close could break the send, and the test failed now and then on a loaded machine.

### Migration

Rebuild matching native components and rebake every managed role with ABI generator identity `10`; scripts need no changes.

Rebuild the complete Web target. An embedding project that links its own prebuilt Web library must build it with `-fwasm-exceptions`; the link rejects a library built for the JavaScript model. A Web application that calls `WebRelated::StartMainLoop()` must return from `main` right after it, and a custom page shell should ignore the uncaught error that arrives after `window.foClientExited` is set.

## 2026.1.258-dev - 2026-12-23

### Fixed

- The managed callback, dynamic assembly and stack trace tests build again: their `Entity` stand-in has the wrapper members that `Native.cs` calls.
- The source formatter leaves the JavaScript of `WebExitImpl` alone. It used to split `===` there, which would have broken the Web build after a format run.
- The contract change ledger explains the API inventory change made by `Game.GetFrameRateCap()` and `Game.SetFrameRateCap(fps)`.

### Migration

- No project migration is required. Only tests, a formatter marker and contract records change.

## 2026.1.257-dev - 2026-12-23

### Changed

- The WebSocket listener accepts only the RFC 6455 handshake (`Sec-WebSocket-Version: 13`) and answers any other version with `426 Upgrade Required`. An HTTP request body is refused with `413` before it is read. See [Output pacing and listener recovery](../explanation/authority-and-networking/index.md#output-pacing-and-listener-recovery).
- The vendored websocketpp lists its local changes in `FONLINE_PRUNED_FILES.md` and marks them in the sources. Its version stays 0.8.2: the `0.9.0` section of its changelog described the local Asio port, not an upstream release.

### Fixed

- A WebSocket client that stops reading no longer makes the server take, seal and queue everything prepared for it, and its pings no longer queue a reply each. The next batch is taken after the previous one is written, as on TCP.
- Concurrent dispatches of one WebSocket connection can no longer reorder its sealed data.
- A certificate or key that fails to load no longer stops the secure WebSocket listener until a restart: new connections keep the last pair that loaded, and a renewed pair is picked up without a restart.
- An accept error, such as running out of descriptors, no longer stops the TCP listener until a restart. The WebSocket listener waits 500 ms before the next attempt instead of retrying in a busy loop.

### Migration

No project change is needed: the Engine clients and current browsers already send version 13. Rebuild the server. A custom WebSocket client that speaks an older draft must move to RFC 6455.

## 2026.1.256-dev - 2026-12-23

### Changed

- `Application` owns the `FrameBalancer` and runs the main loop of the client, Mapper and viewers through `Application::RunMainLoop(frame)` on every platform. `SetFrameRateCap` changes the cap in the balancer, so the loop no longer asks for it on every frame, and the frame that changes the cap already ends with it.
- `RunMainLoop` returns `false` on iOS and Web, where the platform keeps calling the frame. The applications then leave `main` without teardown. On iOS they used to shut down right after the first frame.
- The Web client still starts through `WebRelated::StartMainLoop`, because it creates the application in a frame, after the persistent data is loaded.
- `Game.GetFrameRateCap()` returns the refresh rate of the display where the display paces the frames: in iOS, Android and Web builds, and elsewhere while `Render.VSync` is on. It used to return the configured number, which had no effect there. Browsers do not report the rate, so Web builds return zero.

### Removed

- `Application::SetMainLoopCallback`. `RunMainLoop` registers the iOS animation callback itself.

### Migration

- An application with its own main loop calls `GetApp()->RunMainLoop(frame)` instead of keeping a `FrameBalancer` or calling `SetMainLoopCallback`, and returns from `main` when the call returns `false`. The frame function takes no parameters there and in `WebRelated::StartMainLoop`, which no longer accepts a data pointer. A project that saves the result of `Game.GetFrameRateCap()` as the choice of the player saves it only where the cap can be changed: in desktop builds without `Render.VSync`. Other projects need no migration. No script signature, save, network or package format changed.

## 2026.1.254-dev - 2026-12-23

### Added

- The server logs `Player job lock wait` when player input waits 200 ms or longer for the lock of its player, and the health file reports worker pool threads, running jobs, overdue jobs and the longest overdue. The two tell lock contention from a shortage of workers.

### Migration

- No project migration is required. A reader of the health file must skip lines it does not know. No script signature, save, network or package format changed.

## 2026.1.253-dev - 2026-12-23

### Fixed

- The client stays connected when a setter or post-setter of a property received from the server throws. The exception is reported, the received value is stored and the remaining callbacks run. It used to close the connection, so one faulty script handler ended the session.

### Added

- `Properties::SetValueFromData` and `Entity::SetValueFromData` take a `report_callback_errors` flag, `false` by default. `ClientStaysConnectedWhenACallbackOfAReceivedPropertyFails` and `PropertyReceivedValueSurvivesFailedCallbacks` cover both values.

### Migration

- No project migration is required. Script assignments still receive the exception of their own callbacks. No script signature, save, network or package format changed.

## 2026.1.252-dev - 2026-12-23

### Fixed

- The socket client connection reads everything the socket holds in one pass, up to 1 MiB. It used to read again only after a completely filled buffer, but a browser hands over one WebSocket message per read. A web client that rendered fewer frames than the server sent messages fell further behind with every frame, answered pings too late and was disconnected.
- Data that arrived together with a closure or a socket error is delivered before the connection reports it.

### Migration

- No project migration is required. No script signature, save, network or package format changed.

## 2026.1.251-dev - 2026-12-22

### Fixed

- `MapManager::Transfer` to another map or off the map announces travelling riders as detached only after their master has left the view. Riders used to be announced first, so every viewer dismounted them from a master that was still standing on the hex, and the rider was drawn on foot while the scene faded out.
- `CritterHexView` keeps a rider in the seat of a master that is fading out of the map, unless the rider moves.

### Added

- `Critter::DetachFromCritter(publish)` can leave the announcement to its caller. `RidersLeaveWithTheirMasterBeforeTheyAreAnnouncedDetached` checks the order on the rider's client and on an observer.

### Migration

- No project migration is required. A transfer inside one map keeps its order. No script signature, save, network or package format changed.

## 2026.1.250-dev - 2026-12-22

### Fixed

- Managed scripts of a 32-bit process accept native objects above 2 GB. A generated wrapper converted the 64-bit handle slot with a checked cast to the signed `IntPtr`, so an entity or a native reference allocated in the upper half of a large-address-aware x86 process failed with `OverflowException` in event adapters, script callbacks, method arguments and return values. Generated code now goes through `Native.ReadHandleSlot` and `Native.MakeHandleSlot`, which keep the address bits unsigned. The packed frame layout is the same on every pointer width.

### Migration

- Rebake Managed resources so that the generated API uses the new helpers. No script signature, save, network or package format changed.

## 2026.1.249-dev - 2026-12-22

### Added

- `WorkerPool::Diagnostics` reports the backlog of due jobs: `OverdueJobs` counts the ones still waiting for a worker and `LongestOverdue` is how late the oldest of them is. The server window shows both under `Performance details`.
- Script methods `Game.GetFrameRateCap()` and `Game.SetFrameRateCap(fps)` read and change the frame rate cap of the running desktop client or Mapper, so a project can offer the cap in its options without a restart. Zero removes the cap and a negative value is rejected. `Render.FixedFPS` stays the startup value.
- `FrameBalancer::SetFixedFps` and `Application::GetFrameRateCap`/`SetFrameRateCap` carry the live cap in native code. A changed cap starts without the time debt of the previous one.

### Changed

- `WorkerPool` takes a due `Player` or `NotLoggedInPlayer` job ahead of older due world jobs, every other time. A woken player job becomes due at the moment of the wake, so in strict deadline order it waited behind every world job that was already late: on a busy server input could wait for more than a second while the workers were partly idle. The job after an overtaking one is always the oldest due job, so a flood of input cannot stop movement and time events.

### Migration

- No project migration is required. Jobs of one kind keep their order; code that relied on a player job running after older due jobs of another kind must synchronize through entity cover instead. No script signature, save, network or package format changed.
- No project migration is required. An application with its own main loop passes `GetApp()->GetFrameRateCap()` to its balancer before each loop to follow the live cap. No save, network or package format changed.

## 2026.1.248-dev - 2026-12-22

### Added

- Map character sprites can use four geometry levels, adaptive update rates and supersampling. Compatible repeated poses can reuse a rendered frame. The server combines overlapping visibility lists using the existing membership index.
- `Render.ModelDisableShadows` turns off projected model shadows for debugging and performance measurements.

### Changed

- Compatible meshes using the default model effect can share a skin binding when the pose matrix comes from the same joint and the inverse bind matrices match byte for byte. This preserves vertex weights and leaves more room in the bone palette.
- Model textures now share 4096 × 4096 atlas pages instead of 1024 × 2048 ones, so parts of a character no longer split between pages and different models can use one page. A page takes 64 MiB of video memory. Particle textures moved to their own 1024 × 2048 pages.
- Body and movement tracks now reuse their joint masks between binding changes. Inactive tracks skip joint-name lookups.
- Walking and running actors in large crowds share a refresh budget. In quality modes 1 through 4, moving a sprite without attached particles preserves its scheduled refresh. Characters off screen refresh 24 times per second during a one-shot action, 12 while moving and 4 when idle, while the player keeps the full rate. Linked rest poses reuse a single hierarchy traversal.

### Fixed

- Meshes with different culling modes or occupied texture slots draw separately. A cut no longer exposes the back faces of intact attachments, and an empty texture slot stays empty.

### Migration

- Initialize `Render.ModelQuality = 0` and `Render.ModelDisableShadows = False` in the main profile for fixed rendering. Without a key, the config baker reports, for example, `Uninitialized server setting Render.ModelQuality` and stops. Use quality 1 for adaptive rendering. Rebuild tools, server and clients for compatibility 0.0.101 and force a model mesh and metadata rebake. Older readers reject LFMODMSH flag 1. Save files and network message layouts are unchanged.
- With `Render.ModelQuality` 1 through 3, a file named `Name_Lod0.fbx` next to `Name.fbx` is reserved for close-up geometry and is loaded automatically. Rename unrelated files that carry this suffix, or make them meet the [detail file requirements](../how-to/content/model-format.md#map-character-quality). A mismatch keeps the base model from loading.

## 2026.1.247-dev - 2026-12-22

### Changed

- `BuildTools/cmake/RunTestExecutable.cmake` reads a positive `FO_TEST_SHARD_COUNT` environment variable and runs that many Catch2 shards (`--shard-count`/`--shard-index`), each in a process of its own with a `<target>-<config>-shard<index>.log`; every shard must exit with 0 and print a Catch2 summary. Without the variable the runner behaves as before.
- CI: the thread-sanitizer leg of `validate.yml` runs the unit tests in four such shards and drops `memory_limit_mb` from `TSAN_OPTIONS`. With the limit set to 10 GB the single unit-test process still grew to 14.9 GB of the hosted runner's 15.7 GB, so the limit did not bound it and the runner was lost again; each shard now starts a fresh process, and no test is dropped.
- The client map takes every whole `Hex.ScrollFixedDt` step a frame covers, up to ten, instead of one step per frame. Below 100 FPS manual scrolling, automatic scrolling and zoom used to run slower than their configured speeds: at 60 FPS they reached 60% of them, at 25 FPS a quarter. Steps of automatic scrolling and zoom compound, so one long frame eases exactly as far as the same time split into short ones. A non-positive `Hex.ScrollFixedDt` is now an error.

### Fixed

- `Map.MoveScreenToHex` puts the visual center of the hex in the middle of the view at every speed, window size and zoom. The view origin used to be rounded to a whole hex and the half-hex bias was missing, so the view stopped up to two hexes away, at a distance that depended on the window size.
- Zero-speed `Map.MoveScreenToHex` (`MapView::InstantScrollTo`) no longer keeps the previous offset inside a hex, and an unfinished automatic scroll no longer moves the view after the jump. An extra scroll offset, such as a screen shake, is still preserved for its owner to remove.
- `MapView::ScrollToHex` adds the critter `HexOffset` instead of subtracting it, so the view stops at the critter rather than on the opposite side of its hex. The unused `MapView::GetCenterRawHex` is removed.
- Two new comments in `MapView.cpp` and `Rendering-OpenGL.cpp` drop the final period of their concluding sentence, so `check_native_source_layout.py --comments` and its baseline test pass again.

### Migration

- A project that wants sharded unit-test runs sets `FO_TEST_SHARD_COUNT` in the environment of the `RunUnitTests` build.
- Scroll and zoom speeds tuned on a client that runs below 100 FPS now feel faster, because the configured values apply in full. Lower `Hex.ScrollSpeed`, `Hex.ZoomSpeed` or the speeds passed from scripts if the old pace was intended. No script signature, save, network or package format changed.

## 2026.1.246-dev - 2026-12-22

### Added

- `Game.DrawMountedCritter3d` draws a model and a rider on a named seat in a single preview. Each has its own animation and equipment layers. Drawing the same instance with `Game.DrawCritter3d` removes the rider.

### Fixed

- A long pause could make an endless Effekseer emitter draw thousands of missed births together and exceed its sprite budget. After a gap longer than the one-second prewarm interval, these emitters now advance by one prewarm interval in frame steps.

### Migration

- Regenerate the script bindings and rebuild the client, mapper and particle tools. Existing effects, attachments, seeds, saved data and network messages need no conversion. Finite effects still advance by the full frame duration. The elapsed time exposed by the particle facade still includes the whole pause.

## 2026.1.245-dev - 2026-12-22

### Fixed

- OpenGL and OpenGL ES assign each linked sampler its baked texture unit. Indoor masks, scene backgrounds and extra model textures can now sample their own inputs. Model texture binding checks the slots used by the effect independently of the pass number.
- Flat map sprites draw once within the flat stage, with fog interleaved by draw order. This removes a redundant draw that darkened translucent decals and obscured overlays submitted by `BeforeSprites`.
- Map and light effects receive top-down world and screen coordinates even when the source render target is vertically flipped. The camera bases now include the flip and the full height of the padded target.

### Migration

No project migration is required. Existing sampler names, pass metadata and texture units are unchanged. Rebuild the renderer and check multi-texture effects that previously sampled the primary texture in every slot. No script, save, network or package format changed.

## 2026.1.244-dev - 2026-12-22

### Changed

- CI: the thread-sanitizer leg of `validate.yml` sets `memory_limit_mb=10240` in `TSAN_OPTIONS`. Its heartbeat showed the single unit-test process growing from 1.7 to 15.4 GB of the hosted runner's 15.7 GB before the runner was lost; past the limit TSan now flushes its shadow memory instead. Every sanitizer heartbeat also names the largest process and its resident memory.

### Fixed

- The exception-safety baseline re-accepts the five native scripting functions whose bodies now call `IsNativeScriptFieldRefType`; their levels are unchanged, so `native_safety_audit.py exception-safety --require-classified` and its baseline test pass again.
- `NetworkServerAsioShutdownDisconnectsAcceptedConnections` walks test ports until one listens, like the other socket tests, instead of failing when its first port is already held (`Address already in use` on a wide-coordinates CI run).
- `BuildTools/tests/test_docs_api.py` expects 2661 explicit contract symbols (2660 experimental) after `setting.common.Render.ModelDirectDraw` was removed, and `test_docs_description_translations.py` expects 5588 description entries for the same reason, and the exception-safety baseline re-accepts `NativeScriptHost::FindScriptFunc`, whose body gained the no-result lookup; its level stays Basic.

### Migration

- CI and audit-baseline changes only; projects need no migration.

## 2026.1.243-dev - 2026-12-21

### Fixed

- Riders already attached when they enter view now retain their master ID. A passenger joining a vehicle can see the driver even if the driver never changes seats.
- When combining meshes, the renderer starts another draw buffer if the new vertices would exceed the index range. Large models with mounted characters keep their geometry.
- `BuildTools/docs_metadata.py` now recognizes remote calls declared in native `.cppm` and `.ixx` modules and documents their `Bind_<Name>`, `Send_<Name>` and client-target `SendToObservers_<Name>` methods.

### Migration

- Rebuild and deploy client and server together. The compatibility marker in `Source/Common/Common.h` advances from `0 0 99` to `0 0 100`. In `NetMessage::AddCritter`, `Player::SendCritter` now writes the master's `ident_t` between the attached flag and the child count. Update any external decoders of that message to read this field even when the flag is false. The identifier is zero for an unattached critter. The old layout cannot decode the new packet. `CritterAttachments` keeps its layout. The client sets `AttachMaster` before `IsAttached` for both messages.
- No script, saved-data or model conversion is needed. The mesh split only affects runtime batching.
- Regenerate project remote-call catalogs with `BuildTools/docs_metadata.py --write` using server and client metadata from the same bake. For `native-cpp` records, both handler attribute fields are empty strings.

## 2026.1.242-dev - 2026-12-21

### Removed

- `Render.ModelDirectDraw` (`bool Render.ModelDirectDraw = false`, `setting.common.Render.ModelDirectDraw`, read-only, present since `2022.1.0.wip`): with `true`, map 3D models were drawn straight into the scene and its depth buffer instead of through their cached atlas frames. Every map model now renders as a cached atlas sprite, which is cut into strips and ground bands like any other atlas frame; the direct path posed, lit and placed the particles of a model a second way and could not be cut. A configuration that still names the key fails while the settings load with `SettingsException` `Map 3D models always render as cached atlas sprites, remove the setting` instead of becoming a custom setting.
- Native client API of the direct model path: the `ModelSprite::IsDirectDraw` and `ModelSprite::DrawInScene` overrides (a `ModelSprite` keeps the `Sprite` defaults: not a direct draw, no scene draw), `ModelInstance::PrepareSceneFrame`, `ModelInstance::DrawPreparedInScene`, `ModelInstance::DrawInScene`, the free function `ResolveModelParticleSceneBackground`, the trailing `ParticleSceneBackgroundProvider scene_background_provider` parameter of the `ModelManager` constructor and `ParticleSceneBackgroundState::Deferred`. The particles of a model get no scene background, so a distortion node attached to a model fails the particle closed, as it already did for an atlas model.
- AnimationViewer: the `Direct draw` toggle and its persisted `DirectDraw` preference. A 3D model is always shown as its cached atlas frame.

### Fixed

- A standing critter with a positive `Multihex` radius whose picture is an atlas frame, a 3D model frame included, is cut into vertical body strips. Each strip sorts with the row of the footprint hex nearest to the camera in its column, so the body no longer draws over the standing sprites beside its far side or under the ones its front hexes reach.
- A flattened 3D model draws in ground bands again, as in `2026.1.237-dev`, now through the sprite capability instead of a model cast in `SpriteManager::DrawSprites`: standing objects cover the parts of the model behind them, and the bands join without a light seam.
- A particle drawn directly into the scene as the picture of a flattened critter, a dynamic flat item or a standing item with sprite geometry is drawn once, in the part that holds its hex center, instead of once per band or strip.

### Changed

- Client rendering: `AtlasSprite::IsRegionDrawable` is `!IsDirectDraw()` by default, so a `ParticleSprite` in scene mode is cut neither into strips nor into bands and `ItemHexView::GetStrips` gives such an item no strips, while a `ModelSprite` is region-drawable like any atlas frame. `SpriteManager::DrawSprites` draws a sprite without a usable atlas region whole, once, in the part that holds the hex center on both axes (`MapSprite::IsClipXOrigin`, `MapSprite::IsClipYOrigin`).
- Client rendering: `AtlasSprite::GetSpanColors(left, right, colors)` returns the light colors at two picture columns, interpolated over the lighting span with the per-vertex rounding of a mesh frame; `ModelSprite` overrides it to span its lighting frame rather than its pose crop. Body strips and ground bands take their edge colors from it, so a picture cut into parts keeps the light of the whole picture; item strips keep the light of their own hexes.
- Client rendering: `MapSprite::SetBodyStrip(left, right, sortHex)` and `MapSprite::IsBodyStrip()` make a body strip. Its column range is measured from the sprite root and moves with it, its map-sprite hex (light, depth, entity hex queries, hiding) stays the critter hex, and only its sort key follows `sortHex`; `SetClipX`, `ResetClipX` and the sprite pool end it. `MapView::AddBodyStrips` builds the strips with `SpriteGeometryHelper::ComputeStrips`, which returns `SpriteGeometryStrips` by the column rule that bakes item strips.
- Client picking: `MapView::GetCrittersAtScreen` orders critters by the part drawn under the point, as `GetCritterAtScreen` does, so a body cut into strips or bands is ordered by the part drawn there.
- The `Critter.GetBoneSpriteMapAnchor` client method always projects through the atlas picture plane.

### Migration

- Base `2026.1.241-dev`; update `2026.1.242-dev`. `Render.ModelDirectDraw`: find every use with `rg -n 'ModelDirectDraw'` over the main configuration, sub-configurations, local-config caches, launch command lines (`--Render.ModelDirectDraw`), generators and AngelScript, Managed and native scripts. Delete each assignment; a script that read the setting drops the read and treats the value as `false`, and fails to compile until it does, because the generated settings surfaces no longer declare it. An assignment of `False` had the current behavior, so nothing else changes. With `True`, the models draw as atlas sprites: their pictures come from the cached frames at the native model scale and get the depth slope of standing sprites instead of per-pixel mesh depth, and a distortion node attached to a model fails its particle closed with the log line `distortion nodes need a scene background, which this draw target has none of`; move such an effect to a standalone particle with `DrawInScene`, which keeps the scene background. `Critter.GetBoneSpriteMapAnchor` then returns the bitmap point and plane of the atlas picture where it returned the physical bone point; a holder keeps applying its hex, `Offset` and `DepthOffset` unchanged. No replacement setting exists.
- Native code: a call to `ModelInstance::PrepareSceneFrame`, `DrawPreparedInScene` or `DrawInScene`, to `ResolveModelParticleSceneBackground`, a `ModelManager` constructed with a scene-background provider and a use of `ParticleSceneBackgroundState::Deferred` fail to compile. Draw a model through its `ModelSprite` with the `SpriteManager` sprite calls, or, below the sprite, through `ModelInstance::PoseSpriteFrame` and `DrawSpriteFrame` into the bound sprite render target; drop the provider argument; return `Unavailable` where a provider returned `Deferred`. Native code that called `DrawInScene` on a `ModelSprite` drew the model directly and now draws nothing; draw the sprite as an atlas sprite instead. A native `AtlasSprite` subclass that keeps the default `IsRegionDrawable` and returns true from `IsDirectDraw` is no longer region-drawable; override `IsRegionDrawable` only if such a frame really has an atlas picture to cut. A subclass whose lighting spans more than its picture overrides `GetSpanColors` as `ModelSprite` does.
- Ordered steps: remove the setting from configurations and scripts; reconfigure and regenerate the script API, Managed bindings and metadata; rebuild Client, Server, Mapper, Baker, native extensions and unit tests; rebake and deploy server and client resources from one bake; repackage. Roll back binaries, configurations and resources together.
- Persisted data: none. No entity property, `MigrationRule` operation, stored document or save conversion is introduced; `Multihex`, sprite and model resources keep their meaning.
- Compatibility: the manual `MigrationRule Version` marker stays `0.0.99`. No network message, serialization, resource schema, updater format or client runtime host ABI (`3`) changes. The removed setting is hashed by codegen into `FO_COMPATIBILITY_VERSION`, so clients, servers and resources built before and after this change reject each other; deploy matching binaries and resources together.
- Acceptance: a configuration that still assigns `Render.ModelDirectDraw` fails at settings load, before gameplay; a project without it keeps its results except the intended cuts of standing multihex critters and flattened models; a standing multihex critter is drawn in body strips and a flattened model in ground bands that sort with the standing sprites of their rows. Native unit tests cover the strip geometry, body strips, ground bands, span colors, picking, the settings refusal and model particle posing; a visible client check of a multihex critter and a corpse beside walls and other critters is a separate gate.

## 2026.1.241-dev - 2026-12-21

### Changed

- Revert the ground-band drawing of flattened atlas model sprites published in `2026.1.237-dev` (`93384c8ae1`) for rework: `SpriteManager::DrawSprites` recognized an atlas `ModelSprite` through `ModelSprites.h` and a cast instead of a sprite capability. Such a model is drawn whole again, once, by the band that holds its hex center. The other changes of `2026.1.237-dev` stay. The client sources, tests, documentation and exception-safety rows of this path are again those of `2026.1.236-dev`.

### Migration

- Baseline `a7377f3e63` (`2026.1.240-dev`) to `2026.1.241-dev`. Rebuild clients and Mapper: standing objects no longer cover the parts of a flattened atlas model behind them. `ModelSprite::GetCropColors`, public in `2026.1.237-dev`, is removed; native code outside the Engine that called it draws the model through `FillData`. No script, content, network or saved data changes are required.

## 2026.1.240-dev - 2026-12-21

### Fixed

- Native scripting compiles as a unity build again: `NativeScriptManifest.cpp` and `NativeScriptValues.cpp` each defined a file-local `IsScriptRefType`, which collided once both files joined one unity translation unit (`FO_UNITY_BUILD=ON`, as the project CI builds). The predicate is now the single exported `IsNativeScriptFieldRefType` in `NativeScriptManifest.h`.

### Migration

- No migration: the renamed predicate is internal to the native scripting backend.

## 2026.1.239-dev - 2026-12-21

### Changed

- CI: each `unit-tests-sanitizers` leg of `validate.yml` prints a `[heartbeat]` line every minute with the runner's memory and disk use and the newest unit-test log line. The thread-sanitizer leg has repeatedly lost its runner during the test run with only `The runner has received a shutdown signal`, which discards the file log; the heartbeat keeps the last resource state and test progress in the job log.

### Fixed

- The `map-transition` mechanics recipe lists `script.property.Item.TriggerPolicy` among its manifest symbols (`Examples/MechanicsSandbox/recipes.json`), so `mechanics_recipes.py --check` accepts the page citation of that property again. `Map::VerifyTrigger` is formatted as `format-source` requires.

### Migration

- The sanitizer heartbeat in the Engine's own CI workflow, the recipe manifest symbol and the formatting of `Map::VerifyTrigger` need no project migration.

## 2026.1.238-dev - 2026-12-21

### Added

- Server items can select `TriggerPolicy` (`TriggerPolicyType`) for movement across a trigger. The default `GroupBoundary` keeps connected identical items together. `ItemBoundary` tracks individual items. `EachStep` sends one arrival per step touching a group at the destination, including steps within one mesh.

### Migration

- Rebuild binaries and scripts and rebake resources together. The new server property and enum change generated metadata and advance the compatibility marker from `0 0 98` to `0 0 99`. Existing maps, prototypes and saved items default to `GroupBoundary` without data conversion. Callback signatures and existing entry and exit behavior are unchanged unless a different policy is selected.

## 2026.1.237-dev - 2026-12-20

### Added

- Optional Native scripting backend under `FO_NATIVE_SCRIPTING` (default `OFF`), a third script backend beside AngelScript and Managed C#, built on the Managed model: project C++20 modules compile into one library per role, which the engine loads and verifies instead of containing the scripts. `Source/Scripting/Native/` holds the C boundary (`Sdk/NativeScriptAbi.h`), the library-side SDK (`Sdk/NativeScriptSdk.h`, standard library only), the manifest, the host, the value codec, the backend (`ScriptSystemBackend::NATIVE_BACKEND_INDEX`) and the loader. Server, Client and Mapper start their library after the other backends; the baker loads its Baker library for the rest of a bake.
- `NativeScriptBaker` (`Source/Tools/NativeScriptBaker.*`, baker name `NativeScript`, order 3) generates the `NativeApi` module of each role from the baked metadata, script declarations included, together with an entry unit and a CMake project. It builds the `*.cppm` and `*.ixx` modules of its pack, in whatever folders they lie, into `NativeScripts/NativeScripts-<role>/<Pack>.<Role>.<Target>.<dll|so|dylib>` resources, `<Target>` being the `<Platform>-<Arch>` of the baker build as packages name it, such as `Windows-win64` or `Linux-x64`. Each role library compiles its modules with `SERVER`, `CLIENT`, `MAPPER` or `BAKER` defined to 1, and a module joins every role whose macro leaves its initializer line active: an unconditional initializer joins Server, Client and Mapper, and the Baker library takes only an initializer under a condition naming `BAKER`. The generated project resolves module and SDK paths against `FO_NATIVE_SCRIPT_SOURCE_DIR`, by default the root of the baked project, and names a shared library after `FO_NATIVE_SCRIPT_TARGET`, derived from the compiler target unless given, so a build of the moved project on another host produces the library of that host. The libraries compile at the warning level of the engine build, and any warning fails the build, as it does for Managed scripts. The `NativeScript` settings group (`CMake`, `ConfigureArgs`, `BuildConfig`, `GeneratedDir`, `SdkDir`) joins `BakingSettings`; codegen records the toolchain of the engine build as `FO_NATIVE_SCRIPT_CMAKE_*` and `FO_NATIVE_SCRIPT_CXX_COMPILER`, substituting Ninja for a generator that cannot build C++ modules, such as Unix Makefiles or NMake Makefiles.
- A library is accepted only for the ABI version, `FO_COMPATIBILITY_VERSION`, role, manifest hash and bake (`FONativeScriptModuleInfo::MetadataVersion`) of the engine that loads it. `FO_NATIVE_SCRIPT_ABI_VERSION` joins the compatibility version hash. The metadata of each runtime target records in its `NativeScript` section that the bake built a library for the role of that target; such a role fails to start without its library, and a build without the backend refuses these resources.
- `ModuleContext::AddInitFunc(name, priority, fn)` adds a module initializer through the `AddInitFunc` host function of `FO_NATIVE_SCRIPT_ABI_VERSION` 4. It runs with the module initializers of the other backends in ascending priority, where the Managed `Initialize` with its `[ModuleInit]` methods takes 0, and the host accepts it only while the library initializes.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 5 shortens the hot paths of the boundary. A scalar property the manifest marks plain (`NativeScriptManifestProperty::PlainSize`: numbers, `bool`, enums, `hstring` and names of prototypes and fixed types) crosses `GetPlainProperty` and `SetPlainProperty` as its stored bytes, and the generated accessors take that path. Remote calls go by their manifest identifier (`NativeScriptManifestRemoteCall::Id`) instead of a name hash; the SDK helpers that send, bind and loop them back become protected members the generated `ModuleContext` calls. A function made by `MakeScriptFunc` lives while a `ScriptFunc` copy of it does and returns through `ReleaseScriptFunc` with the last copy, while an engine that keeps it holds a share from `NativeScriptFuncRegistry`; one made by `MakeGlobalScriptFunc` stays registered until shutdown. The values of an ordinary call stay in inline storage on both sides, and `data_writer` takes the size it reserves, `BUF_RESERVE_SIZE` by default.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 6 reaches prototypes, fixed types and holder entries. The manifest lists fixed types after the entity types (`NativeScriptManifestEntity::Id`, `IsFixedType`) with read-only properties and adds `NativeScriptManifestHolderEntry`. `GetProto` and `GetProtos` find prototypes and fixed-type entries by name, ordered by name; `GetInnerEntities`, `GetInnerEntity` and the server-only `CreateInnerEntity` reach inner entities. The generated global entity gets `GetProto<Type>`, `CheckProto<Type>` and `GetProto<Type>s` for custom entity types and `Get<Fixed>`, `Check<Fixed>` and `Get<Fixed>s` for fixed types, and a holder gets `Has<Entry>s`, `Get<Entry>s`, `Get<Entry>(id)` and, on the server, `Add<Entry>`. A property is writable only when it is mutable, as in Managed: core properties such as `<Entry>Ids` and `CustomHolderId` lose their generated setters.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 8 carries mutable event arguments across the boundary. The manifest keeps events with mutable arguments, and the generated event types spell them as non-const references. An event callback result holds the int32 chain result when the handler has one, then the mutable arguments, which the host writes into the variables of the firing code; `FireEvent` takes a sink for the mutable arguments as the handlers left them, and `Fire` of a library reads them back into its referenced variables.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 9 carries objects of engine RefTypes. The manifest adds `NativeScriptManifestRefType` and RefType methods (`NativeScriptManifestMethod::OnRefType`); the host adds `AddRefObjectRef`, `ReleaseRefObjectRef`, `CreateRefObject` and `CallRefObjectMethod` with the opaque `FONativeRefObject` handle. The generated API gets a class derived from `NativeApi::RefObject` for each RefType, with `Get<Field>`/`Set<Field>` field accessors and `ModuleContext::Create<Type>()` for a RefType with a factory, so engine methods, events and script functions that take a RefType such as `TimeEventContext` or `MovingContext` reach libraries. Containers, mutable arguments, properties, remote calls and library function results refuse RefType objects.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 10 carries values of script RefTypes with fields as copies: their fields in registrar order, each in the encoding of a property of its type. The manifest adds `NativeScriptManifest::ValueRefTypes`, and the generated API gets a struct with the fields, `==`, `EncodeValue` and `DecodeValue` for each, nested types first. Calls, events, script functions, properties and remote calls take such values alone, in arrays and in dictionaries; mutable arguments and library function results refuse them. The host re-encodes the arguments of a remote call carrying one between the library encoding and the serialized raw data of the remote-call wire. The property value codec moves from `NativeScriptHost.cpp` into `NativeScriptPropertyCodec`, and `NativeScriptValueStorage` and `EncodeNativeScriptValue` take the `EngineMetadata` that resolves hashes and enum names.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 11 passes the audience of an outbound remote call to `SendRemoteCall` (`FO_NATIVE_REMOTE_CALL_OWNER` or `FO_NATIVE_REMOTE_CALL_OBSERVERS`). A server module gets `SendToObservers_<Name>(critter, args...)` for every client call beside `Send_<Name>`, the native counterpart of `ObserversClientCall`. A client library checks an inbound call that declares limits with `ValidateInboundRemoteCallData` before its handler decodes the payload, as the decoders of the other backends do; `ClientDataValidation` moves from `Source/Server/` to `Source/Common/` for it.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 7 adds property callbacks. `SetPropertyGetter`, `AddPropertySetter` and `AddPropertyPostSetter` join the engine getter, setters and post-setters of a manifest property while the library initializes; a getter needs a virtual property without one, and an engine property accepts post-setters only. The generated `<Owner>Props::<Property>` aliases of `Detail::PropertyTag` name a property for `ModuleContext::SetPropertyGetter<Prop>`, `AddPropertySetter<Prop>` and `AddPropertyPostSetter<Prop>`, and the manifest hash covers whether a property is virtual or an engine one.
- Library events, script functions and inbound remote calls run through `BaseEngine::RunScriptContext()` under a `Script` trace zone, and `NativeScript.OverrunReportTime` reports their execution and entity-lock wait overruns as the AngelScript and Managed settings of that name do. A failing native inbound handler goes to `BaseEngine::ReportRemoteCallHandlerFault()`. Settings reach a library read-only, a typed getter parsing its text once per engine, and `ModuleContext::GetModuleState<T>()` keeps one state object per engine.
- The generated `NativeApi` names every member of its manifest or fails the bake. A property accessor whose name an entity identity query, a method or an event of its class already uses takes the `Property` suffix, so engine methods such as `Critter::SetDir()` keep their names; a component marker reads as `Has<Component>()`. `Entity::GetName()` returns the engine name through the `GetEntityName` host function of `FO_NATIVE_SCRIPT_ABI_VERSION` 3, and the reference plumbing of entity wrappers moves to `Detail::EntityAccess`, freeing names such as `GetHandle()` and `GetHost()` for generated members. The engine vector and time types carry the arithmetic of their engine counterparts, `ToTimespan()` and `ToDuration()` convert to and from `std::chrono`, and `std::hash` covers `HString` and entity wrappers.
- `FO_NATIVE_SCRIPTING_STATIC_ROLES` (`Client` forced on Web, iOS and Android) links the role libraries of the generated project named by `FO_NATIVE_SCRIPTS_GENERATED_DIR` into the applications of each listed role (`Client`, `Server`, `Mapper`), one role per executable; every other role of the process loads its library from the resources. BuildTools configures a Linux build with Ninja Multi-Config when its environment sets `FO_NATIVE_SCRIPTING_STATIC_ROLES`. A generated Linux library links with `-Bsymbolic`, so it never runs the module initializers that an executable linking another role exports. Applications compile `Source/Applications/NativeScriptLinkedLibrary.cpp`, whose `GetLinkedNativeScriptLibrary` the engine passes to `InitNativeScripting`. A generated project without modules for a role has no library of it, and that role runs no native scripts. Both options are part of the documented CMake project interface. A named directory without a generated project fails the configuration. A linking binary records its role in `<target>.native-scripts`, and `package.py` leaves the baked library of that role out of the package and out of the client payloads. The text of `Common` and `Client` modules joins the metadata version, so the handshake marks a client whose linked library comes from another bake than the server metadata as outdated (`IsNativeScriptLibraryOutdated`).
- With the backend compiled in, the Metadata baker reads the script tags of `.cppm` and `.ixx` sources like those of `.fos` and `.cs` (`ResourceExtensions::Cppm`, `ResourceExtensions::Ixx`), and generated Managed projects define `NATIVE_SCRIPTING`.
- `BaseEngine::RemoteCallHandlerMode` (`Strict`, `Fallback`, `OverrideFallback`) replaces the `replace` flag of `SetRemoteCallHandler`; both script backends register their inbound remote-call handlers as fallbacks, so a native library can claim one, while a second authoritative claim fails. A remote call declared in a native module takes its handler from the library of the receiving role: `NativeScriptBackend::Start` refuses a Server or Client library that leaves such an inbound call without a handler, and the Managed backend refuses a `[ServerRemoteCall]` or `[ClientRemoteCall]` method for it, which would never run. `ResourceExtensions::IsNativeScriptModule()` names the native module sources for the Metadata and Native bakers.
- `RunBakerCommand` (`Baker.h`) runs a tool command of a baker with its output in the log; the Managed and Native bakers share it.
- `Test_NativeScripting.cpp` covers the manifest, the generator, the SDK against the host in-process, the refusal of incompatible libraries and of a library that leaves the remote call of its module unbound. `buildtools.py validate` gains the `native-scripting-server` and `native-scripting-client` targets, configured with `FO_NATIVE_SCRIPTING=ON`.
- BuildTools builds the native script libraries of a package target other than the bake host from the generated project of that bake: `buildtools.py native-scripts-export` copies the generated sources without their build tree (by default the project the baker writes: `NativeScript.GeneratedDir`, else that of the toolset build), `native-scripts-build <platform>` compiles the runtime role libraries for `linux`, `win64`, `win32`, `win64-win7` or `win32-win7` with the toolchain of that platform and checks the Windows 7 imports of a `-win7` library, and `native-scripts-install` copies them into the baked output and lists them in `Resources.usage.json`. The logic lives in `BuildTools/native_script_libraries.py`, covered by `tests/test_native_script_libraries.py`.
- The baker writes the inputs key of each role, `<Role>/NativeScriptInputs.txt` (`MakeNativeScriptRoleInputs`): a hash of the generated API and entry, the module texts by module name and the SDK texts by file name, with line endings normalized and without paths or the toolchain. `native-scripts-build` stages it beside each library as `<library>.inputs`, and `native-scripts-install` leaves it out of the baked output. `NativeScript.PrebuiltDir` names a directory in that layout: a stale role whose library there has the key of the bake takes it instead of building, so a host without the C++ toolchain bakes with libraries built elsewhere from the same sources.
- `native-scripts-build --sanitizer address|undefined` builds the libraries for a server built with that sanitizer, in a build tree of its own; Windows takes `address` only. `--baker` also builds the Baker library for a baker that takes staged libraries, and `native-scripts-install` leaves it out of the baked output.
- `ServerEngine::Hooks` (`ServerHooks`, `Source/Server/ServerHooks.*`) holds the gameplay rules the server asks on hot paths: `CheckCritterVisibility`, `CheckItemVisibility`, `CheckViewMapCritterVisibility` and `CheckViewMapItemVisibility`, each with at most one owner, set while the server initializes and sealed before the module initializers run. An unowned hook admits every subject in full. `FO_NATIVE_SCRIPT_ABI_VERSION` 12 lets a Server library own them: the host adds `SetHook` with the hook catalog `FO_NATIVE_HOOK_*` (`GetNativeScriptHooks()`), typed call arguments (`FONativeHookArgs`) and an integer result, and the generated `ModuleContext::Set<Name>Hook(fn)` claims a hook while the library initializes. The engine lends the entities of a call without a reference. A hook runs read-only: the host refuses writes, entity creation, events, remote calls, script functions and methods not exported `ReadOnly`. `///@ ExportMethod ReadOnly` (`MethodDesc::ReadOnly`) marks such queries; `Critter.IsMoving` carries it, and the new `Map.TraceShootableLine(fromHex, toHex, preBlockHex)` traces the shootable line. `NativeApi::Geometry` gives the distance and direction angles of the engine grid, plain value types such as `mpos` read as their bytes, and the generator asserts their size against the engine layout. `GetPlainProperties` and `NativeApi::ReadProperties<Props...>(entity)` read several plain properties of one entity in one host call; inside a hook, reads of the lent entities skip the access check the engine already made.

### Changed

- `buildtools.py format-source` applies the `fix_fos_nullable_suffix` repair to `.cs` files as well, so a format pass no longer tears `?` off a nullable C# type; a ternary whose condition is a literal (`null ? a : b`) is left alone.
- Packaging leaves the `-baker` resource directories out of Server and Client packages.
- BuildTools configures Web and Android with Ninja Multi-Config on Linux as on Windows, because a statically linked native script library needs C++ modules; the Linux `web-packages` and `android-packages` host features install `ninja-build`. Android configuration names the `clang-scan-deps` of the NDK as `CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS`: CMake would otherwise prefer a versioned host `clang-scan-deps` on `PATH`, which cannot read the precompiled headers of the NDK compiler.
- The Scripting runtime page documents the Native backend and its library contract.
- An outdated Web client asks the player to reload the page instead of updating through an app store.
- Packaging keeps only the native script library of each package target in its resource packs and fails when a role with baked libraries has none for that target; Web, Android and iOS packages take none. The generic client packs of a server package leave the libraries out, each `PlatformBinaries/<target>/` payload of the script pack carries the library of its target, and `-expect-client-runtime` requires that payload. Client libraries ship stripped like the client binaries, a Windows one names its PDB without the build-machine path, and `ClientSymbols/NativeScripts/` of the server package keeps the unstripped client libraries with the PDBs that `symbolize_stack.py` resolves their frames with.
- The bake builds the library of a runtime role only for modules of the role or Common ones, and metadata records only the roles it built. A project with only Server modules builds no Client or Mapper library, so its clients load no library and its client packages need none.
- The generated native script project leaves symbols in every configuration, a PDB with MSVC and a GNU build id elsewhere, and the baker writes the PDB of a Windows client library to `NativeScripts/ClientSymbols-server/`.
- Migration Guard reads the `.cppm` and `.ixx` native script modules of `Metadata` packs as script sources, as `MetadataBaker` does.
- The Linux `common-packages` host feature installs `ninja-build`, which the native script baker needs whenever the configured generator cannot build C++ modules.
- Packaging runs `Packaging.CodeSigningHook` on a Windows client native script library before its resource pack seals the bytes, as on the other staged Windows binaries.
- Managed scripts create a dictionary or a dictionary of lists that the engine hands them through a delegate made once per key and value type, as they already did for lists, instead of a generic type construction and `Activator` on every dictionary property read.
- An engine build that links a role library compiles its native script modules from the checkout it configures: `CoreLibs` sets `FO_NATIVE_SCRIPT_SOURCE_DIR` to the source directory of the build, so a project that `native-scripts-export` copied from a bake on another host links like one left beside its sources.

### Fixed

- A flattened 3D model rendered into the sprite atlas now draws in ground bands. Standing objects can cover the parts of the model behind them. Each band retains the lighting of the cropped frame. Direct scene draws and vertical strips of standing items keep their previous behavior.
- Property serialization and `Properties` read and write one- and two-byte enums by the signedness of their underlying type; a negative value of an `int8` or `int16` enum failed its cast to the unsigned type.
- The generated entry of a role library names its module context only when the role has modules, so MSVC no longer reports the unused context as warning C4100, which the warnings-as-errors build of the library rejected.
- `FindScriptFunc` of a native script library finds a script function without a result: the host looked every name up through the registry search that requires a result type, so a `void` signature never matched.

### Migration

- Rebuild clients and Mapper to pick up the rendering fix. No script, content, network or saved data changes are required. The model sprite uses the existing atlas frame and ground band boundaries.
- With the backend disabled the script-visible API, Managed ABI, resource schemas and saved data are unchanged. Every main config that initializes all Engine settings, as the shipped examples do, must add `NativeScript.OverrunReportTime`, `NativeScript.CMake`, `NativeScript.ConfigureArgs`, `NativeScript.BuildConfig = RelWithDebInfo`, `NativeScript.GeneratedDir`, `NativeScript.SdkDir = Engine/Source/Scripting/Native/Sdk` and `NativeScript.PrebuiltDir`: the config baker rejects a config that leaves them uninitialized with `Uninitialized server setting NativeScript.CMake`. The generated configs of `ContentShowcase`, `MechanicsSandbox`, `MinimalMultiplayer` and `PackagingMatrix` are regenerated with their `generate_config.py`. The compatibility version now hashes the native ABI version and the new settings group, so rebuild clients and servers together and rebake, as for any compatibility change.
- `METADATA_FILE_VERSION` is 8 for the `NativeScript` metadata section: rebake every resource set, as an engine refuses an older pack with a rebake verdict.
- Linux hosts run `prepare-host-workspace` with `common-packages` again: the group changed its version to install `ninja-build`.
- A project whose native script modules declare persistent identifiers updates its Migration Guard manifest with `--update-manifest`, since those declarations now join it.
- Native callers of `BaseEngine::SetRemoteCallHandler(name, handler, replace)` pass `RemoteCallHandlerMode::OverrideFallback` where they passed `replace = true`.
- A `///@ RemoteCall` in a native module takes the per-argument limits of every other declaration, and a `Server` call bounds every level of its arguments. The generated `Send_<Name>` sends with the owner audience and the server `SendToObservers_<Name>` with the observer audience, which, as for `ObserversClientCall`, must carry only what every observer may learn. A library built against an older ABI fails to load with `Native script library uses another ABI version`, so rebake to rebuild it.
- To enable the backend, set `FO_NATIVE_SCRIPTING=ON`, add the module folders to the inputs of the Metadata pack and list the `NativeScript` baker in a pack over the same folders; a build without the backend skips that baker, so it can share the pack of the Managed baker. A module `<Stem>.cppm` declares `export module <Name>;`, imports `NativeApi` and exports `void <Stem>Init(NativeApi::ModuleContext&)` on one line, under `#if SERVER`, `#if CLIENT`, `#if MAPPER` or `#if BAKER` to pick its roles. The baker builds the libraries with CMake 3.28 or newer and a toolchain that scans named modules: MSVC with a Visual Studio generator, GCC 14 or newer with Ninja, or Clang with Ninja; a Ninja build with MSVC runs the baker in its developer environment or names `NativeScript.ConfigureArgs`. A baker configured with a Makefile generator builds the libraries with Ninja, so its host needs Ninja on `PATH`; configuration fails without it.
- Web, iOS and Android clients link their library statically: bake on a desktop host, then configure the client with `FO_NATIVE_SCRIPTS_GENERATED_DIR` pointing at the generated project.
- Linux hosts that build Web or Android through BuildTools need Ninja. The `web-packages` and `android-packages` groups changed their version, so the next `prepare-host-workspace` run with either feature installs `ninja-build`; BuildTools resets a build directory configured with Unix Makefiles on its own.
- The `CheckCritterVisibilityHook`, `CheckItemVisibilityHook`, `CheckViewMapCritterVisibilityHook` and `CheckViewMapItemVisibilityHook` engine hooks are removed, and codegen rejects them. Move each rule into `ServerInitHook` as `server->Hooks.SetCritterVisibility(owner, fn)` and its siblings, where `fn` takes the arguments of the old hook without the server, or into a Server native script module as `ctx.Set<Name>Hook(fn)`. A project that relies on all four rules checks `server->Hooks.HasAllVisibilityHooks()` in `ServerInitHook`, since an unowned hook admits everything. Native script libraries rebuild for ABI 12.

## 2026.1.236-dev - 2026-12-20

### Fixed

- Agent host: `AgentHost.h` compiles again under Clang thread-safety analysis. The `CountLiveConnectionsLocked()` declaration added in 2026.1.234-dev placed its `FO_TSA_REQUIRES(_locker)` capability after a trailing return type, where Clang parses the attribute immediately and does not yet see the `_locker` member, so every Clang build that includes the header failed with `use of undeclared identifier '_locker'`. The declaration now uses a leading return type like the other locked helpers; behavior is unchanged.
- Repository: compiled Python bytecode (`*.pyc`) is ignored by Git.

### Migration

- No project migration is required: no API, setting, protocol or data format changes. Projects pinned to 2026.1.234-dev or 2026.1.235-dev that build with Clang must update to compile.

## 2026.1.235-dev - 2026-12-20

### Fixed

- On Windows, Mono now lets a thread run briefly when its context cannot be read, then suspends it again before scanning its stack. This lets a thread move past an unreadable suspension point. Persistent failures still stop the process after five seconds to protect the managed heap.
- Rebuilding Mono from source now preserves per-framework output directories when the parent build sets `ArtifactsPath`.

### Migration

- Rebuild Windows binaries with the updated Mono runtime. The new cache marker triggers a source rebuild. Replace prebuilt Windows runtimes before linking. No script, save or protocol changes are required.

## 2026.1.234-dev - 2026-12-19

### Fixed

- Agent host: a connection closed by its peer frees its `Agent.MaxConnections` slot at once. Previously it held the slot until the accept loop next reaped finished connections, so a client that closed one connection and opened the next immediately, such as a gateway issuing short reads, was refused with `-32002` `Too many agent connections` while fewer connections than the limit were open. At the limit the host now waits up to 500 ms for a closing connection before refusing; `status.connections` counts open connections only.

### Migration

- No project migration is required: settings, protocol messages and error codes are unchanged. Clients that retried `Too many agent connections` after a reconnect may drop that retry.

## 2026.1.233-dev - 2026-12-19

### Added

- Server scripts can call `Critter.LeaveOffMapGroup()` to give an off-map member a group of its own. Cover the entire source group. A lone member stays put. A split fires `OnOffMapCritterOut` without a new map entry and removes former peers from the departing client's view.

### Migration

- No existing call or saved data changes. Regenerate the script bindings and rebuild the server before using the new method. Projects that track trips separately must register the new trip after the split.

## 2026.1.232-dev - 2026-12-18

### Added

- Agent host: `resources/read` accepts `afterSeq` and `waitMs` (at most 60000 ms), waits for a newer resource version and reports `timedOut`; `initialize` reports `capabilities.resourceWait`.
- Agent host: setting `Agent.MaxRunningOperations` (default 32) limits running main-loop and worker operations (`-32002`); `AgentHost::CancelOperation` and `Game.AgentCancelOperation` end an operation as `cancelled`.
- Managed agent tools: `AgentToolCall.CancellationToken`, `ThrowIfCancelRequested()` and `WaitUntilAsync(condition, timeoutMs, progressMessage)` for tools that complete on an observed effect on the client, mapper and server; `[AgentTool]` is documented and tested in the mapper assembly.
- Managed agent tools: `AgentToolCall.CreateDetached(dryRun, reason)` runs a tool method in-process without a host operation, for gameplay tests and tools that compose other tools; `RequestCancel()` cancels such a call, and every call keeps its last `Progress` and `ProgressMessage`.
- `BakingContext::ReportDiagnostic(file, line, severity, code, text)` gives native and project bakers structured diagnostics: a `diagnostic` agent event, report counts and `Diagnostics.Errors`/`Diagnostics.Warnings` in the baking report.
- `BakingContext::ReportStep(step)` names a long step of a baker for the batch application that runs it, through the new `Step` callback of `BakingContextOptions`; a context without one ignores the step. `BatchAppAgent::ReportProgress` publishes `baker.progress` for a batch application without a `MasterBaker`.
- Text baking rules: `RawTextSource.Context` gives a raw text binder the context of the baker reading the file, so the binder reports a content finding at the entry with `BakingContext::ReportDiagnostic`.
- The server drains script overruns at every sync point, publishes `server.script_overrun` and keeps the latest 16 in `server.status` as `recentScriptOverruns`; the log keeps reporting them through the aggregated overrun lines.
- Agent MCP gateway: concurrent request handling with `notifications/cancelled` and `notifications/progress`; `timeoutMs` on generated application tools and `fo_call`; `read_resource` waits for a newer version when the host advertises `resourceWait`.
- Agent MCP gateway project modules: `ToolContext` time limits, cancellation and progress (`deadline`, `raise_if_cancelled`, `report_progress`), `start_operation`/`await_operation`, owned project commands with captured output (`run_command`), named per-endpoint event cursors (`next_events`), `wait_resource`, per-tool `timeout_ms`, call observers for session journals with tool annotations, `set_app_tool_namer` for rule-based application tool names and `registry.project_root`; `agent_mcp.runner` progress callbacks and cancel on timeout; `AgentClient.capabilities`.
- Mapper agent host: `mapper.export {path}` (scope `develop`) writes the shown map's text, normalized as a save writes it, to a relative path with a map file extension under `Common.UserWritablePath`, without changing the map's file, name or unsaved state. Mapper scripts read a property's text form with `Game.GetEntityProperty(entity, propName)`, the counterpart of `Game.SetEntityProperty`, and the hidden-sprite view with `Game.IsMapperHiddenSpritesVisible()`.
- Agent MCP gateway: `fo_launch` accepts `selectEndpoint` with an application role, such as `client`, and selects the first launched endpoint of that role instead of the first endpoint; a client scenario recipe sets it so that host tools offered by the server and its clients reach the client by default.

### Changed

- Agent MCP gateway: a recipe launch keeps the recipe's `subConfigs` and applies the call's `subConfigs` after them, as it already merged `settings` by key; previously the call's list replaced the recipe's.
- Captures: `frontend.capture` fails under the null renderer instead of returning a blank image, and a headless server sets `Render.NullRenderer` for its embedded clients, which draw with it, so their scripts can tell that no frame exists. `Game.SaveScreenshot` and `Game.CaptureScreenshot` keep returning the blank target there, so game code that attaches a capture still runs.
- An operation whose peer requested cancellation ends as `cancelled` instead of `failed`; a managed tool whose result cannot be serialized now fails its operation instead of staying `running`.
- Gateway logs follow the native writable-root rule (`Common.UserWritablePath`); `stop_process` returns `finalLog`; the gateway CLI writes UTF-8 to stderr.
- `FOENTRY002` treats `[AgentTool]` as a registered attribute, so an agent tool method must be declared `internal`, like the other methods the engine finds by reflection.

### Fixed

- Agent diagnostics parsing strips every leading log tag, so file paths no longer keep the time prefix when log tags are enabled.
- GeometryViewer `viewer.select` reads `dir` as a map direction index, bounded in its schema by the map's direction count, and selects the prototype at that direction. It used to pass the index on as degrees, so every index selected the angle nearest to 0 degrees.
- The animation, particle and geometry viewers mark their preview target with the renderer's orientation (`RenderTexture::FlippedHeight`) and present it by that flag. `frontend.capture` of a viewer on a bottom-up renderer such as OpenGL used to return the preview upside down.
- Agent MCP runner: `wait_ready` keeps its `endpoint not ready` error when the gateway dies during the readiness diagnosis. A broken pipe or a torn JSON line from the gateway used to replace that error; the diagnosis now reports `process list unavailable` with the error type.
- Agent MCP gateway `run_command` sets `PYTHONUTF8=1` and `PYTHONIOENCODING=utf-8` for the command unless `env` gives them. A Python child on Windows used to write redirected output in the locale code page, so the UTF-8 `output` tail garbled non-ASCII text.
- Agent MCP gateway `wait_ready {processId}` first waits, within its `timeoutMs`, for the endpoints the launch has not published yet and lists the ones never published in `missingEndpoints`. A process whose start outlasted the `launch` wait, such as a viewer prebaking its resources, used to fail with `no endpoints to wait for`.
- `frontend.input` to an embedded client makes its window the active one (`Application::FindChildWindow` finds the child window behind a window interface). An embedded client that was not the active window used to fire `OnInputLost` on the next frame, so a text field lost the focus a click had given it and typed text went nowhere.
- ManagedScriptBaker records its stages in the run report as `baker.progress`: `metadata` and `scripts` for each pack, then `compile Server`, `compile Client` and `compile Mapper` for each target it rebuilds. Its report used to carry no progress, so a client following a script compilation of several minutes saw no stage.
- The `smart-pointer-ast` native audit no longer reports compiler-generated declarations as new raw pointers: the field that keeps `this` in a lambda capturing it and the function-pointer conversion of a captureless lambda used to fail `--diff-base` for every such lambda a change added.

### Migration

- Main configs that list the `Agent` group explicitly add `Agent.MaxRunningOperations`; the shipped examples list it with the default `32`.
- A gateway project module that waited on host progress or cancellation through its own polling can use the `ToolContext` time limit, cancellation and progress API instead; existing module code keeps working.

## 2026.1.231-dev - 2026-12-18

### Added

- `Common.ReportedErrorDialog` (`bool`, default `true`) lets a running interactive application suppress the system dialog for non-fatal reports while preserving logging and exception callbacks. With the default, the dialog still requires `AppInitFlags::ShowMessageOnException`. Fatal and startup reports keep the existing policy (flag enabled or unpackaged application). Unattended processes and direct calls to `Application::ShowErrorMessage` are unaffected.

### Migration

- Projects require no data or API migration. Every main config that lists the `Common` settings, as the shipped examples do, must add `Common.ReportedErrorDialog` after `Common.FatalOnReportedError`: the config baker rejects a config that leaves an exported setting uninitialized with `Uninitialized server setting Common.ReportedErrorDialog`. The default keeps the dialog for every application; a client that must not stop on a recovered error sets `Common.ReportedErrorDialog = False` in its shipped profile. The setting name enters the generated compatibility version, so a client built before this change is refused as outdated and takes the new build through the updater; the manual compatibility marker in `Common.h` does not change.

## 2026.1.230-dev - 2026-12-17

### Changed

- Script overrun log lines are aggregated per entry. The first overrun of an entry is still written at once as `Script execution overrun` / `Script lock wait overrun`; its repeats are counted and written as one `Script overrun repeats: <entry> (repeats: <n> in <window>, execution overruns: <n>, lock wait overruns: <n>, execution: <max>, lock wait: <max>, total: <max>)` line when their window closes. A window starts at one minute and doubles after each summary of an entry that keeps overrunning, up to fifteen minutes, and a window without repeats returns the entry to immediate reporting. `BaseEngine::ReportScriptOverrun(entry, execution, lockWait, total, reportTime)` owns the log line for both script backends and `BaseEngine::FlushScriptOverrunLog()` advances the windows from `FrameAdvance`. The `OnScriptOverrun` buffer and event are unchanged.
- A server remote-call handler that throws is logged with the handler's stack trace after the `Remote call '<name>' handler failed for caller '<caller>': <exception>` error line.
- A periodic time event whose callback throws is logged as the warning `Time event <name> stopped due to exception (entity type <type> id <ident>, repeat period <period>)`; the event is still removed.
- `Disconnected player <name> <ident> (reason <reason>, host <ip>:<port>)` carries the player id, the disconnect reason and the connection address.
- Client map loading names the map: `Start load map <pid> <ident>` and `Map loaded <pid> <ident>`.
- `Connected client ... has outdated compatibility version ...` is written at warning level; `Critical database failure` and `Database is not in valid state ...` at error level.

### Migration

- A tool that counts overrun occurrences by log lines now sees the first occurrence and one summary line per window; add the `repeats:` value of `Script overrun repeats` lines to keep occurrence counts. A parser that expects the player name to end the `Disconnected player` line must ignore the appended parenthesised fields.

## 2026.1.229-dev - 2026-12-17

### Fixed

- The Xcode build produces the LibreSSL archives. `libcrypto.a`, `libssl.a` and `libtls.a` are assembled only from object-library inputs, and the Xcode generator archives a static library only when its target compiles a source of its own, so a macOS server application (`LF_ServerDaemon`) failed to link with missing `ThirdParty/LibreSSL/{crypto,ssl,tls}/Release/lib*.a`. With the Xcode generator `BuildTools/cmake/stages/ThirdParty.cmake` now gives each of the three targets a one-line anchor source in the build directory. Other generators are unchanged.

### Migration

- No project migration is required. Only the Xcode project generated for macOS and iOS server-library builds changes; nothing is written outside the build directory.

## 2026.1.228-dev - 2026-12-17

### Fixed

- The unit-test runner gives each run its own per-user data root. `BuildTools/cmake/RunTestExecutable.cmake` points `XDG_DATA_HOME` at `<build-dir>/Testing/UserData` for the test executable, so the `<name>.Tests` settings stores (for example `GeometryViewer.Tests`) are no longer shared between concurrent test runs of one user on one host. Before, two sanitizer jobs on a self-hosted machine both rewrote `~/.local/share/<product>/GeometryViewer.Tests`, and `GeometryViewerKeepsItsViewAndLastSelectionInTheSettingsStore` failed in either of them when its saved view was overwritten between save and restore. Windows keeps its registry store, which this change does not isolate.

### Migration

- No project migration is required. The change affects only how `RunUnitTests` starts the test executable; nothing is written outside the build directory, and data left in the old per-user test store stays unused.

## 2026.1.227-dev - 2026-12-17

### Fixed

- The documentation tests expect the current inventory sizes: 2641 explicit contract symbols in the Engine model (`BuildTools/tests/test_docs_api.py`), 5557 generated descriptions in total and 2644 in the `api` domain (`BuildTools/tests/test_docs_description_translations.py`). The adaptive UDP resend replaced one setting with two and added their descriptions, so the documentation validation failed on the old counts. Tests only; no engine behavior changes.

### Migration

- No project migration is required. Only the documentation tests changed.

## 2026.1.226-dev - 2026-12-16

### Changed

- The reliable UDP channel waits for a resend as long as the measured link needs instead of a fixed 150 ms. `UdpOrderedChannel` takes a round-trip sample from each acknowledgement that retires a packet sent once, skips resent packets (Karn's rule) and smooths the samples as in RFC 6298. A packet is resent after the smoothed round trip plus four variations, but at least `Network.UdpResendMargin` beyond the smoothed round trip and no later than `Network.UdpMaxResendTimeout`; every further resend of the same packet doubles its wait up to that cap, and the first wait before any sample is one second within the same bounds. Before, a link whose queue held the 64 KiB send window longer than 150 ms got every queued packet resent each 150 ms, and the copies kept the queue full. In the unit model of a 10 KB/s link with a 32-packet window, a 20 KB transfer took 33 times as many packets and 40.8 s instead of 2.0 s. `Network.UdpResendTimeout` is removed. Native: `UdpTransportOptions::ResendMargin` and `UdpTransportOptions::MaxResendTimeout` replace `ResendTimeout`, `UdpOrderedChannel::HandleIncomingPayload()` takes the arrival time, and `ValidateUdpTransportOptions()` rejects a margin that is not positive or exceeds the cap with `NetworkUdpException`; the UDP server checks the bounds before it listens.

### Migration

- **Introducing version and scope.** The adaptive UDP resend lands in the version that replaces this entry's `Current` heading, on top of `2026.1.225-dev`. It affects the common `UdpOrderedChannel`, `UdpTransportOptions` and `ValidateUdpTransportOptions()` (`Source/Common/NetworkUdp.h`), the UDP server (`Source/Server/NetworkServer-UdpSockets.cpp`) and the UDP client (`Source/Client/NetworkClient-UdpSockets.cpp`) on every platform that uses UDP, and the common settings `Network.UdpResendMargin` and `Network.UdpMaxResendTimeout`, which replace `Network.UdpResendTimeout`. TCP, WebSockets and the interthread transport, the UDP handshake, the packet format and `UDP_PACKET_VERSION` 2, and the other UDP settings are unchanged.
- **`Network.UdpResendTimeout`.** Old meaning: an `int32` number of milliseconds, default `150` (values below `1` counted as `1`), that every unacknowledged packet waited before each resend. New meaning: `Network.UdpResendMargin` (`int32`, milliseconds, default `150`) is the least wait beyond the smoothed round trip, and `Network.UdpMaxResendTimeout` (`int32`, milliseconds, default `5000`) caps every wait, including the doubled waits of a packet resent again and the one-second wait before the first sample. The unit, reliable ordering, the send window, `Network.UdpRedundancy` and the acknowledgement format keep their meaning. Equal values of the two settings pin every wait to that value, which is the old fixed timer.
- **Detection.** A main config that initializes every exported setting, as the shipped examples do, fails the config bake with `Uninitialized server setting Network.UdpResendMargin`, the same line for `Network.UdpMaxResendTimeout` and the matching `Uninitialized client setting` lines. A leftover `Network.UdpResendTimeout` only appears in the bake log as `Unknown setting`, and native or script code that reads `Settings.Network.UdpResendTimeout` no longer compiles. A margin that is not positive or exceeds the cap stops the server start with `NetworkUdpException` (`UDP resend margin must be positive and not exceed the maximum resend timeout`); a client reports the same exception and connects over TCP instead. Search the main config, profiles, sub-configs, launcher command lines and scripts for `UdpResendTimeout` to prove that nothing else uses it.
- **Steps.** In every config, profile, sub-config and command line that sets `Network.UdpResendTimeout = <value>`, write `Network.UdpResendMargin = <value>` and add `Network.UdpMaxResendTimeout = 5000`; a main config that kept the default writes `Network.UdpResendMargin = 150` and `Network.UdpMaxResendTimeout = 5000`, like the four example configs. To keep the old fixed timer, set both to the old value. Native code that builds `UdpTransportOptions` sets `ResendMargin` and `MaxResendTimeout` instead of `ResendTimeout` and passes the arrival time to `UdpOrderedChannel::HandleIncomingPayload()`. Rebuild the server and every client, then rebake the configs and resources so server and clients share the new compatibility version.
- **Data, network and rollback.** No persisted data, `MigrationRule`, Managed ABI identity, updater protocol or resource format changes. The setting names enter the generated compatibility version, so a client built before this change is refused as outdated and takes the new build through the updater; the manual compatibility marker in `Common.h` is unchanged, because the UDP wire format did not change. Rolling back the Engine needs `Network.UdpResendTimeout` back in the configs in place of the two new settings.
- **Acceptance.** `NetworkUdp::AdaptiveResend` checks the timeout after the first sample, the margin over a steady and a fast round trip, Karn's rule, the per-packet doubling up to the cap, the rejection of invalid bounds, and a bottleneck transfer that sends each packet once while equal bounds resend the queue. `NetworkUdp::OrderedChannel` covers the one-second wait before the first sample, and the UDP client and server integration tests run over the new settings.

## 2026.1.225-dev - 2026-12-16

### Fixed

- The server sizes each updater response from how fast the previous one reached the client, so that a response drains within a quarter of `ServerNetwork.ClientPingTime`. Before, every response took the whole `Network.UpdateFileMaxPortionSize`; on a link that delivered less than one such response per ping interval, the server's ping waited behind it and the server dropped the downloading client with `PingTimeout`. The first response of a connection probes the link with 16 KiB (`ServerConnection::UPDATE_PORTION_PROBE_SIZE`), and the size limit stays between that size and `Network.UpdateFileMaxPortionSize`. Native: `ServerConnection::TakeUpdatePortionSize()`.

### Migration

- No project migration is required. Wire messages and settings are unchanged, and a client already asks for the rest of a range after a shorter response, so installed clients download through an updated server without a client update. `Network.UpdateFileMaxPortionSize` stays the upper bound of a response; on a fast link responses reach it after a few requests.

## 2026.1.224-dev - 2026-12-16

### Fixed

- During a budgeted map arrival the client now answers pings and processes ping replies even behind deferred gameplay messages. A load spanning several ping intervals no longer loses the connection while the client continues to pump the network.

### Migration

- No project migration is required. Wire frames, timeout settings and the order of game messages are unchanged.

## 2026.1.223-dev - 2026-12-16

### Fixed

- A `Client.Language` saved in the local config (`LocalSettings.focfg`) is applied only when `Baking.BakeLanguages` declares it. Before, the client took any saved code without a check, so a code the build no longer carries (for example one renamed in the project) started the client with no texts at all. The client now logs `Saved language '<code>' is not baked, using '<code>'` and falls back to the first `Baking.BakeLanguages` language. A `--Client.Language` command-line value still overrides the local config and is not checked.

### Migration

- No project migration is required: a saved language the build bakes is applied as before. A project that renames or retires a language code still rewrites the saved code in its own startup hook to keep the player's choice; without it the player gets the first `Baking.BakeLanguages` language.

## 2026.1.222-dev - 2026-12-16

### Added

- Client setting `View.DepartedMapRetainTime` (milliseconds, default `0`). When positive, a map change keeps the map being left as the departed map instead of destroying it: its entities go on moving along their received paths and playing animations, its camera stays where the player last saw it, `OnScreenScroll` is not raised for it, and the chosen critter on it starts the ordinary fade-out. The engine destroys it once the retain time has elapsed after `PlaceToGameComplete`, at the next map change, on disconnect and at shutdown.
- Client `Game.HasDepartedMap`, `Game.DepartedMap`, `Game.ReleaseDepartedMap()`, `Map.IsDeparted()` and `Critter.IsOnDepartedMap()`. A handler tells the departed map and its critters from the current ones even when both share an entity ID, and a script draws the departed map with `Map.DrawMap()` for a live transition and may end the retention early; the map is destroyed before its next processing, outside any script call. Native: `ClientEngine::GetDepartedMap()`, `ClientEngine::ReleaseDepartedMap()`, `MapView::MarkDeparted()` and `MapView::IsDeparted()`.
- Client setting `View.MapArrivalFrameBudget` (milliseconds per frame, default `0`). When positive, the client creates an arriving map's static items and dispatches the messages up to its `PlaceToGameComplete` under that per-frame deadline, or for as long as the rest of a slower frame took, so a long map load spreads over several frames while the departed map and the interface keep animating. Messages after the map change wait until the map holds all its static items, and `OnMapLoad` fires once it does. Native: `MapView::StartStaticDataLoading()`, `MapView::ContinueStaticDataLoading()`, `MapView::IsStaticDataLoading()` and `ClientConnection::SetInboundDeadline()`.
- Documentation: the client runtime guide describes the [departed map](../explanation/runtime/client.md#departed-map) and the [map arrival budget](../explanation/runtime/client.md#map-arrival-budget).

### Changed

- `ClientEngine::CleanupSpriteCache()` trims `CritterFramesCache` only while neither a current nor a departed map is alive, because map critter views borrow their frames from it.
- `MapView::LoadStaticData()` is replaced by `StartStaticDataLoading()` and `ContinueStaticDataLoading()`. `Net_OnLoadMap` now reads the custom entities of the location and the map before the static items are created, and `OnMapLoad` fires after the static items in every case.

### Fixed

- A walk that ends on the departed map no longer reports its arrival to the server. When the chosen critter was moving as it left a map for the global map, the end of that walk on the retained map raised `No current map` in `ClientEngine::Net_SendMoveFinished`; after a move to another map it named the departed critter on the new map.

### Migration

- No content, script or saved data change is required: with the default `View.DepartedMapRetainTime = 0` a map change destroys the map at once as before. A project that enables retention reviews its handlers of map render events, critter animation events and map entity callbacks, which now also run for the departed map and its critters while `Game.CurMap` is the new map; the departed copy of the chosen critter has the same entity ID as the new chosen critter.
- Native code that called `MapView::LoadStaticData()` calls `StartStaticDataLoading()` and then `ContinueStaticDataLoading(std::nullopt)`. A project that enables `View.MapArrivalFrameBudget` reviews its per-frame handlers for `Game.CurMap` without a chosen critter and with part of its static items between `OnPreLoadMap` and `OnMapLoad`.

## 2026.1.221-dev - 2026-12-15

### Fixed

- The server agent progress test waits until the script has reported its progress, because an operation turns running slightly before the report and the check failed on a slow runner. The batch agent test declares an empty resource pack, because a build with AngelScript debug output reads the pack list before the first stage.

### Migration

- No project, content or saved data change is required.

## 2026.1.220-dev - 2026-12-15

### Fixed

- The agent interface sources of `2026.1.218-dev` follow the repository formatting, so the formatting check passes.
- JSON values built from another JSON value are declared with empty braces and assigned. A braced initialiser made a one-element array on Clang 20 and later, so `app.info` and the agent tool tests failed there. The managed build-tool probes stub `AgentTools`, and the viewer settings test guard also clears `ListWidth`.

### Migration

- No project, content or saved data change is required.

## 2026.1.219-dev - 2026-12-15

### Fixed

- `AgentHost::RegisterTool` registers a tool without an input schema on every compiler. The default schema is an empty object that receives its `type` key; the previous brace initialisation produced an array on libstdc++ and rejected `app.info`.
- The retired Russian route page `Examples/AiControlSample/README.ru.md` is removed, because its rendered language could not match the route locale and failed the rendered documentation check.

### Migration

- No project, content or saved data change is required.

## 2026.1.218-dev - 2026-12-13

### Added

- Agent interface for every opted-in application role ([ADR-0007](../contributing/decisions/0007-agent-interface-for-engine-applications.md)). The Engine-owned agent host (`Source/Common/AgentHost.h/.cpp`, class `AgentHost`) speaks the FOnline Agent Protocol `fonline-agent/1`: NDJSON JSON-RPC 2.0 over loopback TCP with the `initialize` handshake, `ping`, `status`, `tools/list`, `tools/call`, `operations/get`, `operations/cancel`, `resources/list`, `resources/read` and `events/read`. Tools declare one scope (`observe`, `control`, `develop`, `operate`) and an execution context (`Immediate`, `MainLoop`, `Worker`); calls become operations with progress, cancellation and completion events; `develop` and `operate` calls are audited before they run, `operate` calls need a reason and are rate limited per token label (`-32006`), and a native call policy (`AgentHost::SetCallPolicy`, type `AgentCallPolicy`) may refuse any call with a reason (`-32003`) before it is audited or runs. Built-in tools are `app.info`, `app.status` and `app.log` (the latest 256 log lines) on every host; `app.settings` (current values, `Server.DbStorage` and secret-looking names masked) and the destructive `app.quit` with `dryRun` on every application host, `control` on clients, the mapper and the viewers (not embedded clients) and `operate` on the server, left out when the build cap lacks that scope; `frontend.capture` (PNG of the scene render target, or of the preview target in the viewers, inline or under `Common.UserWritablePath`), `frontend.window` and `frontend.window_set` on client, mapper and viewer hosts; `client.state` on client and mapper hosts and `frontend.input` (ordered mouse, wheel, key and text events through `ClientEngine::ProcessInputEvent`) on client hosts; `mapper.maps`, `mapper.open`, `mapper.select`, `mapper.place`, `mapper.delete` and `mapper.save` on the mapper; `viewer.state` and `viewer.select` on the animation, particle and geometry viewers; `baker.status` and `baker.cancel` on the Baker; and `server.status`, `server.players`, `server.maps` and `server.entity` on the server. The canonical contract is `BuildTools/AgentProtocol.json`, generated into the [Agent Protocol reference](agent-protocol/index.md) by `BuildTools/docs_agent_protocol.py`. Guides: [Agent Protocol](../how-to/agent-protocol.md), [Embed the Agent Host in Engine Applications](../how-to/project/agent-host.md) and [Connect AI Clients with the Agent MCP Gateway](../how-to/project/agent-mcp.md).
- CMake option `FO_AGENT_INTERFACE_ROLES` (string, default empty) with space- or semicolon-separated `Role[:scopes]` entries over `Client`, `Server`, `Mapper`, `Viewers` and `Baker`. It sets `FO_HAVE_AGENT_INTERFACE`, `FO_HAVE_AGENT_<ROLE>` and `FO_AGENT_<ROLE>_SCOPES` (observe `1`, control `2`, develop `4`, operate `8`; `observe` is always added) on Windows, Linux and macOS and links the new `AgentLib` into the listed client, server and baker libraries. `Mapper` and `Viewers` require `Client`; an unknown role or scope, or a role listed twice, aborts configuration. `Baker` covers the Baker, ASCompiler and ManagedScriptBaker.
- Settings group `Agent` in the client and server setting sets: `Agent.Enabled`, `Agent.Host`, `Agent.Port`, `Agent.PortStride`, `Agent.EmbeddedIndex` (read only), `Agent.EndpointDir`, `Agent.Tokens`, `Agent.Scopes`, `Agent.AuditFile`, `Agent.AuditEveryCall`, `Agent.OperateCallsPerMinute`, `Agent.MaxConnections`, `Agent.MaxQueuedOperations`, `Agent.MaxEvents` and `Agent.ReportFile`.
- Client and server script methods `Game.AgentAvailable`, `Game.AgentRegisterTool`, `Game.AgentRegisterResource`, `Game.AgentPublishResource`, `Game.AgentPushEvent`, `Game.AgentReportProgress`, `Game.AgentCompleteOperation`, `Game.AgentFailOperation`, `Game.AgentIsCancelRequested`, `Game.AgentGetCallInfo`, `Game.AgentSetReady` and `Game.AgentGetStatus` (`Client_Game_Agent*` and `Server_Game_Agent*`).
- Server agent host: `ServerEngine::GetAgentHost()`, created in the constructor, started in `InitDoneJob`, stopped in `Shutdown` before `OnFinish` and released after it. Main-loop calls run in a worker pool job of the new `WorkerJobType::Agent`, which the pool never holds, so agents keep working while the simulation is paused. `server.status` returns `sessionState`, `simulationPaused` and stats sampled once a second; `server.players`, `server.maps` and `server.entity` read players without connection addresses, maps with their counts, and one entity's non-default text properties with values of properties named like `Common.SecretSettingTokens` masked, taking each entity's cover in the agent job.
- Client agent host: `ClientEngine::GetAgentHost()`, created before the client modules initialize, started after them, dispatched once per frame before `OnLoop`, and released after `OnFinish`. The mapper creates its host with the `Mapper` role and dispatches main-loop calls in `MapperEngine::MapperMainLoop` before `OnLoop`. The animation, particle and geometry viewers construct their engine with the new `ClientAgentRole::Viewer`, so their scripts see no host, and start a `Viewers` host through `ClientEngine::StartViewerAgentHost` once the viewer exists; each frame dispatches main-loop calls before drawing. Without the `Viewers` role they throw `AgentInterfaceException` (`Agent.Enabled is set, but this build does not compile the agent interface into the viewers role`) at startup when `Agent.Enabled` is set. Server applications give each embedded client a one-based `Agent.EmbeddedIndex`; a fixed `Agent.Port` is offset by `Agent.EmbeddedIndex * Agent.PortStride`.
- Managed C# declarative tools in CoreScripts (`Source/Scripting/Managed/CoreScripts/AgentTools.cs`): `AgentToolAttribute` and `AgentToolScope` turn a static method of a role assembly into a tool whose input schema comes from its parameters, `AgentToolArgAttribute` describes and narrows one argument, an `AgentToolCall` parameter receives the call, the return value is serialized with camelCase member names, and `AgentToolException` fails the operation as an expected outcome. `Initializator.Initialize` validates the declarations before the module initializers and registers them after them when `Game.AgentAvailable` is `true`; a wrong declaration stops initialization with `InvalidOperationException`. See [Declare tools with attributes in Managed C#](../how-to/project/agent-host.md#declare-tools-with-attributes-in-managed-c).
- `RegisterAgentAppTools` (`AgentHost.h`) registers `app.settings` and `app.quit` on an application host; `GlobalSettings::IsSecretSettingName` is public and `GlobalSettings::CollectSettingTexts` returns every setting as text with secret values masked; `ClientEngine::CaptureScreen` returns the last complete frame, averaged down to a maximum side, and backs `Game.SaveScreenshot` and `Game.CaptureScreenshot`; `ClientEngine::CaptureTexture` does the same for any render texture.
- Batch applications of the `Baker` role ([guide](../how-to/project/agent-host.md#batch-applications)): with `Agent.ReportFile` set, the Baker, ASCompiler and ManagedScriptBaker write a run report in JSON lines (a `report` header, `event` lines shaped like host events, one `result` line with `status` `succeeded`, `failed` or `cancelled`, diagnostic counts and a summary), flushed line by line; compiler lines of the form `file(line[,column]): error|warning [code]: text` become `diagnostic` events. The Baker with `Agent.Enabled` serves a live host with `baker.status`, `baker.cancel` (destructive, `dryRun`) and the `baker.progress` and `baker.finished` events. A build without the `Baker` role throws `AgentInterfaceException` when either setting asks for it. New native API: `AgentReport`, `ParseAgentDiagnostic` and `MakeAgentLogEvent` (`AgentHost.h`), `BatchAppAgent` (`Source/Tools/BatchAppAgent.h`), and `MasterBaker::SetProgressCallback` with `MasterBakerProgress`, `MasterBaker::RequestCancel` and `MasterBaker::GetFailureMessage`. The gateway adds `fo_report` for run reports and the standard launch role `baker`.
- Release guard `BuildTools/agent_release_guard.py`: `config --cmake-cache <file> --allow <roles|none>` refuses a configuration whose `FO_AGENT_INTERFACE_ROLES` exceeds the allowed roles and scopes, and `binaries <paths> --expect <roles|none>` refuses packaged binaries whose agent build marker differs from the expected roles, or any host in a shipping client; paths without any binary fail as well. Every binary that links the host carries the marker `FONLINE-AGENT-INTERFACE roles=<Role>=<mask>+...;`, which the host identity also reports as `buildMarker`. See [Keep the host out of shipping clients](../how-to/project/agent-host.md#keep-the-host-out-of-shipping-clients).
- `AgentInterfaceException`, declared in every build, and `tcp_server::local_port()`, which reports the bound port, including the system-chosen one after listening on port `0`.
- `BuildTools/agent_client.py` (reference client), `BuildTools/agent_mcp` (MCP gateway that generates one MCP tool per application tool and launches every application role), `Examples/AgentSample` (project-neutral sample host and smoke), the `agent-protocol` contract-diff domain, and their tests.
- [ADR-0007](../contributing/decisions/0007-agent-interface-for-engine-applications.md) records the decision.

### Changed

- The server image reader (`Game.LoadImage`, `ServerImage.GetSize`, `ServerImage.GetColor`) is documented in [Read baked images on the server](../how-to/content/image-format.md#read-baked-images-on-the-server); its behavior is unchanged.
- The `Common.FatalOnReportedError` description names agent-driven runs instead of AI-control runs; the setting is unchanged.
- The native-codegen `ApiContract` inventory goes from `SymbolCount=2603` to `2633` with a new `InventorySha256` (24 agent script methods and 15 `Agent.*` settings added, 9 AiControl script methods removed).
- `MasterBaker` is no longer move-constructible, because it holds its cancellation flag; construct it in place.

### Fixed

- The WebSocket server refuses a handshake whose client did not request the `binary` subprotocol. `NetworkServer_WebSockets::OnValidate` selects the subprotocol through the `error_code` overload and returns `false` with a warning naming the client address, so the client receives an HTTP 400 response and `OnFail` reports the rejected handshake. Before, the throwing overload raised `Selected subprotocol was not requested by the client` out of `_server.run()`, and `Run()` restarted the whole io loop through `report_and_continue` for each such client, without the client address in the log. Clients that request `binary` are accepted as before. The compatibility marker is unchanged: a conforming client behaves the same.

### Removed

- The AiControl client listener and protocol: CMake option `FO_AI_CONTROL`, compile definition `FO_HAVE_AI_CONTROL`, `Source/Client/AiControlListener.h/.cpp` (`AiControlListener`, `AiControlListenerConfig`, `AiControlCommand`, `AiControlCommandResult`, `AiControlCommandHandler`, `AiControlException`), `ClientEngine::GetAiControl()`, the client script methods `Game.AiControlAvailable`, `Game.AiControlStart`, `Game.AiControlStop`, `Game.AiControlIsRunning`, `Game.AiControlPullCommand`, `Game.AiControlSetObservation`, `Game.AiControlPushEvent`, `Game.AiControlCompleteCommand` and `Game.AiControlGetStatus`, and the unit tests `AiControlListener*`.
- The AiControl tooling: `BuildTools/ai_control_client.py`, `BuildTools/ai_control_mcp`, `BuildTools/AiControlProtocol.json`, `BuildTools/docs_ai_control_protocol.py`, `Docs/generated/ai-control-protocol.json`, the `ai-control-protocol` contract-diff domain, and the runnable files of `Examples/AiControlSample`. The old documentation routes remain as legacy pointers.

### Migration

The records below apply to every project that used anything introduced with the AiControl listener in `2026.1.133-dev` or later, from that version up to this one. They replace the surface in one step: nothing keeps the old names, and every old use fails at configuration, compilation, baking or connection. No network compatibility marker changes (`FO_COMPATIBILITY_VERSION` is unchanged), no persisted data changes and no `MigrationRule` is needed, and no resource format changes; the metadata of every role changes, so rebuild all roles and rebake all resources and configs from one revision. A project that never used AiControl only has to declare the `Agent` settings group (record 5) and rebuild.

- **1. CMake option `FO_AI_CONTROL` and define `FO_HAVE_AI_CONTROL` → `FO_AGENT_INTERFACE_ROLES` and the role defines.**
  - Old: `FO_AI_CONTROL` (`BOOL`, default `OFF`) compiled the listener into Windows, Linux and macOS client and Mapper builds and set `FO_HAVE_AI_CONTROL=1`. New: `FO_AGENT_INTERFACE_ROLES` lists the roles; `FO_AI_CONTROL=ON` corresponds to `Client Mapper` with all scopes, and `OFF` to an empty value. Shipping clients still carry nothing: leave `Client` out of their value. The server and other roles are new choices, not a translation of the old option.
  - Before: `SetOption(FO_AI_CONTROL ${PROJECT_AI_CONTROL})`. After: `if(PROJECT_AGENT_INTERFACE)` + `SetOption(FO_AGENT_INTERFACE_ROLES "Client Mapper Server")` + `endif()`, or a project string option passed through. Native guards change from `#if FO_HAVE_AI_CONTROL` to `#if FO_HAVE_AGENT_CLIENT` (or `FO_HAVE_AGENT_SERVER`, `FO_HAVE_AGENT_MAPPER`).
  - Detection: `git grep -nE "FO_AI_CONTROL|FO_HAVE_AI_CONTROL"` over CMake files, presets, CI workflows and native sources. `SetOption` and `SetOptionValues` stop configuration with `SetOption: FO_AI_CONTROL was removed. List the roles that carry the agent host in FO_AGENT_INTERFACE_ROLES as Role[:scopes] entries, for example Client; leave Client out of shipping clients` (or the `SetOptionValues:` form). Do not list `Viewers` or `Baker` to replace anything: `Viewers` adds a host only to the viewers, and `Baker` only adds the batch run reports and the Baker host. A `-DFO_AI_CONTROL=ON` cache entry is not refused; CMake only lists it under `Manually-specified variables were not used by the project`. `#if FO_HAVE_AI_CONTROL` compiles silently as false because an undefined macro is `0`, so the grep is the only detection for it.
- **2. Native listener API → `AgentHost`.**
  - Old: `ClientEngine::GetAiControl()` returned the `AiControlListener`; `RegisterCommandHandler(type, handler)` with `AiControlCommand` slots (`TargetId`, `ItemId`, `AuxId`, `X`, `Y`, `ScreenX`, `ScreenY`, `IntArg`, `StringArg`, `Append`, `ParamsJson`) and `AiControlCommandResult {Success, Message}`; the empty type was a fallback; handlers ran once per frame before `OnLoop`. New: `ClientEngine::GetAgentHost()` or `ServerEngine::GetAgentHost()` returns `nptr<AgentHost>`, null while `Agent.Enabled` is off. Each command type becomes one tool: `AgentToolDesc` (name, title, description, group, JSON input schema, one scope, execution, flags) plus `AgentToolHandler` that receives `AgentCall` (`OperationId`, `ToolName`, `ArgumentsJson`, `ActorJson`, `Reason`, `TokenLabel`, `DryRun`) and returns `optional<AgentToolResult>` (`Success`, `ResultJson`, `Error`); an empty result keeps the operation running until `CompleteOperation`. There is no fallback tool: an unknown tool name is rejected by the host with `-32004` (`Tool not found: <name>`). `MainLoop` tools keep the old per-frame timing before `OnLoop`. `AiControlException` becomes `AgentInterfaceException`. The [agent host guide](../how-to/project/agent-host.md#register-tools-natively) has the complete `ClientInitHook` example.
  - Detection: `git grep -nE "AiControl(Listener|ListenerConfig|Command|CommandResult|CommandHandler|Exception)|GetAiControl\(|AiControlListener\.h"` over `SourceExt/` and other native code. The compiler stops at the missing header `AiControlListener.h` or at the missing member `GetAiControl` (MSVC `C1083`/`C2039`, Clang `file not found`/`no member named 'GetAiControl'`).
- **3. Client script methods `Game.AiControl*` → `Game.Agent*`.**
  - `Game.AiControlAvailable` → `Game.AgentAvailable` (now `true` only when the role is compiled in and `Agent.Enabled` started the host, not merely when compiled). `Game.AiControlStart(host, port, token, maxQueuedCommands, maxEvents)` and `Game.AiControlStop()` → removed; the Engine starts and stops the host from the `Agent.*` settings (record 5). `Game.AiControlIsRunning()` → `Game.AgentAvailable`. `Game.AiControlSetObservation(json)` → `Game.AgentRegisterResource(uri, descriptorJson)` once, then `Game.AgentPublishResource(uri, json)` with the complete document. `Game.AiControlPushEvent(json)` → `Game.AgentPushEvent(topic, dataJson)` with an explicit dotted topic. `Game.AiControlPullCommand(...)` and `Game.AiControlCompleteCommand(commandSeq, success, message)` → one `Game.AgentRegisterTool(name, descriptorJson, handler)` per command type, whose `handler(uint64 operationId, string argumentsJson)` ends the call with `Game.AgentCompleteOperation(operationId, resultJson)` or `Game.AgentFailOperation(operationId, error)`. `Game.AiControlGetStatus()` → `Game.AgentGetStatus()`.
  - Invariants: handlers still run on the client loop thread between script calls; observations and events are still JSON objects; every accepted command or call still ends exactly once. Changed: command slots are no longer decoded, so a tool declares its arguments in `inputSchema`, and the host validates them before the handler runs; the old `uint32` command sequence becomes a `uint64` operation id.
  - The server role gains the same methods (`Server_Game_Agent*`).
  - Detection: `git grep -nE "Game\.AiControl[A-Za-z]+"` over AngelScript and Managed C# scripts. AngelScript compilation stops with `No matching symbol '<name>'` or `'<name>' is not a member of '<type>'`; Managed C# with `CS0117` (`'Game' does not contain a definition for 'AiControlStart'`). The [agent host guide](../how-to/project/agent-host.md#register-tools-from-scripts) has a complete script tool.
- **4. AiControl line protocol → `fonline-agent/1`.**
  - Old methods → new: `auth` → `initialize` with `protocolVersion` `fonline-agent/1`, requested `scopes` and the secret in `params.token` (once per connection); `ping` → `ping`; `status` → `status` or the `app.status` tool; `observe` → `resources/read` of the project resource that replaced the observation; `events` → `events/read` with a sequence cursor, topic filters and `waitMs`; `act` → `tools/call` of the project tool that replaced the command type, followed by `operations/get` or `operation.*` events. `command_completed` events → operation results and `operation.completed`; `runtime_exception` events → `app.log`. The default port `43011` is gone: `Agent.Port = 0` selects a free port reported in the endpoint file of `Agent.EndpointDir`. There are no aliases: an old client gets JSON-RPC errors because `initialize` must come first.
  - Detection: `git grep -nE "\"method\"\s*:\s*\"(auth|observe|act)\"|43011|FONLINE_AI_TOKEN"` over project tooling and tests. Generated wire details: [Agent Protocol methods](agent-protocol/methods.md).
- **5. Project `AiControl.*` settings → the Engine `Agent` group.**
  - Projects declared their own settings (`///@ Setting` with names such as `AiControl.Enabled`, `Host`, `Port`, `PortStride`, `Token`, `MaxQueuedCommands`, `MaxEvents`, `ObservationInterval`) and passed them to `Game.AiControlStart`. Map them to `Agent.Enabled`, `Agent.Host`, `Agent.Port`, `Agent.PortStride`, `Agent.Tokens` (`label:scope,scope:secret`; keep the secret in `$TARGET_ENV{NAME}` or `$TARGET_FILE{path}`), `Agent.MaxQueuedOperations` and `Agent.MaxEvents`; the observation interval remains a project choice of when to call `Game.AgentPublishResource`. Then delete the project declarations and their config keys.
  - Every main config that lists settings must declare the whole group, with these defaults unless the project chooses others:

    ```ini
    Agent.Enabled = False
    Agent.Host = 127.0.0.1
    Agent.Port = 0
    Agent.PortStride = 1
    Agent.EmbeddedIndex = 0
    Agent.EndpointDir =
    Agent.Tokens =
    Agent.Scopes = observe control develop operate
    Agent.AuditFile =
    Agent.AuditEveryCall = False
    Agent.OperateCallsPerMinute = 30
    Agent.MaxConnections = 4
    Agent.MaxQueuedOperations = 64
    Agent.MaxEvents = 2048
    Agent.ReportFile =
    ```

  - Detection: the config baker logs `Uninitialized server setting Agent.<Name>` and `Uninitialized client setting Agent.<Name>` for every missing key and fails with `Main config baking error`. Leftover keys of a deleted project setting are logged as `Unknown setting AiControl.<Name> = <value>`; find them with `git grep -nE "^\s*AiControl\." -- "*.fomain"`.
- **6. Embedded-client agent ports move into the Engine.**
  - Old: a project `ClientStartupSettingsHook` computed a port per embedded client (for example a base port plus the client index) for `Game.AiControlStart`. New: the server sets the one-based `Agent.EmbeddedIndex` before the hook, and a fixed `Agent.Port` is offset by `Agent.EmbeddedIndex * Agent.PortStride`; with `Agent.Port = 0` each host writes `client-<pid>-<index>.json`. Delete the project port arithmetic; the hook must not write `Agent.EmbeddedIndex`. Keep `Agent.Enabled` off in the settings of the animation, particle and geometry viewers, which refuse it at startup. The settings and auth identity that the hook sets for other purposes are unaffected.
  - Detection: review `ClientStartupSettingsHook` for port calculations from `client_index`.
- **7. BuildTools and sample renames.**
  - `BuildTools/ai_control_client.py` → `BuildTools/agent_client.py`: commands `ping`, `status`, `observe`, `events`, `act` → `ping`, `status`, `read <uri>`, `events`, `call <tool> --arguments <json>`, plus `endpoints`, `info`, `tools`, `operation`, `cancel` and `resources`; the token variable is `FONLINE_AGENT_TOKEN` (`--token-env` stays).
  - `BuildTools/ai_control_mcp` → `BuildTools/agent_mcp`: run `python3 Engine/BuildTools/agent_mcp --project-root . ...`; project modules import `agent_mcp.registry` and `agent_mcp.schemas` instead of `ai_control_mcp.*`; `context.observe`/`context.act` become `context.read_resource`/`context.call`/`context.call_result`; application tools are generated from each host, and profiles, readiness and launch recipes are registry calls. See the [gateway guide](../how-to/project/agent-mcp.md#project-modules).
  - `BuildTools/AiControlProtocol.json` → `BuildTools/AgentProtocol.json`; `BuildTools/docs_ai_control_protocol.py` → `BuildTools/docs_agent_protocol.py`; `Docs/generated/ai-control-protocol.json` → `Docs/generated/agent-protocol.json`; reference pages under `Docs/en/reference/agent-protocol/`; contract-diff domain `ai-control-protocol` → `agent-protocol`; `Examples/AiControlSample` → `Examples/AgentSample` (`agent_sample.py`, `run_smoke.py`, `validate.py`).
  - Detection: `git grep -nE "ai_control_client|ai_control_mcp|AiControlProtocol\.json|docs_ai_control_protocol|ai-control-protocol|AiControlSample"` over project tools, tasks and CI. Python fails with `No such file or directory` or `ModuleNotFoundError: No module named 'ai_control_mcp'`.
- **8. Order and acceptance.** Update the CMake value (record 1), regenerate and rebuild every role, port native code (record 2) and scripts (record 3), declare the `Agent` group (record 5), rebake configs and resources, then move tooling (records 4 and 7). Accept when: a configure with `FO_AI_CONTROL` fails with the message above; the grep patterns find nothing; every role compiles and bakes; a development build answers `python BuildTools/agent_client.py --endpoint-dir <dir> call app.status` for each enabled role and each project tool; and a shipping client configuration without `Client` reports `Game.AgentAvailable == false`. Rollback is a full return to the previous Engine revision with its own configs and builds; mixed resource sets are not supported.
- No project, content or saved data change is required. A custom WebSocket client must list `binary` among its requested subprotocols.

## 2026.1.217-dev - 2026-12-12

### Changed

- Flattened critters and flattened dynamic items are drawn as ground bands. `MapView` cuts such a picture into one horizontal band per ground row of its current frame and sorts each band with the standing sprites of the row it covers, so the part of a corpse or of loot lying in front of a wall, a statue or an arch is no longer covered by the parts of that picture hanging over the rows in front of its hex, while a corpse that fell away from the camera still does not paint over the critters standing on the rows it covers. The new `DrawOrderType::GroundCritter` (`20`) and `GroundItem` (`21`) sort in the standing group before the upright items of their row, and loot lies over the corpse of its row. `MapView::DrawHexCritter` draws a flattened critter as `GroundCritter` bands instead of one `FlatCritter` sprite, and `MapSpriteList::GetItemDrawOrder` names `GroundItem` for a dynamic flat item, and `MapView::DrawHexItem` draws it, including its `DrawMultihexLines` and `DrawMultihexMesh` copies, as `GroundItem` bands. Every band keeps the origin hex, so the light, depth anchor, hiding and entity hex queries stay those of the whole picture. `MapSprite::SetGroundBand`, `GetClipY`, `GetClipMapY`, `IsClipYOrigin` and `GetGroundBandShifts` and `MapSpriteList::IsGroundBandDrawOrder` hold the band rule. `SpriteManager::DrawSprites` intersects the vertical clip with the horizontal one, writes a constant depth for a band, and draws a picture that cannot be cut once, through the band at the hex center. `MapView::GetItemAtScreen` honours the vertical clip, and `MapView::GetCritterAtScreen` compares a flattened critter through the band under the pointer. Static flat items, script `MapSpriteHolder` sprites and the values of the existing `DrawOrderType` entries are unchanged. The compatibility marker is unchanged: the order is client-only presentation.
- Documentation: the rendering guide describes [ground bands of flattened sprites](../explanation/rendering/index.md#ground-bands-of-flattened-sprites), and the item presentation and prototype format guides describe a dynamic `DrawFlatten` item as ground bands.
- The examples declare their prototype text packs. MinimalMultiplayer includes the public Items collection so the client can resolve Signal cache. The rendering redirect and the Russian temporary compatibility link now target the documented sections.

### Migration

- No content, script or saved data change is required. Review the visible order: a part of a corpse or of a dynamic flat item on a nearer screen row now paints over a standing sprite of a farther row whose picture hangs over it, as a standing sprite of that nearer row does. A fog layer added at `FlatCritter` or `FlatItemAfterLight` is drawn before the ground bands, so corpses and loot now paint over it; add it at a later order if it must cover them. Native code that compared the draw order of a critter or item map sprite with `FlatCritter` or `FlatItemAfterLight` now sees `GroundCritter` or `GroundItem`, and code that walks the map sprites of such an entity finds one sprite per band through `HexView::GetExtraMapSprites`.

- When updating an example configuration, declare Baking.ProtoTextPacks for the prototype types in use. Add Items to Baking.ClientTextCollections only if every entry is public. Rebake server and client resources together. No save or protocol migration is needed.

## 2026.1.216-dev - 2026-12-11

### Added

- Server `Critter.ObserversClientCall.<Name>(args...)` sends a `///@ RemoteCall Client` call to every observer of the critter: the players whose critters currently see it and the spectators of its map. The critter's own player is never an observer, members of its off-map group are not observers, and a critter without observers sends nothing. AngelScript registers it as `CritterObserversRemoteCaller`; Managed C# generates `ObserversClientCall => new RemoteCaller(this, true)` beside `PlayerClientCall`. Natively, `BaseEngine::SendRemoteCall` and `HandleOutboundRemoteCall` take a `RemoteCallAudience` (`Owner` or `Observers`, `Source/Common/Common.h`), the server delivers `Observers` through the new `Critter::Broadcast_RemoteCall`, and the observer audience without a critter caller throws `Observer remote call requires a critter caller`. The Engine does not filter the payload.
- Server `Item.IsPublic()` reports `Item::CanSendItem(true)`: the item is not hidden and lies on a map hex or in a critter slot whose `Critter.CritterSlotEnabled` and `Critter.CritterSlotSendData` entries are `true`. A project uses it to decide whether an observer payload may name an item.
- Client event `Game.OnCritterItemMoved(Critter cr, Item? item, CritterItemSlot fromSlot, CritterItemSlot toSlot, bool localCall)`. `Net_OnCritterMoveItem` fires it after applying a server-reported slot change, with `item` null when this client may not see the item, and then refreshes the critter view again; a public-inventory refresh does not fire it. `Critter.MoveItemLocally` fires it once for the moved item with `localCall` set, and with `toSlot` equal to `Outside` for a predicted drop while the item is still in the inventory.
- Client `Critter.FadeUp()` restarts a map critter's fade-in from full transparency; it does nothing for a critter outside the map view.
- Client `Map.GetCrittersAtScreenPos(ipos pos, int32 extraRange)` returns every visible map critter whose view rectangle, expanded by `extraRange`, contains the screen position, topmost first and including the chosen critter. A negative `extraRange` throws `Extra range arg is negative`. Native: `MapView::GetCrittersAtScreen` and `MapView::IsCritterHit`.
- Server native `MapManager::NextOffMapGroupRevision` draws off-map group revisions from one per-engine monotonic counter.
- Mounted riders: a model description declares `Seat <bone>` and `SeatIk <seat> <chain> <target>`, a rider body declares `IkChain <name> <start> <mid> <end>`, and client scripts call `Critter.MountCritter(rider, seatBone)` / `Critter.UnmountCritter(rider)` to draw an attached critter's own model on the seat in the same atlas frame and shadow. The rider keeps its animation, layers and callbacks; listed limbs are bent by ozz two-bone IK toward the seat targets. `Critter.IsMounted()` reports the state. The mount ends with the attachment.
- `SteerBone <bone> <axis> <max-degrees>` turns up to six bones about their own axis by a steering angle derived from the heading the model still has to turn; `Critter.GetSteerAngle()` reports it. `ModelAnimationRuntimePose` gains joint-space procedural rotations, `SolveTwoBoneIk` and a limit of eight procedural rotations.
- CMake option `FO_PERSISTENT_CRITTER_POSITION` (default `ON`). With `OFF` the server does not store critter `Hex`, `HexOffset`, `Elevation` and `Dir` in the database and ignores previously stored values on load, so critter movement no longer writes a database update on every step. The properties keep `Persistent`, so text and map loading is unchanged.
- Property flag `NoDataBase`: a `Persistent` property that database documents and post-setter writes skip while text and maps still carry it (`Property::IsDataBaseStored`). The `///@ ExportProperty` tag flag `CritterPosition` resolves to it from the `FO_PERSISTENT_CRITTER_POSITION` define at codegen.

### Changed

- The global map is a neutral off-map group. Script renames: `Critter.TransferToGlobal()` to `TransferOffMap()`, `TransferToGlobalWithGroup(Critter[] group)` to `TransferOffMapWithGroup(Critter[] group)`, `TransferToGlobalGroup(Critter globalCr)` to `TransferToOffMapGroup(Critter groupCr)`, `GetGlobalMapCritterIds(uint64& revision)` to `GetOffMapGroupIds(uint64& revision)`, `SendGlobalMapGroupInfo()` to `SendOffMapGroupInfo()`, and the server events `Game.OnGlobalMapCritterIn(Critter cr)` and `Game.OnGlobalMapCritterOut(Critter cr)` to `Game.OnOffMapCritterIn` and `Game.OnOffMapCritterOut`. Managed `Sync` renames: `WidenCritterWithGlobalMapGroup` to `WidenCritterWithOffMapGroup`, `WidenForTransferToGlobalBatch` to `WidenForTransferOffMapBatch` and `WidenForTransferToGlobalGroup` to `WidenForTransferToOffMapGroup` (each with both overloads), and `IsGlobalMapGroupSnapshotCurrent(cr, tripId, revision, memberIds)` to `IsOffMapGroupSnapshotCurrent(cr, revision, memberIds)`. Native renames: `GlobalMapGroup` to `OffMapGroup`, `Critter::GetGlobalMapGroup`, `GetGlobalMapGroupIds` and `GetRawGlobalMapGroup` to `GetOffMapGroup`, `GetOffMapGroupIds` and `GetRawOffMapGroup`, `MapManager::TransferToGlobal` and `RegroupOnGlobalMap` to `TransferOffMap` and `RegroupOffMap`, and client `ClientEngine::GetGlobalMapCritter(s)` to `GetOffMapCritter(s)`. Transfer, regroup, delivery and cover behavior is otherwise unchanged.
- An off-map group has no trip id. `OffMapGroup::AddMember(cr, revision)` and `RemoveMember(cr, revision)` take a revision that `MapManager` draws from a per-engine monotonic counter, so a group's revision changes on every membership change and never equals a revision reported earlier for this or any other group; an unchanged `GetOffMapGroupIds` revision therefore proves the same group with the same members. A critter without a group reports revision `0`. Off-map transfers no longer allocate anything on the `Game` singleton. The script exceptions `Critter is not on global map` and `Global critter is not on global map` are now `Critter is on a map` (`SendOffMapGroupInfo`) and `Group critter is on a map` (`TransferToOffMapGroup`), and native checks name an `off-map group`, for example `Critter has no off-map group`.
- Server `Map.GetCritterOnHex(mpos hex, CritterFindType findType)` requires the find type and returns the first matching critter. The removed `Map.GetCritterOnHex(mpos hex)` preferred a living critter and fell back to a dead one.
- Client `Map.GetCritterAtScreenPos(pos, extraRange)` keeps its exact pixel hit; its expanded-range retry now skips only the chosen critter, because the Engine has no life state to skip dead critters by.
- `Critter.IsPlayerOffline` is a `Common PublicSync` property, not `Mutable`, that the server maintains: `true` while a player-controlled critter has no attached player (`MarkIsForPlayer`, and `DetachPlayer` after unlinking), `false` when a player attaches (`AttachPlayer` before linking) and when `UnmarkIsForPlayer` clears the player flag. It was a client-only property that `AddCritter` and the `Connect`/`Disconnect` actions set. Client `Critter.IsOffline()` keeps its meaning.
- The `CritterMoveItem` message carries the previous and current slots and the moved item id instead of the action and an item snapshot. The id is zero when the receiver is not the owner and the item is not public; an observer also receives the critter's public inventory. Equal slots mark a refresh, which the server sends when an item in a slot other than `Inventory` is added, removed or hidden. Native `Critter::SendAndBroadcast_MoveItem(item, prevSlot)`, `Critter::Send_MoveItem(fromCr, item, prevSlot)` and `Player::Send_MoveItem(fromCr, movedItem, prevSlot)` lose their action argument.
- `AddCritter` no longer carries a condition byte or an offline flag; the client reads `IsPlayerOffline` from the synced properties.
- `CritterItemSlot` names only `Inventory = 0` and `Outside = 255`. The slot settings `Critter.CritterSlotEnabled` (`true true`), `Critter.CritterSlotSendData` (`false true`) and `Critter.CritterSlotMultiItem` (`true false`) keep their defaults and still enable slot `1`, which projects now name themselves.
- `CritterFindType` is a plain enumeration of exclusive values, `Any = 0`, `Players = 1` and `NonPlayers = 2`, instead of the flags `0x10` and `0x20`; `NonPlayers` is the renamed `Npc`, and every critter query filters by player ownership only.
- `EngineInfoMessage` keeps `None = 0` and `NetLoginScriptFail = 1048`, the only value the Engine sends. Projects declare the values they use.
- The generated property enums are renumbered where removed properties preceded other values: 27 `CritterProperty` values (for example `Dir` `10` to `9`, `ControlledByPlayer` `19` to `15`, `VisualOffset` `37` to `32`), 11 `ItemProperty` values (for example `TileLayer` `45` to `44`, `DrawFlatten` `47` to `46`, `Colorize` `52` to `50`) and 6 `MapProperty` values (`MapDayColor` `19` to `16` through `ManualScroll` `23` to `20`). `GameProperty`, `LocationProperty` and `PlayerProperty` values keep their numbers.
- Mapper rejects placing a critter on a hex where any critter has `PathfindingObstacle`, with `Hex is already occupied by a critter that blocks pathfinding`; it rejected a hex with any non-dead critter.
- The server GUI no longer shows a critter condition in its labels or the `Condition` info row.
- The compatibility marker advances from `0 0 97` to `0 0 98`: the `AddCritter` and `CritterMoveItem` wire formats, the removed `CritterAction` message and the property enums change.
- The Managed sync-cover analyzer reads an extension method's declaration for the reduced `receiver.Method()` call form: `[RequiresCover]` on the `this` parameter demands the receiver's cover, `[PassesCover]` on `this` hands the receiver back, and `[return: ProvidesCover]`, `[return: ReturnsParent]` and `[return: ReturnsAncestor]` apply to the reduced call. These declarations were ignored for the reduced form, so its results were treated as uncovered. `[ProvidesCover]` on `this` is still followed only in the static `Helper(receiver)` form. The analyzer self-test `a reduced extension call keeps the cover contract of its declaration` covers it.
- Documentation: the runtime, networking, entity model, maps and movement, rendering, exception-safety, testing, lifecycle, Managed C#, remote-call, map-format, interactive Mapper and sync-cover pages describe off-map groups, observer remote calls, `OnCritterItemMoved`, `IsPlayerOffline` and the absence of an engine life state. The client runtime page describes 3D idle playback as the `OnCritterAnimationPlaybackInit` selection with `CritterAnimationFlags::Freeze`, which is what the source does; it described condition-based freezing that the source no longer implemented. The equip-slot and long-action recipes and their `Examples/MechanicsSandbox` sources declare `CritterItemSlot::Main` and a project `Incapacitated` property.

### Removed

- Critter actions: `enum CritterAction` (`None = 0`, `MoveItem = 2`, `SwapItems = 3`, `DropItem = 5`, `Knockout = 16`, `StandUp = 17`, `Dead = 19`, `Connect = 20`, `Disconnect = 21`, `Respawn = 22`, `Refresh = 23`), server `Critter.Action(CritterAction action, int32 actionData, AbstractItem? contextItem)`, client `Game.OnCritterAction(bool localCall, Critter cr, CritterAction action, int32 actionData, AbstractItem? contextItem)`, `NetMessage::CritterAction` (`91`), and native `Critter::Send_Action`, `Broadcast_Action`, `SendAndBroadcast_Action`, `Player::Send_Action`, `CritterHexView::Action` and `ClientEngine::Net_OnCritterAction`, together with the client's post-death view reset.
- Life condition: `enum CritterCondition` (`Alive = 0`, `Knockout = 1`, `Dead = 2`), property `Critter.Condition` and its `Property Critter Rename Cond Condition` rule, server `Critter.SetCondition(CritterCondition cond, CritterActionAnim actionAnim, AbstractItem? contextItem)`, server and client `Critter.IsAlive()`, `IsKnockout()` and `IsDead()`, `CritterFindType` values `NonDead = 0x01`, `Dead = 0x02`, `NonDeadPlayers = 0x11`, `DeadPlayers = 0x12`, `NonDeadNpc = 0x21` and `DeadNpc = 0x22`, `MovingState::NotAlive = 12`, and native `MapView::GetNonDeadCritter`.
- `CritterItemSlot::Main = 1`.
- Trip ids: `Critter.GlobalMapTripId` and `Game.LastGlobalMapTripId`.
- Day time: `Game.GlobalDayTime`, `Map.FixedDayTime`, `Map.DayColorTime` and `Map.DayColor`, the rules `Property Map Rename CurDayTime FixedDayTime` and `Property Map Rename DayTime DayColorTime`, and the Mapper day-time controls (numpad `+` and `-`, the `Time` row and the `Time +1h` and `Time -1h` buttons in Controls, `MapperEngine::ShiftDayTimeWithWrap`).
- Item presentation data: `Item.PicInv`, `Item.NoHighlight` and the rule `Property Item Rename IsNoHighlight NoHighlight`.
- Distance tiers: `Critter.ShowCritterDist1`, `ShowCritterDist2` and `ShowCritterDist3`, the events `Critter.OnCritterAppearedDist1` through `OnCritterAppearedDist3` and `Critter.OnCritterDisappearedDist1` through `OnCritterDisappearedDist3`, and the native visibility groups (`Critter::AddCrIntoVisGroup1` through `3`, `RemoveCrFromVisGroup1` through `3`).
- 33 `EngineInfoMessage` values: `NetWrongLogin = 1001`, `NetWrongPass = 1002`, `NetPlayerAlready = 1003`, `NetPlayerInGame = 1004`, `NetConnection = 1007`, `NetConnError = 1008`, `NetConnSuccess = 1010`, `NetHexesBusy = 1012`, `NetDisconnByDemand = 1013`, `NetConnFail = 1018`, `NetStartLocFail = 1020`, `NetStartMapFail = 1021`, `NetStartCoordFail = 1022`, `NetBdError = 1023`, `NetWrongNetProto = 1024`, `NetDataTransErr = 1025`, `NetNetMsgErr = 1026`, `NetSetProtoErr = 1027`, `NetLoginOk = 1028`, `NetDifferentLang = 1030`, `NetManySymbols = 1031`, `NetBeginEndSpaces = 1032`, `NetTwoSpace = 1033`, `NetBanned = 1034`, `NetNameWrongChars = 1035`, `NetPassWrongChars = 1036`, `NetFailToLoadIface = 1037`, `NetFailRunStartScript = 1038`, `NetLanguageNotSupported = 1039`, `NetKnockKnock = 1041`, `NetBannedIp = 1043`, `NetTimeLeft = 1045`, `NetBan = 1046`, `NetBanReason = 1047`, `KickedFromGame = 5000` and `ServerLog = 5001`.
- Client `Game.DrawMiniMap(int32 zoom, int32 x, int32 y, int32 w, int32 h)` and its native `ClientEngine::DrawMiniMap` and `LmapPrepareMap`.

### Migration

- Scope and order. Every record below starts at this version, the first after `2026.1.215-dev`, and applies to the AngelScript and Managed C# backends and to the server, client and Mapper roles on every platform; native extensions that call the changed engine functions are affected where stated. Apply the script, metadata and content records first, then the regeneration, rebuild and rebake record once for all of them. Old usage of every removed or renamed script symbol fails to compile: AngelScript reports `'<Name>' is not a member of '<Type>'` for a removed property or event (for example `'Condition' is not a member of 'Critter'`), `No matching symbol '<Name>'` for a removed method or enum value, and `Identifier '<Enum>' is not a data type` for a removed enum type used in a declaration; Managed C# reports `CS1061` or `CS0117` (`'<Type>' does not contain a definition for '<Name>'`) and `CS0246` for the removed enum types. Native callers fail to compile. Removed property keys in authored prototypes and maps fail the bake or load with `Failed to load unknown property <Key>` followed by `Failed to parse properties`, unless the project declares the property. A persisted document key without a property is ignored on load, so stored data survives only through a project declaration with the same name, type and enum value names.
- `LFMODINF` model descriptions move to schema 6 and the compatibility marker to 0.0.97: rebuild the baker and runtime together and force-rebake every model description. Existing descriptions need no edits; schema-5 files are rejected with `Unsupported baked model description schema`.
- `Critter.GetBonePos` on a model drawn inside another model now projects through the drawing root; no existing caller changes meaning because only mounted models are nested this way.
- No migration is required with the default `ON`: storage behaviour is unchanged. A project that turns the option `OFF` must not rely on restored map critters keeping their position; such critters load at the default position and the project places them explicitly.
- Critter actions. Find uses with the case-sensitive pattern `\bCritterAction\b` (it does not match `CritterActionAnim`), `OnCritterAction`, `.Action(` on server critters, `Send_Action`, `Broadcast_Action` and `NetMessage::CritterAction` in scripts and native extensions. `Critter.Action(action, data, item)` was a server broadcast that ran the client's `OnCritterAction` for the critter's own player and every observer; the Engine itself also sent `MoveItem`, `SwapItems`, `DropItem` and `Refresh` for slot changes, `Knockout`, `StandUp`, `Dead` and `Respawn` from `SetCondition`, and `Connect` and `Disconnect` for players. Replace each project action with a declared client remote call and send it to both audiences the broadcast reached, passing the critter id because the caller is not serialized: declare `///@ RemoteCall Client CritterActed(ident crId, int32 action, int32 actionData)`, replace `cr.Action(action, data, null);` with `cr.PlayerClientCall.CritterActed(cr.Id, action, data); cr.ObserversClientCall.CritterActed(cr.Id, action, data);`, and move the body of the `OnCritterAction` handler into `[[ClientRemoteCall]] void CritterActed(ident crId, int32 action, int32 actionData)` (Managed: `[ClientRemoteCall] internal static void CritterActed(ident crId, int action, int actionData)`), which starts with `Critter? cr = Game.GetCritter(crId);` and returns when it is null. Keep the action numbers as project constants or a project enum (`///@ Enum <ProjectEnum> <Name> = <Value>`). Replace a context item by its id and send it to observers only when `Item.IsPublic()` is true for it, as the Engine did; the owner may receive any id. The client handler no longer receives `localCall`: a locally predicted action is a direct call of the same project function. Slot actions move to `Game.OnCritterItemMoved` (record below), and `Connect`/`Disconnect` to `IsPlayerOffline` (record below). The death view reset is gone: a project that flattened a corpse after the death animation sets `Critter.DrawFlatten` from the server, whose client callback re-sorts the critter sprite, or calls `Critter.RefreshView()` on the client; a respawn fade-in is `Critter.FadeUp()` followed by `Critter.RefreshView()`.
- Life condition. Find `CritterCondition`, `.Condition`, `SetCondition`, `IsAlive`, `IsDead`, `IsKnockout`, `NonDead`, `DeadNpc`, `DeadPlayers`, `CritterFindType::Dead`, `CritterFindType.Dead`, `NotAlive`, `GetNonDeadCritter` and the key `Condition` in `.fopro`, `.foproto` and `.fomap` sources. The Engine no longer has a life state: pathfinding (`PathfindingObstacle`), flat drawing (`DrawFlatten`), movement and visibility never depended on it, and `MovingState::NotAlive` was never produced, so delete branches that compare with it. A project that keeps the state declares it with the old names, which preserves stored values because enum values are stored by name: `///@ Enum CritterCondition Alive = 0`, `///@ Enum CritterCondition Knockout = 1`, `///@ Enum CritterCondition Dead = 2` and `///@ Property Critter Common CritterCondition Condition Mutable Persistent PublicSync` (the Engine property was `Common Persistent` and reached clients in `AddCritter`; `PublicSync` replaces that path). Databases that still hold the key `Cond` also need `///@ MigrationRule Property Critter Rename Cond Condition`. Replace `cr.SetCondition(CritterCondition::Dead, anim, item);` by `cr.Condition = CritterCondition::Dead;` plus the project's notification from the previous record; setting the value it already has still changes nothing. Replace `cr.IsAlive()`, `cr.IsKnockout()` and `cr.IsDead()` by comparisons with the project property on both sides. A project that does not need the stored state may declare any other property instead, as the long-action recipe does with `///@ Property Critter Server bool Incapacitated Mutable`.
- Critter find types. `CritterFindType` keeps `Any` and `Players` and renames `Npc` to `NonPlayers`; `Players` becomes `1` and `NonPlayers` is `2`, and the removed values combined them with a life filter. Replace `CritterFindType::Npc` and `CritterFindType.Npc` by `NonPlayers`; a project that stores the value by name adds `///@ MigrationRule Enum CritterFindType Npc NonPlayers`. Refer to the values by name: a raw `16` or `32`, or a bitwise combination of values, no longer selects anything and reports `Unknown critter find type`. Replace `NonDead` by `Any`, `NonDeadPlayers` by `Players` and `NonDeadNpc` by `NonPlayers`, and `Dead`, `DeadPlayers` and `DeadNpc` likewise, then filter the result by the project property, for example `map.GetCritters(CritterFindType::Any)` followed by skipping critters whose `Condition` is `Dead`. This applies to every query with a `findType`: server `Critter.GetCritters`, `Game.GetCritters`, `Map.GetCritter`, `GetCritterOnHex`, `GetCritters`, `GetCrittersInPath`, `GetCrittersInRadius`, `GetCrittersOnHex`, `GetCrittersWhoSeeHex` and `GetCrittersWhoSeePath`, client `Game.GetCritters`, `Map.GetCritterInRadius`, `GetCritterOnHex`, `GetCritters`, `GetCrittersInPath`, `GetCrittersInRadius`, `GetCrittersOnHex` and `GetCrittersWithBlockInPath`, and Mapper `Game.GetCritterOnHex` and `GetCrittersOnHex`. Search for find types built from numbers (`CritterFindType(` casts, `0x01`, `0x02`, `0x11`, `0x12`, `0x21`, `0x22`): the compiler accepts them, but the Engine accepts only the named values, so replace each with a named value and the project filter.
- `Map.GetCritterOnHex`. Replace server `map.GetCritterOnHex(hex)` by `map.GetCritterOnHex(hex, CritterFindType::Any)` when any critter will do. To keep the old preference for a living critter, take `map.GetCrittersOnHex(hex, CritterFindType::Any)` and choose the first critter that is not dead by the project property, then the first one. Old calls fail with `No matching signatures to 'Map::GetCritterOnHex(mpos)'` in AngelScript and `CS7036` in Managed C#.
- Screen picking. `Map.GetCritterAtScreenPos(pos, extraRange)` keeps its signature; its retry now returns a dead critter where it skipped one, so the results change only for an expanded-range hit on a critter the project treats as dead. To keep skipping them, call `Map.GetCritterAtScreenPos(pos)` for the exact hit and, when it returns null, iterate `Map.GetCrittersAtScreenPos(pos, extraRange)` from the top and take the first critter that is not `Game.Chosen` and not dead by the project property.
- `CritterItemSlot::Main`. Find `CritterItemSlot::Main`, `CritterItemSlot.Main`, the value `Main` of `CritterSlot` keys in authored content, and native uses. Declare `///@ Enum CritterItemSlot Main = 1` once in the project's script metadata (an AngelScript or Managed C# source of the server, client and Mapper packs; the `Examples/MechanicsSandbox` EquipSlot recipe shows it), after which code and content keep compiling and baking unchanged. Without it, scripts fail to compile, authored `CritterSlot = Main` fails with `Error parsing property CritterSlot`, and a persisted item stored in slot `Main` fails to load with `Unable to load property CritterSlot` because enum values are stored by name. Native code uses a local constant such as `constexpr CritterItemSlot MAIN_SLOT {static_cast<CritterItemSlot>(1)};`. The number `1`, the slot settings and the equip behavior are unchanged; do not give number `1` another meaning.
- Off-map groups. Rename every use with the pairs in Changed, in scripts (`TransferToGlobal`, `TransferToGlobalWithGroup`, `TransferToGlobalGroup`, `GetGlobalMapCritterIds`, `SendGlobalMapGroupInfo`, `OnGlobalMapCritterIn`, `OnGlobalMapCritterOut`), in Managed `Sync` calls (`WidenCritterWithGlobalMapGroup`, `WidenForTransferToGlobalBatch`, `WidenForTransferToGlobalGroup`, `IsGlobalMapGroupSnapshotCurrent`) and in native extensions (`GlobalMapGroup`, `GetGlobalMapGroup`, `GetRawGlobalMapGroup`, `GetGlobalMapCritter`, `RegroupOnGlobalMap`); the arguments, cover requirements and results are unchanged. Remove the `tripId` argument of `IsGlobalMapGroupSnapshotCurrent` and every read of `Critter.GlobalMapTripId` and `Game.LastGlobalMapTripId`, which were server-only and never persisted. Code that compared trip ids to prove the same journey compares revision snapshots instead: two critters are in the same group exactly when `GetOffMapGroupIds` reports the same non-zero revision for both, and a group whose revision is unchanged has the same members. Update tests and tools that match the exception texts listed in Changed. No data conversion is needed.
- Day time. Find `GlobalDayTime`, `FixedDayTime`, `DayColorTime` and `DayColor` (not `MapDayColor` or `GlobalDayColor`, which remain) and the keys `DayTime`, `CurDayTime`, `FixedDayTime`, `DayColorTime` and `DayColor` in `[ProtoMap]` and map sections. The Engine never interpreted these values; only the Mapper shifted `GlobalDayTime`. A project that uses them declares them with the old names, types and flags, which also keeps stored values: `///@ Property Game Common int32 GlobalDayTime Mutable PublicSync Persistent`, `///@ Property Map Common int32 FixedDayTime Mutable PublicSync Persistent`, `///@ Property Map Common int32[] DayColorTime Mutable PublicSync Persistent` and `///@ Property Map Common uint8[] DayColor Mutable PublicSync Persistent`, plus `///@ MigrationRule Property Map Rename CurDayTime FixedDayTime` and `///@ MigrationRule Property Map Rename DayTime DayColorTime` when maps or databases still use the old keys. Applying day colors still goes through client `Map.SetDayColors`. A project that needs the removed Mapper controls provides them from its Mapper scripts.
- `Item.PicInv` and `Item.NoHighlight`. The Engine never read either property. A project that uses them declares `///@ Property Item Common hstring PicInv Mutable PublicSync Persistent Resource` and `///@ Property Item Common bool NoHighlight Mutable PublicSync Persistent`, plus `///@ MigrationRule Property Item Rename IsNoHighlight NoHighlight` for content or data that still uses `IsNoHighlight`; otherwise remove the keys from prototypes and maps.
- Distance tiers. Find `ShowCritterDist`, `OnCritterAppearedDist` and `OnCritterDisappearedDist`. The engine rules `///@ MigrationRule Property Critter Remove ShowCritterDist1`, `2` and `3` drop the stored values and the authored keys on load, so no data conversion is needed and the values are not kept. There is no replacement event: a project that needs distance tiers keeps the subscribers of `Critter.OnCritterAppeared` and `OnCritterDisappeared` and re-evaluates `Game.GetDistance(watcher, other)` for the critters it tracks from `Game.OnCritterMoved`, storing its thresholds in properties with other names.
- `EngineInfoMessage`. For every removed value a project still sends or receives, declare it with its old number in the project metadata, for example `///@ Enum EngineInfoMessage NetWrongLogin = 1001`; the transport stays opaque and the numbers keep their meaning. Never assign a removed number a different meaning.
- `Game.DrawMiniMap`. There is no replacement. A project draws its own overview, for example with `Game.DrawPrimitive` from `Map.IsHexMovable` and critter positions.
- `IsPlayerOffline` and connection actions. Client code that reacted to the `Connect` and `Disconnect` actions registers a client property setter on `CritterProperty::IsPlayerOffline` or reads `Critter.IsOffline()`. Server scripts may now read `Critter.IsPlayerOffline`; it is not `Mutable`, so assigning it fails to compile. `IsPlayerOffline` is not persistent and needs no conversion.
- Item moves. Client handlers of the `MoveItem`, `SwapItems`, `DropItem` and `Refresh` actions move to `Game.OnCritterItemMoved(cr, item, fromSlot, toSlot, localCall)`: `fromSlot` was the old `actionData` of `MoveItem`, `toSlot` replaces reading the item's slot, a swap reports only the moved item (the displaced item now sits in `fromSlot`), a predicted drop reports `toSlot` `Outside`, and a public-inventory refresh fires no event, so keep refresh-only work in property callbacks or view code. Native callers of `SendAndBroadcast_MoveItem`, `Critter::Send_MoveItem` and `Player::Send_MoveItem` drop the action argument and pass `item->GetCritterSlot()` as the previous slot for a refresh.
- Sync-cover analyzer. Projects that call extension methods whose `this` parameter carries `[RequiresCover]` in the reduced form may now see `FOSYNC002` for an uncovered receiver; cover the receiver as for any other `[RequiresCover]` argument. Results of reduced calls to extension methods with `[return: ProvidesCover]`, `[return: ReturnsParent]` or `[return: ReturnsAncestor]`, or a `[PassesCover]` receiver, now count as covered, which can remove diagnostics. A `[ProvidesCover]` on `this` still requires the static call form. No runtime behavior changes.
- Native API. Extensions that call `BaseEngine::SendRemoteCall` or override `HandleOutboundRemoteCall` add the `RemoteCallAudience` argument (`RemoteCallAudience::Owner` keeps the previous routing). Code that used the removed native functions listed above replaces them as the script records describe; `MapView::GetCritterAtScreen` takes `ignore_chosen` instead of `ignore_dead_and_chosen`. The removed and added symbols change the native-codegen `ApiContract` inventory from `SymbolCount=2692` to `2595` with a new `InventorySha256`.
- Property enum numbers. Refer to `CritterProperty`, `ItemProperty` and `MapProperty` values by name. Search scripts, tools and authored data for raw numbers of these enums, such as casts from integers or numbers stored in project tables, and replace each with its name; baked prototypes and maps are rebuilt by the full rebake.
- Regeneration, compatibility and rollback. After the script and content records, regenerate the native code generation and the script API, rebuild every native role (server, client, Mapper and tools), rebuild both script backends, regenerate project metadata and run a forced full rebake of every resource pack. The compatibility marker advances from `0 0 97` to `0 0 98`, so clients, servers and baked resources from the two sides of the boundary refuse each other; deploy and roll back matching binaries and resources together. Persisted data needs no conversion beyond the project declarations named above: identities, numeric enum values that remain, `Item.CritterSlot` numbers and stored property names do not change. Back up the database before the first start with the new build and keep that backup for a rollback to the previous one.
- Acceptance. Old usage fails before gameplay: scripts that use a removed or renamed symbol do not compile, and authored removed keys fail the bake. Unaffected usage keeps its results: `Any`, `Players` and `Npc` queries, slot settings, transfers, regrouping and owner remote calls behave as before. New usage is covered by the Engine unit tests of observer remote calls, `Item.IsPublic`, `OnCritterItemMoved`, screen picking, `IsPlayerOffline`, off-map group revisions (`OffMapGroupRevisionsChangeWithMembershipAndNeverRepeat`) and transfer rollback, by the `Examples/MechanicsSandbox` equip-slot and long-action scenarios and by the analyzer self-tests. A project confirms its migration with a save made by the previous build that holds equipped `Main` items and any declared project properties, loaded and saved again by the new build.

## 2026.1.215-dev - 2026-12-11

### Changed

- Raw `.fotxt` text packs use the Engine configuration syntax instead of the brace syntax `{Key1}{Key2}{Text}`: a text file is an ordinary `ConfigFile` without sections, read with `ConfigFileOption::CollectEntries`, and each logical line is an entry `Key1 [Key2 [Key3]] = "Text"`. Key parts are separated by spaces, up to three parts are allowed, and a part cannot contain `"` or a tab (`#` starts a comment). A quoted value runs to the first unescaped quote, which must end the logical line apart from a comment, and keeps its leading and trailing spaces; an unquoted value runs to an unescaped `#` and is trimmed. A text never spans a physical line break: a line break inside a text is written as `\n`, and a long entry is wrapped with the `ConfigFile` continuation, a trailing ` \` that joins the trimmed lines with one space. Values decode the prototype `$Text` escapes through `StringEscaping::DecodeString` (`\n`, `\"`, `\\`; `\r` is dropped; other escapes stay literal). Blank lines and lines whose first non-space character is `#` are comments, a byte order mark is skipped and a line-end carriage return is dropped. Repeated keys remain ordered variants in file order instead of replacing each other. A `[Section]` header (`Text file declares a section, text files have no sections`), a `Key += Value` append (`Text entry appends with '+=', write the whole text in one entry`), a line that is not a key-value entry (`Text entry is not a 'Key1 Key2 Key3 = "Text"' line`) and a literal line break inside quotes (`Quoted text value is not closed, a line break inside a text is written as \n`) fail the bake. The new free function `ParseFotxt(source, source_name)` in `Source/Common/TextPack.h` returns `FotxtEntry` records (`Key1`, `Key2`, `Key3`, decoded `Value`, `Line`) and throws `TextPackException` with the file name and the entry's line at the first malformed entry; the file then contributes no entry. `TextPack::LoadFromString(const string&, string_view) -> bool` is replaced by `TextPack::LoadFromFotxt(string_view source, string_view collection, string_view source_name)`, which throws instead of returning `false`.
- Prototype text packs are named by the new setting `Baking.ProtoTextPacks` (`vector<string>` of `Type:Pack` entries, default `Item:Items Critter:Critters Map:Maps Location:Locations`) instead of the hardcoded routing: Item, Critter, Map and Location to `Items`, `Critters`, `Maps` and `Locations`, and every other non-exported entity type with prototypes to `Protos`. `ProtoTextBaker` bakes a prototype's texts into the pack of its type and emits exactly the named packs for every language, so `Protos` is no longer emitted unless a project maps a type to it. Several types may share a pack. There is no fallback pack: an entity prototype with own or inherited texts whose type has no mapping fails the bake. The new static `ProtoTextBaker::ParseTextPacks(declarations) -> map<string, string>` parses the setting, splitting each entry at its first `=` and trimming both sides.
- `ProtoTextBaker` merges prototype `$Text` fields with the entries of every raw `<Pack>.<Language>.fotxt` file of its resource pack that the project's raw text binder binds to prototypes: such an entry becomes the own text of the bound prototype, after proto `MigrationRule` renames, for the file's language, with the bound `Key2` and `Key3` as `$Text` subkeys, wherever the file is. It inherits along `$Parent` like `$Text`, a repeated key adds a variant, and the baked key is unchanged, `{Pack}{Proto}{Key2}{Key3}` with the pack `Baking.ProtoTextPacks` names for the type. The other entries of a file whose pack is one of the named packs are added to that pack unchanged; the other entries of other files stay with `TextBaker`. Raw file write times take part in the incremental output check. An entry bound to a prototype that `Baking.ExcludeContent` leaves out is left out of every pack and is no error. The Engine reads no key convention of its own: without a binder no raw entry is a prototype text.
- `ParseFotxt` accepts up to four key parts, so that a project convention can name a prototype in front of its `Key2` and `Key3`; `FotxtEntry` gains `Key4`. The new `TextPack::LoadFromFotxtEntries(vector<FotxtEntry>, collection, source_name)` loads parsed entries, and it and `LoadFromFotxt` reject a fourth part with `Text entry key has more than three parts`, so only an entry the binder binds to a prototype or drops may have one; five or more parts fail in `ParseFotxt` with `Text entry key has more than four parts`.
- When one resource pack requests both `Text` and `ProtoText`, `TextBaker` skips the raw files of the `Baking.ProtoTextPacks` packs, which `ProtoTextBaker` alone writes, and leaves the entries of every other file that the binder binds to prototypes to `ProtoTextBaker`. Without `ProtoText` in the resource pack, `TextBaker` bakes those packs as ordinary raw packs and an entry bound to a prototype fails with `Prototype text needs the ProtoText baker in the same resource pack` unless the prototype is excluded. Both bakers leave out the entries the binder drops. `BakingContextOptions::RequestedBakers` and `BakingContext::IsBakerRequested` expose the requested baker list to bakers.
- `BuildTools/fo_formats.py` ports `ParseFotxt`, `Baking.ProtoTextPacks`, the text baking rules and the merge of bound entries. `parse_fotxt` reads the file through the existing `ConfigFile` port (`iter_config_lines`, `parse_config_key_value`) with up to four key parts, `parse_text_pack` and `load_fotxt_entries` take three like `LoadFromFotxt`, and every malformed entry is reported as `MALFORMED_ENTRY` with the Engine diagnostic while the valid entries are still returned; `TextEntry` gains `key3` and `key4`. `parse_proto_text_packs`, `project_proto_text_packs` and `ENGINE_SETTING_DEFAULTS['Baking.ProtoTextPacks']` read the mapping. `TextBakingRules`, `RawTextBinding`, `TextPackOutput` and `load_text_rules(path)` mirror the native rules: a project module's `register_text_rules(rules)` registers the binder and filters its `SetupBakersHook` registers, and `protos --text-rules MODULE.py` loads it. Prototype texts moved out of `ResolvedPrototype`: `collect_prototype_texts(prototypes, raw_packs, languages, text_packs=..., rules=..., migrations=...)`, `load_project_prototype_texts` and `project_prototype_text_packs` (every two-part raw file of the ProtoText packs) collect `$Text` and bound entries, `prototype_text_entries(prototype, texts, languages)` resolves them with inheritance, and `bake_prototype_text_packs` combines the packs with the intersection checks. `project_text_packs` leaves the `Baking.ProtoTextPacks` packs to `project_prototype_text_packs` in a resource pack that also requests `ProtoText`, and `project_text_baker_packs` and `text_baker_entries` apply the entry selection of `TextBaker` through the rules. The `protos` command prints `texts` per language as lists of `{key2, key3, text, path, line}` and adds `warnings`; the `text` command reads the file as `ParseFotxt` does and prints `key3` and `key4`.
- `BuildTools/check_text_packs.py` reads files through `fo_formats.parse_fotxt`, so its `parse-error` findings carry the Engine diagnostics, and it writes keys in report lines, JSON output and baselines as authored: `Key1 [Key2 [Key3 [Key4]]]` separated by single spaces instead of `{Key1}{Key2}`, the fourth part appearing only in entries a project convention binds to prototypes.
- `Baking.ServerTextCollections` is replaced by `Baking.ClientTextCollections` with the inverted meaning. The setting (`vector<string>`, empty by default) lists the text collections written to the client packs `<ResourcePack>.<Collection>.<Language>.fotxt-bin`; every collection it does not list is baked for the server alone as `.fotxt-bin-server` (`BakingContext::IsServerOnlyTextCollection`, used by `GetTextOutputName` and `WriteTextPack`), so a new collection is not shipped to clients until a project lists it, and the empty default ships none. The server no longer reads a list: `Server` takes the names of its text collections from the baked `*.fotxt-bin-server` files, loads those packs for every bake language next to the client packs, so it knows every text, and merges the default language into its startup pack. The `NetMessage::TextList` delivery of a server-only entry ahead of the first message that carries its typed `TextPackKey`, `NetMessage::SendLanguage` and `OnServerTextsReplaced` keep their behavior. `MasterBaker` records `ClientTextCollections` in its content selection, so a change of the list rebakes every pack. The four example configs, the text guide, the authority and networking explanation, the baking explanation, the text-format contract and the API reference follow the new setting.

### Added

- `ConfigFileOption::CollectEntries` and `ConfigFile::GetEntries()` in `Source/Common/ConfigFile.h`. With the option, `ConfigFile` also records every logical line of a kept section in file order as a passive `ConfigFileEntry` (`Section`, `Key`, `Value`, `Line`, `Kind`), where `ConfigFileEntryKind` is `KeyValue`, `AppendValue` or `Malformed`. Unlike the key maps, entries keep every repeated key. A malformed line (no key or `=`, or a header without `]` or with an empty name) has an empty key and its whole trimmed text as the value, `Line` is the first physical line of a continued line, comment-only lines are not entries and entries of skipped nested sections are dropped. `GetEntries()` throws unless the option is set. Without the option, parsing and the key maps are unchanged.
- `BuildTools/convert_fotxt_syntax.py` converts raw `.fotxt` files from the brace syntax to single-line entries and with `--check` lists files that still use it. The helper CLI reference, the validate workflow and `BuildTools/tests/test_convert_fotxt_syntax.py` cover it.
- Bake errors for prototype texts in raw files: an entry bound to a prototype that repeats the language, `Key2` and `Key3` of the same prototype's `$Text` fails with `Text file <file> line <n> repeats text <language> <Key2> <Key3> already declared by prototype <name> as $Text`; a binding to a type that `Baking.ProtoTextPacks` maps to no pack fails with `Text file <file> line <n> binds to prototype type <Type> that Baking.ProtoTextPacks maps to no text pack`; a binding naming no loaded prototype of its type fails with `Text file <file> line <n> binds to unknown prototype <Type> <Name>` unless the prototype is excluded; another entry of a prototype text pack repeating a prototype text key fails with `Raw text entries of pack <Pack> language <language> repeat prototype text keys`; an entity prototype with texts whose type has no pack fails with `Prototype <Type> <Name> has texts but Baking.ProtoTextPacks names no text pack for its type`; and a `Baking.ProtoTextPacks` entry that is not `Type:Pack`, names a type twice or names a type that is not an entity type with prototypes fails with `Baking.ProtoTextPacks entry is not Type:Pack`, `Baking.ProtoTextPacks names a type twice` or `Baking.ProtoTextPacks names a type that is not an entity type with prototypes`. A raw file in a language outside `Baking.BakeLanguages` is skipped with the warning `Unsupported language <language> in text file <file>`.
- `ExcludedContent` in `Source/Tools/ExcludedContent.h`: `MasterBaker` collects what `Baking.ExcludeContent` leaves out of every resource pack, the files by stem and the prototypes their `Baking.ProtoFileExtensions` files declare by type and name, also by name alone in `ProtoNames` (`CollectExcludedContent`, `IsProtoExcluded`, `IsProtoNameExcluded`), and gives it to every baker (`BaseBaker::SetExcludedContent`); the on-demand `BakerDataSource` does the same, and the excluded-content closure check reads the same collection. `TextBaker` and `ProtoTextBaker` leave an entry bound to an excluded prototype out of every pack without an error. `BakingContext::GetExcludedContentWriteTime()` returns the newest excluded file write time, which takes part in the text output checks of `TextBaker`, `ProtoTextBaker` and project text bakers.
- Text baking rules in `Source/Tools/TextBakingRules.h`. A project decides in code which raw entries are prototype texts and which written entries a pack leaves out; it registers the rules on `BakingContext::GetTextRules()`, usually in `SetupBakersHook`, and every baker context of a resource pack shares them. `TextBakingRules::SetRawTextBinder(RawTextBinder)` sets the one binder, which answers each `FotxtEntry` with its `RawTextSource` (`Pack`, `Language`, `Path`) by a `RawTextBinding`: `RawTextKind::PackText` (an entry of its pack), `RawTextKind::ProtoText` with `ProtoType`, `ProtoName`, `Key2` and `Key3`, or `RawTextKind::Dropped`. `TextBakingRules::AddTextFilter(name, TextFilter)` adds a named filter that receives a `TextPackOutput` (`Collection`, `Language`, `ServerOnly`, `Excluded`), the entry's `TextPackKey` and its text, and returns `false` to leave the entry out. An empty or second binder, an empty filter, a repeated filter name and a binding to a prototype without type or name throw `TextBakingRulesException`. The new `BakingContext::WriteTextPack(collection, language, pack)` is the one point every text baker (`TextBaker`, `ProtoTextBaker` and project text bakers) writes a pack through, naming it with `GetTextOutputName`; it runs every filter on each written language pack, adds each filter's dropped count to the bake report counter `TextFilter.<Name>.<Collection>.<Language>` and logs it. `TextPack::EraseIf(predicate)` removes the entries a predicate selects and returns their count.
- The text guide documents the [raw syntax](../how-to/content/text-and-localization.md#raw-fotxt-syntax), its diagnostics, `Baking.ProtoTextPacks`, the raw text binder and the merge contract of bound entries, and [excluded content and text filters](../how-to/content/text-and-localization.md#excluded-content-and-text-filters), and the text-format reference records the new syntax, pack routing, binder, merge, excluded-content and validation rules.
- A per-map move destination index on the server. `Map.IsMoveDestination(hex, findType, ignoreCr)` answers whether another critter of the map is heading to a hex without walking the map's critters: a critter claims the end hex of its active movement, registered by `Critter::SetMoving` and released by `Critter::StopMoving`, and one optional script reservation set by `Critter.ReserveMoveDestination(hex)` and cleared by `Critter.ClearMoveDestinationReservation()`. `Map::AddCritter` and `Map::RemoveCritter` keep the index exact across transfers, teleports and destruction; the index has its own lock because claims change under the claiming critter's cover alone. See [Move destination index](../explanation/maps-and-movement.md#move-destination-index).

### Migration

- **Introducing version and scope.** The change lands in the version that replaces this entry's `Current` heading, on top of `2026.1.213-dev`. It affects the `Baker` role (`TextBaker`, `ProtoTextBaker`, `MasterBaker`, `BakingContext`, the new `ExcludedContent` and `TextBakingRules`), the common `TextPack` reader used by every tool that loads raw `.fotxt`, the common `ConfigFile` parser (one additive option), the `Server` loading of text packs, the new baking setting `Baking.ProtoTextPacks`, the baking setting `Baking.ClientTextCollections` that replaces `Baking.ServerTextCollections`, and the BuildTools modules `fo_formats.py` and `check_text_packs.py`. The baked `.fotxt-bin` format, runtime lookup and runtime keys, the client and scripting backends, the text delivery protocol and persisted data are unchanged; which packs `ProtoTextBaker` emits follows the setting.
- **Raw `.fotxt` syntax.** Old meaning: `{Key1}{Key2}{Text}`, where a line without `{` was skipped, there was no comment syntax, the text ran to the first `}` with no escape for `}`, its newlines (including CRLF carriage returns) were kept and the text was not decoded. New meaning: `Key1 Key2 = "Text"` as described above. The key tuple, collection name, entry order, variant order and the baked text are invariant for a converted file, with one exception: a multiline text in a CRLF file used to keep `\r\n` inside the baked value and now bakes with `\n`, because line-end carriage returns are dropped and `\r` decodes to nothing. Detection: `python Engine/BuildTools/convert_fotxt_syntax.py --check <dirs or files>` lists every unconverted file and exits with 1; a bake fails at the first unconverted entry with `Text entry uses the removed brace syntax, write it as 'Key1 Key2 Key3 = "Text"'`. Transformation: run `python Engine/BuildTools/convert_fotxt_syntax.py <dirs or files>` on every directory that holds raw `.fotxt` files, including the prototype text packs and any file with prototype texts. Before `{Greeting}{}{Hello "friend"}` and `{Quest}{Short}{Line one` / `line two}`; after `Greeting = "Hello \"friend\""` and `Quest Short = "Line one\nline two"`. The converter emits single-line entries: it escapes `\` and `"`, writes every line break of a multiline text as the two characters `\n` and drops carriage returns inside it, so a literal `\n` in an old value becomes `\\n` and still bakes as a backslash and `n`. Kept comment lines are copied verbatim, except that a trailing continuation backslash is removed and reported, because such a comment would now swallow the next entry. Lines the old parser skipped become `#` comments and text outside entry braces that the old parser ignored is removed; both are reported per line. A key containing a space, tab, `"`, `#` or `=`, an empty first key, an unclosed field and a missing second field or text stop conversion of that file with an error and leave it unchanged; rewrite such entries by hand. A converted file is left unchanged, so the command is idempotent. Prove absence with `--check` exiting with 0 and with a bake that loads every pack.
- **Hand-written `.fotxt` entries.** A text file follows the `ConfigFile` grammar, so an entry is one logical line. Write a line break inside a text as `\n`; a literal line break inside quotes fails with `Quoted text value is not closed, a line break inside a text is written as \n`. Wrap a long entry with a trailing ` \`, which joins the lines with one space and adds no line break. A `[Section]` header and a `Key += Value` line fail the bake; write the text whole in one entry, and repeat the complete key only to add a variant.
- **`TextPack::LoadFromString`.** Removed. Native code that loaded raw text calls `text_pack.LoadFromFotxt(source, collection, source_name)` instead of `if (!text_pack.LoadFromString(source, collection)) { ... }`; the collection name is now required (an empty name throws `Text pack collection name is empty`) and failure throws `TextPackException` instead of returning `false`. Code that needs entries without a `TextPack` calls `ParseFotxt`. Detection: `git grep -n "LoadFromString"` in `Source/`, `SourceExt/` and native extensions; the old call no longer compiles. `LoadFromBinaryData`, `LoadFromMap` and `LoadFromResources` are unchanged.
- **Prototype text packs.** Old meaning: Item, Critter, Map and Location prototypes baked their `$Text` into `Items`, `Critters`, `Maps` and `Locations`, every other non-exported entity type with prototypes into `Protos`, and `Protos` was always emitted. New meaning: `Baking.ProtoTextPacks` names the pack of every type, the Engine default covers only the four built-in types, and only named packs are emitted. A project whose own entity types have `$Text` and relied on the `Protos` fallback adds them to its main config, keeping the old pack name so runtime keys and lookups stay valid: `Baking.ProtoTextPacks = Item:Items Critter:Critters Map:Maps Location:Locations Gizmo:Protos`, one `Type:Protos` entry per such type. Detection: the bake fails with `Prototype <Type> <Name> has texts but Baking.ProtoTextPacks names no text pack for its type`, and `fo_formats.py protos` reports `MISSING_TEXT_PACK`. A project whose own types have no texts needs no change; with no type mapped to it, the empty `Protos` pack is no longer baked.
- **Prototype texts in raw files.** New capability; existing raw files keep their meaning, because without a binder every raw entry stays in the pack its file names. A project that wants prototype texts in raw files picks its own key convention and registers a binder in `SetupBakersHook`: `ctx->GetTextRules().SetRawTextBinder(...)` returning `RawTextKind::ProtoText` with the type, name, `Key2` and `Key3` it reads from the entry, for example from `Item Knife Desc = "..."`. A bound entry may live in any raw text file of the resource pack that bakes the prototypes; its runtime key does not change. Other entries of a `Baking.ProtoTextPacks` pack file stay auxiliary pack keys; such an entry that repeats a prototype text key fails with `Raw text entries of pack <Pack> language <language> repeat prototype text keys` and must be bound (or removed). A bound entry repeating the same prototype's `$Text` language, `Key2` and `Key3` fails the bake: remove one of the two declarations, and override an inherited parent value in the child instead. A bound entry in a resource pack without `ProtoText` fails the bake; move it next to the prototypes. After changing the binder alone force the bake (`Baking.ForceBaking`), because the incremental check sees file write times, not rule code. Search: `fo_formats.py protos --text-rules <module>` with a module that mirrors the binder reports `TEXT_COLLISION`, `UNMAPPED_TEXT_TYPE`, `UNKNOWN_TEXT_PROTO`, `RAW_TEXT_INTERSECTION` and `MALFORMED_ENTRY` in `issues`.
- **`fo_formats.py` API.** `ResolvedPrototype.texts` and `ResolvedPrototype.text_sources` are removed; call `load_project_prototype_texts(config, prototypes)` (or `collect_prototype_texts(prototypes, raw_packs, languages, text_packs=parse_proto_text_packs(...), rules=load_text_rules(...))` over `parse_fotxt` packs; pass `rules=` to both when the project binds raw entries to prototypes) once and then `prototype_text_entries(prototype, texts, languages)` per resolved prototype, or `bake_prototype_text_packs(resolved, texts, languages)` for the combined packs and their issues. `PROTO_TEXT_PACKS`, `PROTO_TEXT_FALLBACK_PACK`, `PROTO_TEXT_PACK_NAMES` and the `AMBIGUOUS_TEXT_PROTO` code are removed: read the mapping with `project_proto_text_packs(config)` or `parse_proto_text_packs(declarations)`; `proto_text_pack(source, text_packs)` takes the mapping. `TextEntry` adds `key3` and `key4` (pass `text`, `path` and `line` by keyword), `TextPack` adds `path`, and malformed entries are reported with code `MALFORMED_ENTRY` and the Engine diagnostics. Tools reading `protos` JSON must read `texts[<language>]` as a list of `{key2, key3, text, path, line}` and may read `warnings`; `text` JSON entries add `key4`. Detection: `git grep -n "\.texts\b\|text_sources\|prototype_text_entries\|PROTO_TEXT_\|AMBIGUOUS_TEXT_PROTO"` in project tools.
- **`check_text_packs.py` keys.** Baselines and tools that match finding keys must rewrite `{Key1}{Key2}` as `Key1 Key2` (and `{Key1}{}` as `Key1`); otherwise the old entries no longer suppress their findings and each is reported as `stale-exemption`. Rule names and line numbers are unchanged.
- **`ConfigFile` consumers.** No migration: `ConfigFileOption::CollectEntries` is opt-in, and existing options, sections and key maps keep their meaning.
- **Regeneration and bake order.** Convert all raw `.fotxt` files and update any `check_text_packs.py` baseline, rebuild the `Baker` and every native consumer of `TextPack`, run `python Engine/BuildTools/check_text_packs.py` if the project uses it, then rebake all resource packs with text or prototypes. Raw file write times invalidate the affected text and prototype packs, so no manual cache removal is needed.
- **Data, network and rollback.** No persisted data, `MigrationRule`, save, network compatibility marker, Managed ABI identity, updater or resource schema changes; baked text packs keep their binary format and, for converted input without new collisions, their content. Mixed versions only matter at bake time: an older baker cannot read converted files and a newer one rejects brace files. Roll back by restoring the previous Engine revision together with the pre-conversion raw files.
- **`Baking.ClientTextCollections`.** Old meaning: `Baking.ServerTextCollections = A B` listed the collections baked for the server alone, and every other collection went to the client packs. New meaning: `Baking.ClientTextCollections = X Y` lists the collections written to the client packs and every other one is baked for the server alone; an empty list sends no collection to clients, which is the safe default for a new collection. Detection: a main config without `Baking.ClientTextCollections` fails the bake with `Uninitialized server setting Baking.ClientTextCollections`, a leftover `Baking.ServerTextCollections` only appears in the log as `Unknown setting`, and a managed script that reads `Settings.Baking.ServerTextCollections` no longer compiles. Steps: in the main config and every profile replace the key with `Baking.ClientTextCollections` listing every collection that client scripts, the GUI or the mapper look up in the client packs (the previous client set is every collection the project bakes minus the old server list); in managed code test `Settings.Baking.ClientTextCollections.Contains(collection)` with the opposite polarity; rebake every resource pack, since the list is part of the bake selection; a collection that is not listed keeps working for the player only through a typed `TextPackKey` that the server delivers, so list a collection that the client reads by a key it builds itself. Data, network and rollback: no persisted data, `MigrationRule`, network compatibility marker, Managed ABI identity or baked file format changes; an older client and server exchange the same `NetMessage::TextList`; rolling back the config and the Engine restores the previous split.
- **Excluded content and text filters.** Old meaning: every text pack baked every entry, including those keyed by content that `Baking.ExcludeContent` leaves out of the profile. New meaning: an entry the binder binds to an excluded prototype is left out of every pack and is no error, and the text filters a project adds with `TextBakingRules::AddTextFilter` leave out the entries they reject from every pack written through `BakingContext::WriteTextPack`; `IsProtoNameExcluded(*output.Excluded, key.Key1.as_str())` tests a first key part against the excluded prototypes and records of any type. Without filters nothing is left out, so no project change is required. Detection: a project text baker that writes its packs with `WriteData(GetTextOutputName(...))` instead of `WriteTextPack` bypasses the filters. Steps: add a filter for every pack whose first key part names an owning record whose texts must leave with it; write project text packs through `WriteTextPack`; rebake the affected packs. Data, network and rollback: no persisted data, `MigrationRule`, network compatibility marker, Managed ABI identity or baked file format changes; entries are left out at bake time only, and rolling back the project rules and the Engine restores the previous packs.
- **Acceptance.** An unconverted file must fail the bake with the removed-brace diagnostic, a literal line break inside quotes, a section header and a `+=` line must fail with their diagnostics, converted packs must bake to the same texts as before (apart from the CRLF multiline exception), an entry the project binder binds to a prototype must reach the named prototype and its descendants in every configured language, under its unchanged runtime key, verified in the project's text lookup or a visible client, every project type that has texts must be named in `Baking.ProtoTextPacks`, and a profile bake with `Baking.ExcludeContent` must leave the bound entries of excluded prototypes out of every pack without a bake error and leave out the entries the project's text filters reject, as the `TextFilter.*` report counters show, and with `Baking.ClientTextCollections` listing only some collections the unlisted ones must bake as `.fotxt-bin-server`, stay out of the client packs and the client resource set, and still reach the player through the server's typed `TextPackKey` delivery.
- No project migration is required: the methods are new, existing movement, persistence and wire formats are unchanged, and a reservation is runtime state that is never saved. Scripts that walked `Map.GetCritters` to find the movement end hexes of other critters may switch to `Map.IsMoveDestination`; a planner that also counted its own queued destinations reserves them with `Critter.ReserveMoveDestination`. The new exports enter `FO_COMPATIBILITY_VERSION`, so the server and client are rebuilt from this Engine revision together; existing script names, IDs and stored data keep their meaning.

## 2026.1.214-dev - 2026-12-10

### Fixed

- The push validation of `2026.1.212-dev` stopped on two checks that still expected the old `RemoteCall` shapes. The `MinimalMultiplayer` tutorial smoke and the `MinimalProject` starter smoke rejected every baked `RemoteCall` metadata entry as malformed because they expected arguments of three fields; they now accept the `type, nullable, name, limit count` records with their selector and value pairs. `BuildTools/tests/test_docs_scripting_foundations.py` expected the separate `Negative array size` and `Negative dict size` messages and now expects the `Negative collection size` check of `ClientDataValidation.cpp`.
- The exception-safety baseline lacked rows for two particle-wind helpers added with `2026.1.213-dev`, so `exception-safety --require-classified` failed with two markerless errors. `ApplyEffekseerExternalVelocity` is classified `NoThrow` (a plain setter on the live handle) and `ParticleSystem::ApplyWind` `Strong` (the runtime backend checks the velocity before it stores anything).
- The generated example configs of `MinimalMultiplayer`, `ContentShowcase`, `PackagingMatrix` and `MechanicsSandbox` lacked the `Render.ParticleWindResponses` setting added with `2026.1.213-dev`; they are regenerated, and the pinned symbol counts of `test_docs_api.py` (2694 explicit contract symbols) and `test_docs_description_translations.py` (5480 entries) follow the new setting.
- The text guide and text-format reference said FixedType sections with `HasProtos` contribute `Protos` texts. `ProtoTextBaker` registers no FixedType for prototype text, before and after this change, so such sections contribute no text; the documentation now says so and `fo_formats` matches it.

### Migration

- Only example smoke scripts, generated example configs, build-tool tests and the exception-safety baseline change; Engine APIs, formats and resources stay the same, so projects need no migration.

## 2026.1.213-dev - 2026-12-09

### Added

- Particle wind. `ParticleManager::SetWind(velocity)` sets a wind in map world units per second (+X screen right, +Y up, +Z toward the camera), and client scripts set it for sprite and model particles at once with `Game.SetParticleWind(float32 x, float32 y, float32 z)`; a non-finite component throws. The new `Render.ParticleWindResponses` setting lists the affected effects as `path,response` entries, where the response is the finite non-negative share of the wind; malformed or repeated entries fail particle manager construction. A listed effect's particles that already live in the world drift with `wind * response` on top of their own motion, while newborns still start at the emitter; calm air stops the drift without pulling particles back. `ParticleSystem::SetWindTransform` maps the wind into a system's placement space, and model particles receive their root's posed space, including the atlas camera tilt and pose scale.
- `ParticleRuntimeSystem::SetExternalVelocity(velocity)` drifts world-space particles in placement units per second. Effekseer applies it through the new `(FOnline Patch)` `Manager::SetExternalVelocity`, which adds the velocity to the global offset of particles bound `NotBind`, `NotBind_Root` or `WhenCreating`, so parent-bound particles move only with their parent; SPARK shifts its live particles before each simulation step.

### Migration

- Projects need no migration: `Render.ParticleWindResponses` is empty by default and the wind starts at zero, so particles behave as before. A custom `ParticleRuntimeSystem` backend must implement the new pure virtual `SetExternalVelocity`. Code that constructs `ParticleSystem` goes through `ParticleManager::CreateParticle`, whose signature is unchanged.

## 2026.1.212-dev - 2026-12-09

### Changed

- `///@ RemoteCall` structural limits moved from the whole call to the parts of its arguments. An argument may start with a bracketed list of limits, each `MaxCount N` (element count of a collection) or `MaxBytes N` (serialized size in bytes, including the 4-byte length or count prefix), optionally after a node: `Item.` for each array item, `Key.` and `Value.` for each dictionary key and value, and `Value.Item.` for each item of a nested array; for example `[MaxCount 256, Item.MaxBytes 4096] string[] entries` or `[MaxCount 16, Key.MaxBytes 64, Value.MaxCount 8, Value.Item.MaxBytes 128] string=>string[] tags`. A limit without a node bounds the argument itself, and on a collection its `MaxBytes` narrows the bound its counts give. A node must exist in the argument type and hold a value of variable size. A `Server` call must bound every level: each collection and nested array declares its count, and each string or ref-type value its own `MaxBytes`, so every call a client sends has a body ceiling; a `Client` call may leave nodes unbounded. A value is a positive integer or the `Group.Name` of an integer engine setting or `///@ Setting` that the receiving side can read; the receiver reads that setting from its own runtime configuration, so sub-configurations and command-line overrides apply. The server derives a call's body ceiling from these limits and checks it before allocating, together with `ServerNetwork.MaxRemoteCallPayloadSize`; the validator and both scripting decoders check each count and each key, value, item and nested-array size. The server verifies every inbound call's setting-backed limits in `InitNetworkingJob` and the client in its engine constructor; a setting that does not hold a positive integer stops startup with `SettingsException`.
- Native API: `RemoteCallDesc::MaxPayloadSize` and `RemoteCallDesc::MaxCollectionSize` are replaced by `RemoteCallDesc::ArgLimits`, one `RemoteCallArgLimits` per argument with `RemoteCallNodeLimits` `Arg`, `Key`, `Value` and `Item`, each holding `MaxBytes` and `MaxCount` as `RemoteCallLimit` records with a literal `Value` or a `SettingName`. The remote-call types and functions move from `Common.h` and `EngineBase.h` to the `RemoteCall.h` module, which replaces `RemoteCallWire.h`; its functions live in `namespace RemoteCall`. `RemoteCall::ResolveLimit`, `RemoteCall::ResolveArgLimits` (into `RemoteCallArgBounds`), `RemoteCall::GetMaxPayloadSize`, `RemoteCall::FindLimit`, `RemoteCall::IsArgBounded`, `RemoteCall::HasFixedWireSize`, `RemoteCall::ParseLimitValue`, `RemoteCall::LIMIT_SELECTORS` and `BaseEngine::VerifyInboundRemoteCallLimits` are new; `GetRemoteCallSimpleValueMinWireSize`, `WriteRemoteCallSimple` and `ReadRemoteCallSimple` become `RemoteCall::GetSimpleValueMinWireSize`, `RemoteCall::WriteSimple` and `RemoteCall::ReadSimple`; `ValidateInboundRemoteCallData` takes the receiving side's `GlobalSettings`.
- Metadata: every `RemoteCall` argument record is `type, nullable, name, limit count` followed by a `selector, value` pair per declared limit, such as `Item.MaxBytes 4096`, and the call-level `Limits` trailer is removed. `METADATA_FILE_VERSION` is 7 and the compatibility marker is bumped. `BuildTools/docs_metadata.py` emits schema version 4: each `arguments[]` entry carries `limits` as an object from declared selector to an integer or setting name, the call-level `limits` object and the Markdown `Limits` column are removed, and the declaration writes the bracketed argument limits back.

### Fixed

- `BuildTools/docs_metadata.py` failed on every Managed C# remote call with `RemoteCall subsystem hint has an unsupported script extension: cs`. Since `2026.1.196-dev` the baker stores the bare backend `cs` instead of the source file name for a Managed declaration, but the decoder still recognized Managed calls by a `.cs` file suffix. It now treats the hint `cs` as Managed C# and a `.fos` file name as AngelScript; any other hint is still rejected.

### Migration

1. Introduced in this version, after `2026.1.211-dev`. It affects every `///@ RemoteCall` declaration with `MaxBytes` or `MaxCollectionSize` after `)` and every `///@ RemoteCall Server` declaration with a string, ref-type or collection argument in AngelScript and Managed C# sources, native code that reads `RemoteCallDesc::MaxPayloadSize` / `MaxCollectionSize`, builds a `RemoteCallDesc` or calls `ValidateInboundRemoteCallData`, hand-written `RemoteCall` metadata records in tests, and consumers of the generated `project-remote-calls` JSON.
2. Old meaning: `MaxBytes N` bounded the whole serialized body and `MaxCollectionSize N` the element count of every collection level of the call; `0` or omission meant no limit. New meaning: each limit bounds one node of one argument. Whole-argument `MaxBytes` keeps its unit (serialized bytes including length and count prefixes); `MaxCount` replaces `MaxCollectionSize` and bounds only the level it names, so the outer dictionary and its nested arrays take separate counts (`MaxCount`, `Value.MaxCount`); `Key.MaxBytes`, `Value.MaxBytes`, `Item.MaxBytes` and `Value.Item.MaxBytes` bound each key, value or item on its own. The wire encoding does not change. Omission still means unbounded for a `Client` call, but a `Server` call may no longer leave any level unbounded, a whole-argument `MaxBytes` no longer satisfies a collection of a `Server` call, and `0` is rejected in source. A call whose arguments all have a fixed size is now bounded by its exact size without any declaration. The call-level form and the shared count are removed because one budget let a short field borrow the allowance of a long one and left unclear whether a limit applied to a collection or to each of its elements.
3. Detection: `grep -rnE '///@ RemoteCall .*(\) *(MaxBytes|MaxCollectionSize)|MaxCollectionSize)'` over every script source directory, including generated and test sources. A limit after `)` fails the bake with `Invalid RemoteCall codegen tag: unexpected tokens after ')', declare limits per argument as [MaxCount N, Item.MaxBytes N] before its type`; `MaxCollectionSize` fails with `unknown argument limit`; a limit on a node the type lacks or has of fixed size fails with `names no value of variable size or collection`. A `Server` call with an unbounded level fails with `Invalid RemoteCall codegen tag: a Server remote call needs MaxCount on every collection level and MaxBytes on every string or ref-type value` and names the call and the first such argument; list the candidates with `grep -rnE '///@ RemoteCall Server .*(string|any|\[\]|=>)'`. Native consumers fail to compile on the removed fields, and metadata baked by an older Engine fails with `Baked metadata file version does not match the engine, resources must be rebaked`. A project with no match and no native remote-call code is unaffected apart from the rebake.
4. Transformation: delete the options after `)`. Rename `MaxCollectionSize` to `MaxCount` on each collection argument it was meant to bound; for a dictionary of arrays add `Value.MaxCount` for the nested arrays. Split the old `MaxBytes` budget between the arguments by each one's largest legitimate serialized size, and drop it when every argument has a fixed size. Give each string or ref-type value of a `Server` call its own `MaxBytes`: `[MaxBytes N]` on a string argument, `Item.MaxBytes` on the items of `string[]` or a ref-type array, `Key.MaxBytes` / `Value.MaxBytes` on dictionary keys and values, `Value.Item.MaxBytes` on the items of nested arrays; size a string by its UTF-8 bytes plus the 4-byte length prefix, not by a character count. For example `///@ RemoteCall Server Submit(int64 id, string[] lines) MaxBytes 65536 MaxCollectionSize 256` becomes `///@ RemoteCall Server Submit(int64 id, [MaxCount 256, Item.MaxBytes 4096, MaxBytes 65528] string[] lines)`, `///@ RemoteCall Server Ping(int32 id) MaxBytes 4` becomes `///@ RemoteCall Server Ping(int32 id)`, and an unbounded `///@ RemoteCall Server Say(string text)` becomes `///@ RemoteCall Server Say([MaxBytes 4096] string text)`. When a limit repeats a configured value, name the setting instead: `[MaxCount Batch.MaxEntries, Item.MaxBytes 4096] string[] lines`; it must be an integer engine setting or a `///@ Setting` whose target is `Common` or the receiving side. Native code: include `RemoteCall.h` instead of `RemoteCallWire.h` and call `RemoteCall::WriteSimple`, `RemoteCall::ReadSimple` and `RemoteCall::GetSimpleValueMinWireSize` instead of `WriteRemoteCallSimple`, `ReadRemoteCallSimple` and `GetRemoteCallSimpleValueMinWireSize`; replace `call.MaxPayloadSize` with `RemoteCall::GetMaxPayloadSize(call, settings)`, where an empty result means unbounded; read an argument's limits with `RemoteCall::ResolveArgLimits(call.ArgLimits[i], settings)`, whose `Arg.MaxBytes`, `Arg.MaxCount`, `Key.MaxBytes`, `Value.MaxBytes`, `Value.MaxCount` and `Item.MaxBytes` are `0` when unbounded; give every hand-built `RemoteCallDesc` exactly one `ArgLimits` entry per argument; pass the receiving side's settings as the new last argument of `ValidateInboundRemoteCallData`. Hand-written metadata records drop the `"Limits", "0", "0"` tail and add, after every argument's type, nullability and name, the limit count and its pairs, such as `"0"` or `"1", "MaxCount", "8"`. Tools that read the generated catalog read `arguments[].limits` keyed by selector instead of the call-level `limits`.
5. Rebuild the Engine and the baker, rebake server and client metadata from the same sources, regenerate the remote-call catalog with `python Engine/BuildTools/docs_metadata.py --root . --metadata <server .fometa> --metadata <client .fometa> --write`, then compile both scripting backends and every role.
6. Persisted data does not change; no data migration or `MigrationRule` is needed.
7. The metadata layout changed and the compatibility marker is bumped, so server and client must come from the same Engine revision and the same bake and are deployed together. Call names, argument order, types, nullability and the argument wire encoding do not change. Rollback is the previous Engine with the previous declarations and bake.
8. Acceptance: the old syntax and a `Server` call with an unbounded level fail the bake; a count, key, value, item, nested array or argument over its own limit is rejected with `ClientDataValidationException` and disconnects only its sender; a setting-backed limit follows the runtime configuration; a setting that does not hold a positive integer stops server and client startup.

## 2026.1.211-dev - 2026-12-09

### Fixed

- Any update-file request and any remote call refreshed the pre-login progress clock of `ServerNetwork.LoginTimeout`, so a peer could keep an unauthenticated slot indefinitely by replaying one cheap updater range or repeating a failed authentication call. Only the handshake and update-file bytes the connection has not been served yet now count; successful authentication still ends pre-login tracking. `ServerConnection::RegisterUpdateFileProgress()` keeps the served ranges per connection as an ordered, bounded set: past 1024 disjoint ranges a new one absorbs the gap to its neighbour, so peer-chosen offsets cannot grow memory or the per-request cost. `ServerConnectionCountsOnlyNewUpdateBytesAsLoginProgress` and `ServerConnectionBoundsServedUpdateRanges` cover it.

### Migration

- Projects require no migration. A pre-login flow that relies on repeated remote calls to stay connected, such as several failed authentication attempts, must now succeed within `ServerNetwork.LoginTimeout` of the handshake or the last new update data; raise the setting if a project's login screen keeps a connection open longer.

## 2026.1.210-dev - 2026-12-09

### Fixed

- The push validation of the previous step still stopped on two checks that run after the ones it had fixed. `Check formatting` found two files that `clang-format` rewrites (the `log_stale_update` lambda in `ServerEngine::Process_Property()` and a blank line in `Test_ModelAnimationPoseProcedural.cpp`), and `Validate documentation` ran `validate_project_interface.cmake`, which still expected 64 CMake options instead of the 65 that `FO_PERSISTENT_CRITTER_POSITION` brings. Both are corrected; the exception-safety baseline keeps its hashes because the audit ignores layout.

### Migration

- Only formatting and a build-tool test change; Engine APIs, formats and resources stay the same, so projects need no migration.

## 2026.1.209-dev - 2026-12-09

### Changed

- The `glob` dependency of `BuildTools/angelscript-debugger` is bumped (Dependabot #262). That update was merged as its own commit without a version step, so the master publication check (`master must increment minor by one`) failed on it; this step carries the increment.

### Fixed

- `Validate documentation` failed on the model-format test after the `Seat`, `SeatIk`, `IkChain` and `SteerBone` descriptions were added: it still pinned 33 token groups and 60 parser tokens. It now expects 37 and 64.
- The native layout check rejected a three-line comment in `Source/Tests/Test_PathFinding.cpp`; it is shortened to the two-line limit.
- The native safety audits stopped on the mounted-rider step: `exception-safety --require-classified` found 31 unclassified or changed bodies and the smart-pointer audit a `.get()` comparison of two wrappers in `ModelInstance::UnmountModel`. The baseline rows are re-derived for the mount, IK, steering and path-price functions, and the comparison uses the wrappers directly.
- The smart-pointer audit rejected `ServerEngine::Process_Property()` after the property write authorization step: `target_cr = controlled_cr` read as a raw-pointer assignment to a `refcount_nptr` because `controlled_cr` was declared with `auto`. The local now spells out `refcount_nptr<Critter>`, and the exception-safety baseline row of `Process_Property` carries the new body hash at the same `Basic` level.
- `test_docs_api.py` and `test_docs_description_translations.py` pinned the API symbol and generated-description counts (2690 explicit contract symbols, 5475 entries); the pre-login session limits of the previous step bring them to 2692 and 5477, and the CMake option of the persistent critter position step raises the description inventory to 5478 (88 CMake entries) and `test_docs_cmake.py` to 65 options.

### Migration

- Only unit tests, audit baselines and a developer-tool dependency change; Engine APIs, formats and resources stay the same, so projects need no migration.

## 2026.1.208-dev - 2026-12-09

### Fixed

- `Process_Property()` wrote a client property into a critter, item, map or location that the player job did not cover: the job holds only the player and its controlled critter, so a write to another critter, an item, the map or the location raced the worker that owned it. The handler now syncs the player with the target and the map and location the target belongs to, then rechecks the claimed relationship before it writes; a target that changed in between is a logged, ignored stale update.
- A `MapItem` write accepted any item by id, including an item in a critter's inventory or one hidden from players, so a client that learned the id of another player's item could change its `ModifiableByAnyClient` properties. The item must now be a visible item on a map hex of its map.
- The property metadata checks (disabled, virtual, not synced, not public sync, not client-writable) now run before the target is looked up, so a forbidden write is refused even when its target no longer exists.

### Migration

- Projects require no migration. A client that wrote `ModifiableByAnyClient` properties of map items through an inventory item id, or of hidden map items, now has those writes ignored and logged as stale updates.

## 2026.1.207-dev - 2026-12-08

### Added

- `ServerNetwork.HandshakeTimeout` (default 15000 ms) is an absolute deadline from transport creation until the secure and application handshakes complete. Nothing extends it, so a peer that never completes the handshake releases its pre-login slot within seconds instead of the minutes `LoginTimeout` allows between authentication and update steps. Expiry records `DisconnectReason::LoginTimeout`; zero disables the deadline. `ServerConnectionHandshakeTimeoutIsAbsolute` covers it.
- `ServerNetwork.MaxPreLoginConnections` (default 100) caps sessions that have not logged in. Over the limit a new connection is rejected at accept, before `ServerConnection`, RPC state, `Player` and worker-job allocation, so unauthenticated peers cannot consume the capacity left for established players. The rejection log line now also reports the pre-login count and limit.

### Changed

- Server admission defaults are bounded: `ServerNetwork.InactivityDisconnectTime` 0 → 60000 ms, `LoginTimeout` 0 → 300000 ms, `MaxConnections` 0 → 1000, `MaxPlayers` 0 → 900 and `NewConnectionRatePerSec` 0 → 20. Previously a server with default settings kept any number of silent pre-login sockets indefinitely. Zero still selects the unlimited policy for each setting.
- `ServerEngine::ShouldAcceptConnection` takes the current pre-login count and the pre-login limit after the existing connection and player arguments.
- The activity and login-progress clocks of a connection start when its transport is created, not on its first worker pass.

### Fixed

- The per-source connection-rate table refused nothing when full: after dropping buckets of past seconds it still inserted every new source, so distinct sources within one second grew it without bound. At its fixed capacity of 50000 sources it now refuses new source identities until their window rolls over; known sources keep their buckets.

### Migration

- Projects that relied on the unlimited defaults set the values they need explicitly in their configuration; `0` restores the previous unlimited behavior of each setting. Check servers expecting more than 900 players or 1000 connections, load tests and bot farms that open more than 20 connections per second or more than 100 pre-login sessions from one host, and clients whose handshake can take longer than 15 seconds.
- Handlers of `DisconnectReason::LoginTimeout` now also see the expired handshake deadline; the value and its number are unchanged.
- Callers of `ServerEngine::ShouldAcceptConnection` pass the pre-login count and `ServerNetwork.MaxPreLoginConnections`.

## 2026.1.206-dev - 2026-12-08

### Fixed

- A connected client could flood the server log through `NetMessage::UnresolvedHash`. Every report of a hash the connection could resolve wrote a `could not resolve delivered hash` warning, and such hashes include everything baked into the client packs, so repeating one value wrote a line per message without limit. Reports of hashes the server never sent were already bounded to 1000 distinct values per server, but one connection could fill that set alone. `ServerConnection::TryRegisterHashReportLog` now gives each connection four report warnings shared by both kinds; later reports are still processed, and a delivered hash is still answered with its string, but they write nothing. `ServerConnectionBoundsHashReportLogs` and `ServerBoundsUnresolvableHashReportsPerConnection` cover the budget.
- `ServerConnectionBoundsQueuedUpdaterOutput` expected the second updater response at the start of the next transport batch, but the ping answer it queues first leaves first, so the test always failed on its message id. It now reads that ping answer before the response.

### Migration

- Projects require no migration: the wire protocol and the answers are unchanged, and only repeated report warnings of one connection are dropped. Look for the first warnings of a connection when diagnosing a delivery that missed its hash.

## 2026.1.205-dev - 2026-12-08

### Added

- Playback speed and pose weight for sprite animations. `Sprite::SetSpeed(speed)` sets a playback rate multiplier (finite, `>= 0`; `1` keeps the authored timing, `0` holds the pose) that persists across later `Play` calls; `SpriteSheet` scales its elapsed frame time by it. `Sprite::SetWeight(weight)` sets the `0..1` share of the clip pose over the rest pose for sprites that have one, such as skeletal sprites of an embedding project; the base implementation and `SpriteSheet` ignore it. Both default to `1`.
- Client `Item.SetAnimSpeed(float32 speed)` and `Item.SetAnimWeight(float32 weight)` forward to the map item's sprite and keep the values across picture changes, as `ItemHexView` already keeps the phase and direction; a script error rejects a non-finite or negative speed and a weight outside `0..1`. Items outside the map view ignore both calls.

### Migration

- Projects need no migration: existing sprites keep speed and weight `1`, so playback is unchanged. A project sprite factory may override `SetSpeed`/`SetWeight` to support them.

## 2026.1.204-dev - 2026-12-08

### Changed

- The SQLite provider of `Server.DbStorage` is named `SQLite` instead of `DbSQLite`, matching `JSON`, `Mongo` and `Memory`: a file-backed SQLite database is configured as `SQLite <directory>`. `DbSQLite <directory>` is no longer recognized and fails with `Wrong storage options`.

### Fixed

- MongoDB credentials no longer reach startup diagnostics. `Server.DbStorage` holds the full connection string (`Mongo mongodb://user:password@host/... <database>`), and three paths could print it: the command-line override log wrote `Set Server.DbStorage to <value>`, `ConnectToDataBase` logged the first word of any value as the provider and put the whole value into the `Wrong storage options` exception, and `DbMongo` copied the driver's parse message, which can quote the host and option values, into `DbMongo Failed to parse URI`. `Common.SecretSettingTokens` now includes `dbstorage`, and `GlobalSettings::IsSecretSettingName` masks `Server.DbStorage` even when a project replaces that list. `ConnectToDataBase` logs only the known provider names `JSON`, `SQLite`, `Mongo` and `Memory` and throws `Wrong storage options` without the value. The Mongo parse failure carries only the driver's error domain and code. Unit tests feed canary credentials through each path and check that none reaches the log or an exception message.

### Migration

- Replace `DbSQLite <directory>` with `SQLite <directory>` in every `Server.DbStorage` value: configs, sub-configs, command lines and test or tool launchers. The storage directory and its `Storage.sqlite` stay as they are and need no conversion.
- The redaction needs no migration. A project that sets its own `Common.SecretSettingTokens` keeps `Server.DbStorage` masked without listing it. Diagnose a rejected storage string from its configured value, not from the log; a Mongo URI parse failure reports the libmongoc error domain and code.

## 2026.1.203-dev - 2026-12-07

### Fixed

- A legitimate updater client could be disconnected with `UpdaterError` when a ping answer was still waiting in its connection's queue as a full `UpdateFileData` response was written. The pre-login output ceiling introduced with the queue bound was frozen at exactly the bytes already waiting plus one maximum response, but the `Ping` answer and `TimeSync` that the server writes into the same plaintext queue count against it, so a response of the full portion size overflowed by a few dozen bytes whenever the transport had not yet sealed them (the integration test `ClientUpdaterKeepsConfirmedBytesWhenTheUdpServerDropsAndResumesOnTheNextRun` failed on slow runners). The ceiling now also leaves `ServerConnection::UPDATE_OUTPUT_CONTROL_RESERVE` (1024 bytes) for such control messages; a client that keeps writing control messages beyond it, or a second response that does not fit, is still closed. The queue-bound unit test pins both sides: a pending control message next to a full response is accepted, and one larger than the reserve is rejected.

### Migration

- Projects require no migration: the wire protocol, settings and persisted data are unchanged, and the updater-only ceiling only becomes 1024 bytes larger.

## 2026.1.202-dev - 2026-12-07

### Fixed

- `validate_package_interface.cmake` still expected six package targets, but the sprite-geometry change added the `GeometryViewer` target to `PackageInterface.json`, so `Validate documentation` failed with `Unexpected package interface dimensions`. The check now expects seven targets.

### Migration

- Only a build-time test changes; Engine APIs, formats and resources stay the same, so projects need no migration.

## 2026.1.201-dev - 2026-12-07

### Fixed

- A client could make the server hold unbounded memory before login by sending update requests and not reading the answers: every `UpdateFileData` response of up to `Network.UpdateFileMaxPortionSize` bytes was appended to the connection's plaintext output buffer without a ceiling. The first response now freezes that pre-login connection's ceiling at the bytes already waiting plus one maximum response (`ServerConnection::QueueUpdateFileData`), the transport may hold one more sealed batch while it waits, and a response that does not fit logs a warning and closes the connection with `UpdaterError` instead of growing the buffer. `NetOutBuffer` gained an optional maximum length checked before any growth, and a successful login clears the updater-only ceiling before player state is written. The same change makes a message rejected at its start leave no half-written header behind in the output buffer: `OutBufAccessor` now rolls it back, so the next message on that connection starts cleanly.

### Migration

- Projects require no migration: the wire protocol, settings and persisted data are unchanged. A client that requests the next portion only after receiving the previous one, as the stock updater does, never reaches the ceiling. Code that calls `Player::Send_UpdateFileData` directly now passes the portion limit and must handle its `bool` result, which is `false` when the response did not fit.

## 2026.1.200-dev - 2026-12-07

### Fixed

- The unity build of the unit tests failed with an ambiguous `MakeClientEngine`: `Test_AngelScriptClientServerIntegration.cpp` and `Test_ClientServerIntegration.cpp` bring `TestClientServerIntegration` into file scope, and once the unity batches grouped them ahead of the client engine tests, the unqualified one-argument call in `Test_ClientEngine.cpp`, `Test_ModelMeshGenerationException.cpp` and `Test_AngelScriptClientEngine.cpp` matched both helpers. The calls are now qualified with `ClientEngineTests::`, as the integration tests already qualify theirs.
- The description-translation inventory test still expected the entry counts from before the sprite-geometry documents and API entries; it now expects 5461 entries (`api` 2687, `image-format` 255, `map-format` 224, `package` 71, `prototype-format` 202).
- The documentation tests lagged behind the sprite-geometry documentation: the legacy routes `Docs/FrontendAndRendering.md`, `Docs/BakingPipeline.md`, `Docs/MapperManual.md` and `Docs/MapperTools.md` now carry the new sections (Single-angle sprite loading, Strips of items with sprite geometry, Sprite geometry index, Sprite geometry items with its subsections, Geometry viewer) that their route tests require, the API model test expects 2684 explicit contract symbols (2683 experimental, 1 internal), and the image-format cache test matches the reworded cache key sentence (hashed path, `AtlasType` and the baked direction index).
- The generated example configs of Minimal Multiplayer, Content Showcase, Packaging Matrix and Mechanics Sandbox lacked the new `Baking.FootprintCoverage` setting, so their `generate_config.py --check` reported them stale. They are regenerated with their own generators.
- `CritterPreviewSprite.cpp` sized its layer set with `MODEL_LAYERS_COUNT`, which `Rendering.h` declared only for builds with 3D models, so an example built with `FO_ENABLE_3D=0` (the Linux validators of Minimal Multiplayer and Mechanics Sandbox) stopped at `ClientLib`. The constant now follows the always-defined `FO_MODEL_LAYERS_COUNT` and is declared in every build; the model-only limits stay under `FO_ENABLE_3D`.
- Five native files left unformatted by the sprite-geometry change (`Test_Mapper.cpp`, `Test_ServerMapOperations.cpp`, `Test_SpriteGeometry.cpp`, `GeometryViewer.h`, `Mapper.cpp`) are formatted with `format-source`, so `Check formatting` finds no diff.

### Migration

- Unit tests, native formatting, example configs, legacy documentation routes and one build-only constant; the Engine API, formats and resources stay as they are, and the project needs no migration.

## 2026.1.199-dev - 2026-12-07

### Added

- Object geometry for `.fofrm` sprites. A root `GeometryBox = Width Depth Height` in map world units, with at least one `[DirAngle N]` section (degrees `0..359` in `mdir` terms, up to 255 per descriptor), bakes into one sprite whose directions are the angles in ascending order. The new `SpriteGeometry` baker computes the map footprint of each angle and writes one `SpriteGeometry/<PackName>.foinfo` index per resource pack. `Baking.FootprintCoverage` (default `50`, valid `1..100`) is the percent of a map cell the box base must cover for the cell to join the footprint.
- Optional yaw of the fofrm box: `GeometryBox = Width Depth Height [Yaw]`. `Yaw` is a finite angle in degrees in the `mdir` convention (clockwise, default `0`), normalized into `0` up to but excluding `360`. It is a constant turn of the box base against the facing, so art whose ground rectangle stands crooked keeps angle keys equal to the facing: the base of `[DirAngle A]` stands at `A + Yaw`, and the footprint search, coverage, strips, the Mapper box and footprint layers and the Mapper warnings all use that base, and the Mapper Inspector shows a `Box yaw` row for a turned box. `SpriteGeometryBox` gains `Yaw` and `SpriteGeometryHelper` gains `NormalizeBoxYaw`; the `SpriteGeometry` index stores the yaw as an optional fourth number of `GeometryBox`, written only when it is not `0`.
- Directed `Game.LoadMapSprite(hstring picMap, mdir dir)` on the client. For a picture with sprite geometry it loads the angle that serves `dir`, with the same nearest-angle rule as an item, so a script preview shows the angle of the facing instead of the angle nearest to 0. `Map.DrawMapSprite` adds the screen shift of that angle to the holder `Offset`, as `ItemHexView` does for a placed item, so a ghost drawn at a hex lines up with the item. A picture without geometry ignores `dir`. Native: `ClientEngine::AnimLoad(name, atlas, dir)` and `ClientEngine::AnimGetScreenShift(animId)`.
- `Item.Dir`, a persistent `mdir` facing for map items, with a prototype default. It is read-only for scripts: it changes only through `Map.AddItem(hex, dir, ...)` and `Game.MoveItem(item, map, hex, dir)`, which are new overloads. The `AddItemOnMap` message carries the direction.
- Footprint script API: `Item.GetFootprintHexes()` (server and client), `Map.GetItemFootprintHexes(proto, hex, dir)` (server and client), `Map.GetStaticItemFootprintHexes(staticItem)` (server), `Game.GetSpriteAngles(picMap)` and `Game.ResolveSpriteAngle(picMap, dir)` (all sides), and server `Game.GetDistance` overloads for a critter and a `StaticItem` in both orders. Native `GeometryHelper::GetDistanceToHexes` returns the distance to the nearest hex of a set.
- Server `Item.GetFootprintHexes()` also reports the footprint of a static item, including one of `Game.GetStaticItemsForProtoMap` with no live map, because static map loading assigns the footprint before it registers the item. In Managed C# `StaticItem` inherits the method from `AbstractItem`, so no new method exists and no script changes; AngelScript's `StaticItem` has no methods and keeps `Map.GetStaticItemFootprintHexes`. Only the method description changed.
- `Game.GetContactHexes(a, b, aHex, bHex)` for the same argument pairs as `GetDistance` on the server and the client. It returns the `GetDistance` value and the two hexes the distance is measured between: a footprint hex or the body hex of a critter nearest to the other side, one shared hex when the entities overlap. `GetDistance` is computed from the same contacts. Native `GeometryHelper::FindNearestHexes` and `GeometryHelper::GetBodyContactHex` back it.
- Native `ItemFootprint` resolves the footprint of an item for the server, the client and static map loading. `ResourceManager::LoadSprite(path, atlas, dir)` loads one angle of a sprite with geometry.
- Strip drawing of standing items with sprite geometry. `ItemFootprint::GetStrips(metadata, picMap, hex, dir, mapSize)` returns one `ItemStrip {Hex, Left, Right}` per baked strip (nothing without geometry or with a single-strip angle), `ItemHexView::GetStrips(hex)` applies it to standing items with a region-drawable sprite only (not tiles, roofs, `DrawFlatten` items, models or direct-draw sprites; the tile and flat rule is `ItemFootprint::IsCutIntoStrips`), and `MapView::DrawHexItem` creates one clipped map sprite per strip at the screen position of the origin field, ordered, lit and cut by the transparent egg through the strip's own hex. `MapSprite::SetClipX`, `GetClipX`, `GetClipMapX` and `ResetClipX` hold a `[left, right)` range of map pixels from the hex centre. `SpriteManager::DrawSprites` draws it as one region quad of the current frame through the new `AtlasSprite::FillRegionData` overload with left and right edge colours, `AtlasSprite::FindAtlasFrame` resolves a sprite sheet to its current atlas frame, `AtlasSprite::FindRegionDrawable` adds the `IsRegionDrawable` decision that the map clip path and the strips use, models, direct-draw sprites and other sprites that are not region-drawable (`AtlasSprite::IsRegionDrawable`) get no strips and ignore a clip, and `MapView::GetItemAtScreen` rejects pixels outside it. `SpriteGeometryHelper::GetWalkOrder` is public.
- Mapper rotation for sprite-geometry items. `R` and `Shift+R` and a Rotate button in Controls step the selected items to the next or previous baked angle as one undo entry that replays exactly the rotated items, and in placement mode they choose the `Dir` of the item to place (`MapperEngine::RotateSelectedItems`, `CanRotateItems`, `PlaceItemDir`).
- Mapper sprite-geometry layers. `SpriteGeometryOverlay` builds the box, footprint (coverage percentages; occupied, touched and outside-map hexes), strips and exploded-strips layers (`SpriteGeometryLayer`), toggled in the View menu and in Controls and drawn between the map and the interface; their ImGui labels draw over the script interface. The Inspector lists the baked, set and effective angles, the footprint source and the shift, warns about a manual `MultihexLines` footprint (labelled `Manual MultihexLines`) and a sprite more than 25% outside the box projection (one console line for a single selection, one summary for a bulk selection with warnings on more than one item, including `Game.SelectEntities`; the summary is printed when the outermost batch ends), and the palette previews every angle of the active prototype. Selections made together form a batch (`MapperEngine::BeginSelectionBatch`, `EndSelectionBatch`; batches nest). `RunSelectionBatch(body)` runs a body as one batch and ends it explicitly on success so errors propagate, while a failing body leaves no pending state. `SpriteGeometryOverlay::BuildAngle` builds the same layers for a prototype angle without a map.
- Reusable sprite-geometry API for tools. `SpriteGeometryOverlay` lives in the client library (`Source/Client/SpriteGeometryOverlay.*`), so Mapper and GeometryViewer share one implementation. `BuildPicture(metadata, picture, angleIndex, boxOverride, coverageOverride, layers)` builds the layers of a picture angle without an item or a map, and an override recomputes the angle with the baker algorithm (`SpriteGeometryHelper::ComputeAngle` for the box and the `Baking.FootprintCoverage` percent); `ResolvePicture` returns the whole `SpriteGeometry` of a picture with every angle recomputed the same way. `BuildProto` adds the manual prototype `MultihexLines` footprint and the tile and flat strip rule (`ItemFootprint::IsCutIntoStrips`); `GetProtoWarnings`, `GetProtoInfoRows` and `GetProtoSpriteOffset` describe a prototype with its `Offset` and angle shift, and the info rows add the `Offset` and `Strips` rows. `EngineMetadata::GetSpriteGeometries` lists the registered geometries, sorted by picture name. `ItemFootprint::GetAngleStrips(picMap, angle, hex, mapSize)` returns the strips of an explicit angle, which `GetStrips` now forwards to for the baked angle. `SpriteGeometryHelper::GetBoxError(box)` is the single `GeometryBox` validity rule: the fofrm parser, the overlay overrides and the try-on all use it, and `SpriteGeometryHelper::NormalizeBoxYaw` folds the yaw. An invalid override throws from `BuildPicture` and `ResolvePicture` instead of reaching the baker.
- GeometryViewer, a program and a Mapper window that show the sprite geometry of a picture or an item prototype. It lists the pictures with a `GeometryBox` and the prototypes whose `PicMap` has one, draws the box, footprint with coverage, strips and exploded-strips layers on a hex grid with zoom, pan and angle stepping, fits the shown geometry to the view on selection and on `Reset view`, shows the coverage of a clicked hex, and for a prototype applies its `Dir`, `Offset`, manual `MultihexLines` footprint and strip rule, with the warnings the game raises. A try-on mode recomputes every angle for another `Width`, `Depth`, `Height`, `Yaw` and coverage threshold, shows the footprint diff against the baked one (the effective footprint of a prototype with a manual `MultihexLines` footprint, so such a prototype shows no diff), prints the `GeometryBox =` line for the fofrm and copies it, and resets to the baked values; it writes no file. The standalone `<DevName>_GeometryViewer` target is created with `FO_BUILD_MAPPER` beside the other viewers, writes to `Binaries/GeometryViewer-<platform>/`, and has a `GeometryViewer` package target (`NoRes`, Windows and Linux). Mapper owns a `GeometryViewer`, shows it under `Windows -> Geometry viewer`, and hands a selection over with an **Open in Geometry Viewer** button for the active palette prototype at its placement direction and for a selected item at its `Dir` (an item with its own `PicMap` keeps the rules of its prototype). The layers, zoom, tab, list width, and last selection persist in the `GeometryViewer` settings store. The Animation and Particle Viewers guide, the Mapper manuals, and the image-format guide describe it.
- GeometryViewer figure. A real critter can stand on a hex of the viewer grid to show how it overlaps the item sprite in the game, as the draw order only, without the transparency egg. The critter prototype comes from a filterable combo and is shown as the Animation Viewer shows it (`CritterPreviewSprite::LoadIdle`: the model layers of `Render.ModelLayerProperties`, the `Animation.PreviewStateAnim`/`PreviewActionAnim` idle pair, the sprite offset), with a silhouette for a critter without art. The figure faces one of the six directions and is taken by the hit test of its drawn sprite with a plain left press (the silhouette by its shape; no `Ctrl`) and follows the mouse while the button is held. Like a critter it keeps a pixel offset inside its hex: a drag changes the offset first, and past the border of the hex (16 pixels across, 8 up or down) the figure goes to the neighbouring hex and the offset keeps the remainder by `GeometryHelper::NormalizeHexOffset`. The `Move` buttons and the keys `Q E A D Z C` move it by hexes to the hex centre (`Shift` turns it). The figure hex is outlined red and crossed out inside the effective footprint of the item, where a critter cannot stand. With the figure shown the viewer draws the item strips and the figure sorted by the client key `MapSpriteList::MakeDrawOrderPos` (`GeometryViewer::BuildDrawOrder`; the new `MapSpriteList::GetItemDrawOrder` gives the draw-order slot of an item and `MapView` uses it too), so tiles and flat items stay under a critter. The visibility, critter, facing, hex and offset (`FigureOffsetX`, `FigureOffsetY`, normalized on load) persist in the `GeometryViewer` settings store. The `GeometryViewer` constructor takes the `CritterFramesCache`; `CritterPreviewSprite::GetModelLayers` is the one reader of `Render.ModelLayerProperties`.
- `SettingsStorage` keeps a separate `<name>.Tests` store while unit tests run (`IsTestingInProgress`), so no unit test of a viewer, of Mapper, or of the settings store itself reads or overwrites what the tools of a developer saved.
- Documentation: [Choose How to Build Map Items](../explanation/content-pipeline/choosing-item-presentation.md) compares the two supported ways to build a map item, without and with sprite geometry, across picture and facing, footprint, sorting and occlusion, distance and interaction, Mapper and viewer support, authoring cost and switching routes. The [Prototype Format](../how-to/content/prototype-format.md#item-presentation-properties) guide now describes the item properties `PicMap`, `Offset`, `Dir`, `MultihexLines` with its value encoding, `MultihexMesh`, `DrawFlatten` and the drawn footprint copies, and how to build a multi-facing item without geometry. The image, rendering, maps, Mapper and viewer guides call a manual footprint a manual `MultihexLines` footprint and describe a picture without geometry as a full route; the Mapper and GeometryViewer show such a footprint as `Footprint source`: `Manual MultihexLines`, and their warning names it a manual `MultihexLines` footprint.

### Changed

- The footprint of a map item is the origin hex, the lines expanded from it and the `MultihexMesh` hexes with the same lines. The lines come from the item's `MultihexLines` when it has any, otherwise from the sprite-geometry angle nearest to `Dir`. Hexes outside the map are skipped. The engine places an item on any valid hex and no longer judges the placement.
- Rotating an item is re-placement: `Game.MoveItem` with another `dir`, on the same or another hex, removes the item and adds it again with the usual leave and appear events. The footprint is registered again when `PicMap` or `MultihexLines` change on the server, and when `PicMap` changes on the client; the server skips this while the map is being destroyed.
- `GetDistance` involving an item measures from the nearest footprint hex instead of the origin hex, an intentional change of meaning with unchanged signatures. The critter multihex radius is still subtracted.
- The client decodes and uploads only the direction of the resolved angle, caches sprites per path, atlas and direction, and adds the angle's screen shift to the drawn offset only.
- `ImageImport::FrameCollection::Dirs` is a vector, with a flag marking DirAngle descriptors, so a collection holds up to 255 directions. `ResourceManager` receives `EngineMetadata`, and `MapView::AddReceivedItem`, `ItemManager::CreateItemOnHex`, `ItemManager::MoveItem` and `Map::AddItem` take a direction.
- The compatibility marker is `0 0 96`: the `AddItemOnMap` wire format and the new `Item.Dir` property change the network and metadata contract.
- Identical touching map triggers, which act as one trigger, now also ignore `Dir` when they compare their data, because the facing is placement like `Hex` and `MultihexMesh`: two identical triggers that face differently join, and the hexes they compare by are their footprints.
- `HexView::GetVisibleMapSpriteAtHex` and `IsMapSpriteVisibleAtHex` return the strip of an item drawn as strips at the strip's hex, so `Map.GetVisibleItemOnHex` and `Item.GetSpriteMapAnchor` accept those hexes. With a manual `MultihexLines` footprint the strips keep following the box lines while the field footprint follows it, so `GetVisibleItemOnHex` returns null at a strip hex outside that footprint and `GetSpriteMapAnchor` still accepts it. Items without geometry, tiles, roofs and flat items draw exactly as before.
- The Mapper refreshes the item animation and re-registers the footprint after an edit of `Dir` or `PicMap`. Multihex merge, break and the merge scan read the footprint lines at the item's `Dir` through `ItemFootprint::GetLines`, and items with different `Dir` values never merge. The palette preview is cached per picture and angle, and `MapperEngine::GetPreviewSprite`, `CreateItem` and `ApplyEntityPropertyText` take the direction and sibling arguments the new tools need.
- Mapper rotation (`R`, `Shift+R`, the Rotate button) skips tile items, as placement mode does, because the engine cannot place a tile at an angle. A click on a strip of an item selects the item at its own hex and never breaks a mesh part out at the strip hex.
- The rendering guide states the standing sort key of `MapSpriteList::MakeDrawOrderPos` as `[group 6][row 24][layer 4][sub-layer 8][hex X 22]`, which is what the code builds.
- `ImageBaker` and `SpriteGeometryBaker` register the `SpriteInfo/<PackName>.foinfo` and `SpriteGeometry/<PackName>.foinfo` index of a pack with no matching sources under the write time `NO_SOURCES_INPUT_WRITE_TIME` (`1`) instead of `0`. `BakerDataSource` treats `0` as an unavailable write time, so resolving such an empty index, for example the Embedded pack once it holds no image, failed with `Baked output file write time is not available` and stopped the Mapper and every other tool that reads baked resources on demand. The empty index is still published and baked once, and an existing one stays current. `SpriteGeometryBaker` also no longer reads its previous index through the shared baked files while baking on demand, where that read resolved the very index being baked and recursed until the stack overflowed whenever the output was missing or stale; it compares the previous index only from the pack output of a full bake. No project change is needed.
- Animation Viewer reads `Render.ModelLayerProperties` through `CritterPreviewSprite::GetModelLayers`. It hands the model a whole layer set (it used to hand over only as many values as the largest mapped index needed, which the model read past the end of), and an index outside the model layers is logged and skipped. A project with a valid mapping sees no difference.

### Removed

- `Map.CheckPlaceForItem` in both overloads, `(mpos, hstring)` and `(mpos, ProtoItem)`, and the native `Map::IsValidPlaceForItem`.

### Migration

- `Map.CheckPlaceForItem` is removed from the server script API of both backends, in both overloads, `(mpos hex, hstring pid)` and `(mpos hex, ProtoItem proto)`. Find uses by searching scripts for `CheckPlaceForItem`. The compile diagnostic is the missing-member error of each backend: AngelScript reports `No matching signatures to 'Map::CheckPlaceForItem(...)'` with the argument types of the call, and Managed C# reports `CS1061` (`'Map' does not contain a definition for 'CheckPlaceForItem'`). Native code that calls `Map::IsValidPlaceForItem` fails to compile. The removed check returned `true` when `IsHexMovable(hex)` held and no critter of any find type stood on the cells of the prototype's `MultihexLines` walked from `hex` (the origin itself and off-map cells excluded); it ignored `MultihexMesh`, the sprite geometry and the direction. The `hstring` overload threw for an unknown prototype id, as `Game.GetProtoItem(pid)` does. Transform each call in three steps. First, for the `hstring` overload resolve `ProtoItem proto = Game.GetProtoItem(pid)`; the `ProtoItem` overload needs no resolution. Second, pass the facing the item will have, normally the prototype's own `proto.Dir`. Third, replace the check. Before: `map.CheckPlaceForItem(hex, pid)`. After, equivalent to the removed check for a prototype without `MultihexMesh` and without sprite geometry, where the footprint beyond the origin is exactly its line cells, in AngelScript: `mpos[] fp = map.GetItemFootprintHexes(proto, hex, proto.Dir); bool ok = map.IsHexMovable(fp[0]); for (uint i = 1; ok && i < fp.length(); i++) { ok = map.GetCrittersOnHex(fp[i], CritterFindType::Any).length() == 0; }`, and in Managed C#: `List<mpos> fp = map.GetItemFootprintHexes(proto, hex, proto.Dir); bool ok = map.IsHexMovable(fp[0]); for (int i = 1; ok && i < fp.Count; i++) { ok = map.GetCrittersOnHex(fp[i], CritterFindType.Any).Count == 0; }`. For a prototype with a mesh or geometry the cells beyond the origin also include them, so the same code is stricter, which is the new footprint. A separate stricter variant, which is not equivalent to the old check, also requires `map.IsHexMovable(fp[i])` for every footprint hex. Native code uses `ItemFootprint::GetHexes(*engine, *proto, hex, dir, map->GetSize())` with the same checks. Removing the check changes no saved data.
- `Map.AddItem(hex, dir, protoId)`, `Map.AddItem(hex, dir, proto)` and `Game.MoveItem(item, map, hex, dir)` are new overloads, and existing calls keep their meaning. `Map.AddItem` without `dir` uses the prototype's `Dir` (the property-map overloads use the `Dir` of the resulting properties), and `Game.MoveItem(item, map, hex)` keeps the item's current `Dir`. Pass a direction when the footprint depends on it, and rotate with `Game.MoveItem(item, map, sameHex, newDir)`. Native callers of `Map::AddItem`, `ItemManager::CreateItemOnHex` and `ItemManager::MoveItem` add the `mdir` argument, and `MapView::AddReceivedItem` takes `dir` after `hex`; the compiler rejects every old call.
- `GetDistance` with an item now measures from the nearest footprint hex. The signatures are unchanged, so no compile, bake or load error flags affected code; this is an intentional change of the meaning of existing calls. The results of existing calls change for every item that has `MultihexLines`, `MultihexMesh` or baked sprite geometry: a critter beside the edge of a wide item is now close, where the distance to the origin was long. An item with none of these has only its origin hex in the footprint, so its results do not change. The affected overloads are item to item, critter to item, item to critter, hex to item and item to hex, in `Game.GetDistance` and in the client equivalents; the critter multihex radius is still subtracted. Find affected call sites by searching scripts for `GetDistance(` and keeping the calls where an argument is an `Item` or a `StaticItem`; then check which prototypes and map items have a non-empty `MultihexLines` or `MultihexMesh`, or a `PicMap` with a `GeometryBox`. Review the reach, range, interaction and AI checks that use those results. No saved data changes.
- `Item.Dir` is a new persistent `Common` property with a prototype default. Saved items without it load with the default, so no data conversion and no `MigrationRule` operation is needed beyond the central marker. Regenerate script bindings and metadata, and rebuild every role.
- `Item.Dir` takes ordinal `19` of the generated `ItemProperty` enum, so every `ItemProperty` value from the former `19` upward grows by one (for example `AlwaysHideSprite` `26` to `27`, `TriggerScript` `37` to `38`). Refer to item properties by their generated names. Search scripts, tools and authored content for raw numeric `ItemProperty` values, such as casts from integers or numbers stored in custom tables, and replace each with the enum name. Baked prototypes and maps are rebuilt by the full rebake; the compatibility marker keeps old binaries and resources apart.
- fofrm `GeometryBox` and `[DirAngle N]` are additive, and descriptors without them bake as before. These fail the bake with a message that names the descriptor: a malformed `GeometryBox` or `DirAngle` section, a descriptor that mixes angles with `HexDir`/`SquareDir` sections, root frames or `Source`, a root `FrameDurations` or `FrameIndices` next to angles, and a `Source`, `Frame` or `Frames` that resolves to a DirAngle descriptor. Add `GeometryBox` and `[DirAngle N]` sections only to the pictures you choose to build with geometry, and reference the individual images instead of a DirAngle descriptor; a picture built without geometry needs no change.
- fofrm `GeometryBox` accepts an optional fourth number, the yaw. Descriptors without it keep their meaning and bake the same index as before, and `GeometryVersion` stays `1`. A yaw that is not a finite number, or a fifth number, fails the bake with `FOFRM GeometryBox requires three positive finite numbers and an optional finite yaw` and the descriptor name. A `SpriteGeometry` index that holds a yawed box has four numbers on its `GeometryBox` line, which a reader built before this change rejects, so rebake the index and deliver it with the binaries that read it. No property, message or compatibility marker changes, and scripts and maps need no conversion.
- `Game.LoadMapSprite(hstring, mdir)` is a new overload, and the existing `LoadMapSprite(string)` and `LoadMapSprite(hstring)` keep their meaning: they show the angle nearest to 0 and carry no screen shift, so `Map.DrawMapSprite` draws their handles exactly as before. Opt in to the directed overload where a script previews a picture with sprite geometry, and read the angles with `Game.GetSpriteAngles`. The freed-handle cache of `ClientEngine` is now keyed by name, atlas and angle index; the type of `_ifaceAnimationsCache` is internal. No property, message, baked data or compatibility marker changes, and scripts need no conversion.
- A `.fofrm` with `GeometryBox` and `[DirAngle N]` must be covered by a `SpriteGeometry` index on every side that loads it: the server, the client and the Mapper. Add `SpriteGeometry` to the `Bakers` list of a resource pack over the same inputs and deliver that pack to those sides. It may be a separate pack from the one that bakes the images, as with `ModelInfo`; it does not have to be the same pack. Without an index the loader has no geometry for the path and reads the whole baked sprite. A descriptor whose angle count is neither `1` nor `GameSettings::MAP_DIR_COUNT` then fails at load with `Sprite file direction count is unsupported`, and a descriptor with exactly `GameSettings::MAP_DIR_COUNT` angles silently loads as hex directions, so the picture and the footprint are wrong without any error. All sides must load the indexes of one bake. Changing `Baking.FootprintCoverage` rebakes the index. A project that authors no `GeometryBox` has no geometry, builds its items without geometry, and keeps the plain sprite behavior.
- `ImageImport::FrameCollection::Dirs` changes from a fixed array of `MAX_DIRS_MINUS_ONE` (`7`) sequences to a `vector<FrameSequence>` that starts empty, and the collection gains `bool Angular`, `false` by default. `Main` remains direction zero and `Dirs` holds directions 1 and up. Old code compiles unchanged, which is the hazard: an indexed write such as `collection.Dirs[direction - 1] = ...` or `collection.Dirs[n].Frames.emplace_back(...)` on the empty vector is undefined behavior, and an indexed read of an absent direction is out of range. The compiler reports nothing, so the failure appears at bake time or as memory corruption. Search custom loaders and extensions for `FrameCollection`, `.Dirs[` and `.Dirs =`. A loader that fills directions by index calls `collection.Dirs.resize(ImageImport::MAX_DIRS_MINUS_ONE)` before the first indexed write, as the built-in FRM, ART, SPR and FOFRM loaders do, or `resize(count - 1)` for another direction count. Range iteration and `Dirs.size()` keep working. Trailing empty sequences are allowed and a gap before a filled direction fails the bake with `Image collection contains a direction gap`. The limit is 254 additional directions, 255 with `Main`, checked by `ImageImport::GetDirectionCount` with `Image collection exceeds the direction limit`. `Angular` marks a collection built from `[DirAngle N]` sections. Only then may the direction count differ from `1` and `GameSettings::MAP_DIR_COUNT`; every other loader leaves it `false`, so another count fails with `Image collection direction count is unsupported`. A FOFRM `Source`, `Frame` or `Frames` that resolves to an `Angular` collection is rejected. Recompile custom loaders against the selected headers and run each on a multi-direction input in the bake tests, because only a run reveals a missing `resize`. `ResourceManager` receives `EngineMetadata`, or `nullptr` when there is none, and may call `LoadSprite(path, atlas, dir)`. No persisted data changes.
- The compatibility marker advances from `0 0 94` to `0 0 96`. Rebuild every native role, regenerate script metadata and force a full rebake; do not mix a client, a server or baked resources across the boundary. Roll back matching binaries and resources together. The `AddItemOnMap` message gained a direction, so a client and a server on different sides of the boundary cannot talk. The sprite container keeps its layout and version `4` from the previous step; the new index has its own `GeometryVersion`, currently `1`.
- Acceptance. Old usage fails before gameplay: scripts that call `Map.CheckPlaceForItem` do not compile and malformed descriptors fail the bake. Unaffected usage keeps its results: items without geometry keep their footprint and distances. New usage is covered by focused tests of the baker, the index, footprint resolution, rotation as re-placement, distances and single-angle loading, and by the full native test suite.
- GeometryViewer, the shared `SpriteGeometryOverlay` API (`BuildPicture`, `ResolvePicture`, `BuildProto`, `GetProtoWarnings`, `GetProtoInfoRows`, `EngineMetadata::GetSpriteGeometries`, `ItemFootprint::GetAngleStrips`, `SpriteGeometryHelper::GetBoxError`) and the `SettingsStorage` test store are additive and need no project migration. `SpriteGeometryOverlay` was added in this same step under the name `MapperGeometryOverlay` before any published release, so no published name changes and there is nothing to rename. No property, message, serialized or baked data, or compatibility marker changes. A project built with `FO_BUILD_MAPPER` now also builds `<DevName>_GeometryViewer`, and the package interface has one more optional target, `GeometryViewer`; existing `DefinePackage` calls keep their meaning. Native test rigs that read a `SettingsStorage` name during a test run now see the empty `<name>.Tests` store, not the developer's own settings; a test that depended on a stored developer value must save it itself.
- Strip drawing and the Mapper tools change presentation only. No property, message, serialized format or baked data changes beyond the `SpriteGeometry` index named above, the compatibility marker stays `0 0 96`, and scripts and maps need no conversion. Native code that calls `MapperEngine::GetPreviewSprite(fname)` fails to compile until it passes a direction (`mdir {}` for a picture without geometry); `AtlasSprite::FillRegionData` gains an additive overload with left and right edge colours and no defaults, so existing calls are unchanged, and the new `CreateItem` and `ApplyEntityPropertyText` parameters have defaults. Find calls of `GetPreviewSprite(` in Mapper extensions; the compiler reports `error C2660` (MSVC), `too few arguments to function call, expected 2, have 1` (Clang) or `no matching function for call to 'MapperEngine::GetPreviewSprite(...)'` (GCC) for a one-argument call, and the fix is to pass `proto->GetDir()` (or the direction to preview) as the second argument. `MapperEngine::PreviewSprites` changes its key from `hstring` to `pair<hstring, int32_t>`, the picture and the direction angle index, so native code that reads or fills the cache must build that key. Acceptance: items without geometry draw as before, and an item with geometry draws the same picture as strips whose joins show no gap or overlap.
- Documentation only: the new guide and the prototype-format additions change no property, message, serialized or baked data, API or compatibility marker, so no project change is needed. Neither route to build a map item is required: a game keeps the route it uses for each family of items.

## 2026.1.198-dev - 2026-12-06

### Fixed

- The server language-change and unresolved-hash handlers in `Server.cpp` took their output guards from the `WriteBuf()` and `WriteMsg()` factories in braced `auto` locals, which Clang reports as releasing a mutex that was not held under `-Werror,-Wthread-safety-analysis`, so every Linux build with Clang 20 stopped at `ServerLib`. They now construct `ServerConnection::OutBufAccessor` directly, as the other senders and the existing migration note require.
- Fourteen assertions of the baker unit tests failed in the coverage build. `Test_BakerSetup.cpp` initialized `nlohmann::json report` with braces from a `nlohmann::json` value, which builds a one-element array, so every `report.at(...)` threw. `Test_ProtoBaker.cpp` fed `ProtoBaker` the metadata of only one side, although the side-section filter reads all three, and its new fixed type test lacked the script bytecode an AngelScript server bake requires. The tests now assign the report to a default-initialized `nlohmann::json`, supply all three metadata files and a trivial server script.
- The attribute lists in `engine-contract-analyzers.md`, `style-and-refactoring.md` and `managed-csharp.md` (English and Russian) still named the removed `AnimCallback` attribute.

### Migration

- Documentation, two unit test files and two internal call sites in `Server.cpp`; the Engine API, formats and resources stay as they are, and the project needs no migration.

## 2026.1.197-dev - 2026-12-06

### Added

- Client script methods `Game.PlaySoundLoop`, `Game.StopSound` and `Game.IsMusicPlaying` expose continuous sound effects and music playback state. See [Audio](../how-to/content/audio.md#playing-effects).

### Fixed

- Immediate audio repeats continue within the current mixer buffer and restart streamed Vorbis from its first PCM frame.
- FOnline Fat includes `Ё` and `ё` in the TrueType outlines and the native bitmap strike. Both glyphs keep the advance widths of their base letters.
- The legacy model-animation guide links to authored clip events. Documentation tests cover the current AngelScript attributes and the complete generated translation inventory.

### Migration

- Existing calls, resource formats and saved data work with their current inputs. Rebuild the client and rebake scripts to bind the new audio methods. Use `Game.PlaySoundLoop` for a continuous effect, retain its handle for `Game.UpdateSound` or `Game.StopSound`, and query `Game.IsMusicPlaying` for the music track's lifetime. Keep zero for one-shot music and values greater than one millisecond for a timed repeat gap.
- Rebake and distribute resources to deliver the updated FOnline Fat face at its existing path.

## 2026.1.196-dev - 2026-12-06

### Added

- `Baking.ExcludeContent` selects a profile's content at file granularity. Each entry is a resource glob matched against an input file's path relative to the config declaring its pack; a matched file reaches no baker, so no side receives an output of it. An entry that matches no input fails the bake, and after the bakers finish `MasterBaker` fails with `Included content references content the profile excludes` when a string of a baked server proto or map pack names an excluded prototype or file. A shipping sub-config can now leave test and authoring content out without moving it into a separate input directory. A bake records the effective pack inputs and exclusions in `Resources.content-selection` and rebuilds everything, with the `content_selection_changed` reason, when the next run selects differently.
- `ManagedScript.ClientDebugSymbols` (default `True`). `False` builds the Client script assembly with a separate portable PDB that no resource pack carries, so a shipped client carries no source paths, local names or line numbers; Server and Mapper keep their embedded PDB. The bake writes that PDB and a copy of the assembly to `Assemblies/ClientSymbols-server/` for offline symbolization.
- `ManagedScript.DefineConstants` lists conditional compilation symbols that every script target defines besides `TRACE` and its role symbol. A shipping sub-config can clear a symbol that guards development tools and leave that code out of the Server, Client and Mapper assemblies. An entry that is not a C# identifier, or that repeats `TRACE`, `SERVER`, `CLIENT` or `MAPPER`, fails the bake; the managed host never receives these symbols.
- A stack trace from a build without symbols stays resolvable offline. A native frame without symbols reads `<module>+0x<offset>`, a managed frame of an assembly without debug information `<assembly>!0x<token>+IL_0x<offset>`, and a `Modules:` table after the trace lists each such module once with its CodeView GUID and age, GNU build id or MVID. `stack_trace::has_own_symbols()` reports whether the running binary resolves its own code; without symbols the error message box shows the message alone, while the log and the exception callback keep the trace.
- `BuildTools/symbolize_stack.py` resolves such a report against directories of binaries, PDBs and assemblies of the same build and prints function, file and line frames: native frames through `llvm-symbolizer`, inlined calls included, managed frames from the portable PDB of the assembly with the reported MVID.
- Server packages keep client symbols in `ClientSymbols/`. `ClientSymbols/<entry>/` holds the unstripped binaries and PDBs of each client build entry the package stages, and `ClientSymbols/Managed/` holds the client assembly and its PDB from `Assemblies/ClientSymbols-server/`. No process loads the directory and no update channel serves it.
- `Baking.ServerTextCollections` lists text collections baked for the server alone, such as dialog lines and story text a player has not reached. A listed collection is written as `<ResourcePack>.<TextPack>.<Language>.fotxt-bin-server`, which no client or mapper package carries. The server sends a client each entry right before the first message whose remote-call arguments, synced properties or property updates carry its `TextPackKey`, in the language the client reports, and once per connection. The client resolves delivered entries through the ordinary `Game.GetText`, `GetTextCount` and `IsTextPresent`, and fires `OnServerTextsReplaced` after a language change has re-sent them. A client reports the language a frame ends in, and a connection gets ten changes a minute; a request over that waits for the next minute instead of dropping the client. `NetMessage::SendLanguage`, `NetMessage::TextList` and `NetTextDelivery` carry the exchange; text bakers name their outputs through `BakingContext::GetTextOutputName`, and `TextPack::LoadFromResources` takes the extension to load, `TEXT_PACK_EXT` by default. Changing the list rebuilds every resource, like a change of `Baking.ExcludeContent`. See [server text collections](../how-to/content/text-and-localization.md#server-text-collections).

### Changed

- A `FixedType` declared for one side keeps its rows on that side. `ProtoBaker` skips its sections in the other sides' packs and `ProtoTextBaker` skips them when the server does not declare the type; a section whose type no side declares still fails with `Invalid proto section name`. `MetadataBaker` stores a property or `RefType` field of the declaring side that references such a type as `hstring` in the other sides' metadata, so the type name does not reach them; a `Common` property typed by a side-only `FixedType` fails with `property type is not declared for the property side`.
- The Client script assembly no longer carries SourceLink repository links, embedded untracked sources or the source revision in its informational version.
- Client packages and server-staged `PlatformBinaries` payloads carry no PDB, and `package.py` strips every ELF client binary with `llvm-strip`, `strip` or the tool named by `FO_STRIP`. Executables and runtime DLLs keep a CodeView record that names their PDB without the build-machine path.
- The client updater fetches native files only in binaries mode. It no longer recovers a missing host PDB on a resource-sync connect, and a native update stages nothing beside the runtime.
- Linux symbolization reads only debug information, so a stripped module stays `<module>+0x<offset>` instead of taking the nearest name from its dynamic symbol table; Windows rejects DbgHelp names from export tables for the same reason. Linux links with `--build-id`.
- A Managed C# remote call records `cs` instead of its source file name as the subsystem hint, so client metadata no longer lists the script file of each call. AngelScript declarations keep the file name their binder needs.
- Client packs no longer carry server strings. `ProtoBaker` writes a client pack with the strings of client-side property values only, and `MapBaker` leaves the strings of critters, dynamic items, server-only values and hidden static items out of `fomap-bin-client`. The server delivers every other string instead: `OutboundHashCollector` finds the hashes in synced entity properties, property updates and outbound remote-call arguments, and `NetOutBuffer::EndMsg` places a `NetMessage::HashList` with the strings the connection has not received yet ahead of the message that needs them. Each string reaches a connection once.
- `NetMessage::UnresolvedHash` is answered only for a hash the reporting connection was sent or resolves by itself, with that one string sent to the reporter alone. A hash the server never sent is logged and left unanswered, so a client can no longer read server strings by reporting arbitrary hashes. The `HashReports` collection, its broadcast to connected clients and the handshake-time push of reported strings are removed.
- `OutboundHashCollector` takes the server text collections and fills `OutboundRefs`, the hashes and server text keys of a message: `CollectEntityRefs`, `CollectPropertyRefs` and `CollectRemoteCallRefs` replace the `Collect*Hashes` methods, and `NoteOutboundRefs` notes both into the started message.

### Fixed

- An observer no longer receives an item it cannot see on a critter. `Player::Send_MoveItem` and `Player::Send_Action` send the moved or context item only when `Item::CanSendItem(true)` holds for it, so quick slots, gadgets and items turning hidden are not disclosed through slot changes and actions. The message layout is unchanged; the item flag is simply false.

### Migration

- Add `Baking.ExcludeContent =`, `Baking.ServerTextCollections =`, `ManagedScript.ClientDebugSymbols = True` and `ManagedScript.DefineConstants =` to the main config: the config baker reports a setting the main config does not initialize. Rebake resources. A project may now declare side-only `FixedType` catalogs that its side-only properties reference. These settings change neither the ABI nor a resource format.
- Keep the `ClientSymbols/` directory of every server package whose clients reach players: their reports resolve only with the symbols of the same build. Linux and Android client packaging needs `llvm-strip` or `strip` on `PATH`, or `FO_STRIP`. To debug a packaged client, place the matching PDB from `ClientSymbols/` beside its binary. A project setting `ManagedScript.ClientDebugSymbols = False` rebakes resources; packaging moves the client symbols out of every pack by itself.
- The compatibility marker is bumped: server and clients must come from the same bake, because a client pack without server strings relies on the server delivering them, and a client reports its language with `NetMessage::SendLanguage` and reads server texts from `NetMessage::TextList`. Rebake resources. The `HashReports` database collection is no longer read and can be dropped. A project that declared server-sent script literals on the client only so that the client could resolve their hashes may keep or remove those declarations.
- Before listing a collection in `Baking.ServerTextCollections`, make the server send each of its keys as a typed `TextPackKey`: a remote-call argument, a synced property or a value nested in them. A key the client builds from identifiers or reads from inside a string finds no text. Resolve delivered texts again in `OnServerTextsReplaced` where a script keeps them across a language change. Native code calling `OutboundHashCollector` passes the server text collections to its constructor and uses the `Collect*Refs` methods with `NoteOutboundRefs`.

## 2026.1.195-dev - 2026-12-05

### Added

- Authored animation clip events. An FBX animation stack may carry the user string property `AnimationEvents` with `Name[:Bone]@Seconds` entries; `ModelSourceLoader` validates them (token grammar, time inside the clip, bone present in the source), the runtime rig stores them with their clip and `ModelAnimationInfo.foinfo` stores the events of every pair as cycle phases in playback order, mirrored for a reversed binding. See [Model Animation](../how-to/content/model-animation.md#authored-clip-events).
- Client script event `OnCritterAnimationEvent(cr, eventName, boneName)`: a rendered critter model reached an authored clip event. Only the current track reaches events; while the movement overlay plays, an event whose bone is one of `Render.LegBones` comes from the movement track and every other event from the body track.
- Common script method `Game.GetModelAnimEventPhases(modelName, state, action, eventName)`: the cycle phases of the baked pair's events of one name.

### Changed

- `Critter.GetBodyAngle` returns the angle the model is drawn at, including the turn of a model walking backwards. It used to return the movement direction, against its documented contract.
- The runtime rig (`LFOZZRIG`) moves to schema 2: every clip carries its event list after its animation and remap archives. Model-info data of schema 1 is rejected and must be rebaked.

### Removed

- `Critter.AddAnimCallback`, the `AnimCallback` script attribute in both backends and the native `ModelAnimationCallback`/`ModelInstance::AddAnimationCallback`/`SetAnimationCallbacks`/`TakeAnimationCallbacks`/`ClearAnimationCallbacks`. The moment a script reacts to belongs to the clip: author it as an event and subscribe `OnCritterAnimationEvent`. Native code that needs the events of one model uses `ModelInstance::SetAnimationEventCallback`. `IsModelAnimationCallbackReached` is replaced by `IsModelAnimationTimeReached`, which takes the event time instead of a normalized phase.

### Migration

- Rebake all model resources: model-info files baked before this change are rejected by the schema check.
- Replace every `cr.AddAnimCallback(state, action, normalizedTime, Func)` with an event authored in the clip at that moment: add `AnimationEvents` to the FBX animation stack (for a Blender pipeline, an Action marker the exporter writes), then subscribe `Game.OnCritterAnimationEvent` and dispatch on the event name. Remove `[AnimCallback]` from the former callbacks; a remaining attribute or call fails to compile. A time that was given per state/action pair becomes a time of the clip that pair plays; a reversed binding meets it at `duration - time` without a separate value.
- Code that used `Critter.GetBodyAngle` as the movement direction of a critter walking backwards must add the turn back itself (`+180`) or use the hex direction of its movement; code that used it as the drawn body angle needs no change.
- Native callers of the removed `ModelInstance` callback methods move to `SetAnimationEventCallback(function<void(hstring, hstring)>)`; the callback receives the event name and bone instead of a closure per state/action pair.

## 2026.1.194-dev - 2026-12-05

### Fixed

- The `Check formatting` job of the UDP reachability step failed on `git diff --exit-code`: two `return` conditions in `TryParseUdpPacket` were wrapped by hand where the formatter keeps them on one line. They are now formatted, with no change in behaviour.
- `ServerAttachedMasterMovementAuthority` waited for exactly one direction event after the turn request at rest, but the stop reconciliation of the preceding stop fires the same event, so the count was already one or two and the wait timed out in every unit test job. The turn is now awaited by its effect, the master reaching the requested facing, which no earlier event produces.
- The step that added `Client.UpdaterSplashLayout` left five gates red. The exception-safety baseline did not cover `GetUpdaterSplashRect` and `Updater::DrawSplash` and still carried the old hashes of `Updater::Process` and `Updater::Updater`; the two new rows are classified as `Strong` and `Basic`, and the two refreshed rows keep their levels. The generated configs of `ContentShowcase`, `MechanicsSandbox`, `MinimalMultiplayer` and `PackagingMatrix` lacked the new setting and are regenerated with their `generate_config.py`, which also fixes the stale-config check of the Windows and Linux example jobs, the packaging matrix test and the Mechanics Sandbox test. `test_docs_api.py` expected one explicit contract symbol and one experimental symbol fewer than the setting adds.

### Migration

- One native formatting change, unit test changes, the audit baseline rows and the regenerated example configs; the Engine API, formats and resources stay as they are, and the project needs no migration.

## 2026.1.193-dev - 2026-12-05

### Added

- `Client.UpdaterSplashLayout` controls startup and progress frames. Its case-sensitive values are `Fit`, `Stretch`, `Fill`, and `Center`.

### Migration

- Existing configurations keep the proportional `Fit` default. To cover the updater viewport with a proportional crop, set `Client.UpdaterSplashLayout = Fill`. Saved data and updater protocol versions are unaffected.

## 2026.1.192-dev - 2026-12-05

### Fixed

- `FO_CI_TOKEN` could leave the CI mirror and workspace cache through a redirect. `BuildTools/buildtools.py` attached the bearer token with an ordinary request header, and urllib's default redirect handler copies such headers to every redirect target, so a mirror or cache answering with a redirect to an upstream or a foreign host sent the token there. The token is now attached as an unredirected header and only when the request's origin (scheme, host and port) equals the origin of `FO_DOWNLOAD_MIRROR` or `FO_WORKSPACE_CACHE`. The comparison ignores letter case and credentials in the address and treats an omitted default port as explicit, so `https://Mirror:443/` and `https://mirror/` are one origin, while another port or scheme on the same host is not. A redirect handler used by every download and upload drops `Authorization` from a redirected request and restores it only when the redirect stays on the same origin. `BuildTools/test_buildtools.py` covers the origin comparison and both redirect cases, and the validate workflow now runs it with the packaging and build tooling regressions; it was not executed by CI before. The build, continuous integration and workstation setup guides describe the exact-origin rule.

### Migration

- Projects require no migration. A mirror or workspace cache that redirects to a different origin and relied on receiving `FO_CI_TOKEN` there must accept requests without it or serve the content from its own origin.

## 2026.1.191-dev - 2026-12-04

### Changed

- The `documentation-site` and `documentation-publish` jobs of the validate workflow pin every external action to a full commit SHA with its exact release tag in an inline comment: `actions/checkout` v6.1.0, `ruby/setup-ruby` v1.348.0, `actions/setup-node` v4.4.0, `actions/upload-artifact` v4.6.2, `actions/upload-pages-artifact` v3.0.1 and `actions/deploy-pages` v4.0.5. A moved upstream tag can no longer change the code that builds and deploys the documentation site with Pages write permission. `BuildTools/docs_validate.py` rejects an action in those jobs without a full commit SHA or without a `vX.Y.Z` tag comment, and the site publication guide describes how to take a pin from the upstream tag.

### Migration

- Projects require no migration: only the Engine's own CI workflow, its documentation validator and the publication guide changed. A pinned action is updated by editing its SHA and tag comment together.

## 2026.1.190-dev - 2026-12-04

### Fixed

- The Linux server did not compile after the UDP reachability check: `NetworkServer_UdpSockets::CanCreateSession` carried its `FO_TSA_REQUIRES(_connectionsLocker)` after a trailing return type, where Clang resolves the attribute argument before the class members are visible and reports `use of undeclared identifier '_connectionsLocker'`. Every validate job that builds the server, the unit tests and the sanitizers stopped there. The declaration now returns `bool` in the leading position that `GenerateSessionId` already uses, and the definition keeps its trailing return type.
- The exception-safety baseline follows the changes that moved function bodies without refreshing their classification: the loopback binding merge (8583efc091), the animation viewer commit (eeb5746707), the UDP reachability check (9a543c9d17) and the Ogg stream bound (574006fa18). The first two were published by c7065a60bd without a version step, and this step records them. The debugger constructor keeps `Basic` with its reason, because only the fallback literal moved to the loopback. The five changed animation viewer functions keep their levels and reasons, and the new `MakeAnimationListOrder` is `Strong`: it builds a local result from const inputs, and its index `numeric_cast`s are the only throw points. In the UDP code the seven changed bodies keep their levels, and the new or re-signed `MakeUdpConnectPacket`, `MakeUdpChallengePacket`, `MakeConnectCookie`, `IsConnectCookieValid`, `CanCreateSession` and the server constructor are `Strong`: each validates its inputs or builds a local result before it mutates anything. The two changed `VideoClip` bodies keep their levels: `DecodePacket` stays `Basic` and the constructor stays `Strong`.
- The contract disposition for the UDP compatibility marker (`MigrationRule Version` 92 to 93) was missing, so the `Classify generated contract changes` step of the documentation job blocked. `Docs/contract-change-dispositions.json` now records it.
- `ServerAttachedMasterMovementAuthority` no longer reads the facing and the hex of a moving master after an event. The moving pass of the server turns a critter that no player controls back along its route on every pass and advances it along the route, so under load the test read the master after the next pass: 78 of 2000 runs of the unmodified test failed on these two checks. The turn is now requested at rest, at a value that is neither the default facing nor the route, and a refused arrival report is witnessed by the unchanged moving revision.

### Migration

- The audit baseline, the contract dispositions, one declaration attribute position and one unit test change; the Engine API, formats and resources stay as they are, and the project needs no migration.

## 2026.1.189-dev - 2026-12-04

### Fixed

- A video clip with more than ten Ogg logical streams fails construction with `VideoClipException` instead of initializing a stream state past the decoder's fixed ten-entry table. The table is now a fixed array whose stream states are released with the clip, so a clip no longer leaks the buffers of its logical streams. `Test_VideoClip.cpp`, the first native video test, pins the rejection of an eleventh logical stream and of a file without Theora headers.

### Migration

- Projects require no migration: a valid clip already had at most ten logical streams. The video guide states the limit, and the video contract lists `Test_VideoClip.cpp` while still treating decoding and playback as uncovered by native tests.

## 2026.1.188-dev - 2026-12-04

### Changed

- The UDP transport admits a session only after a stateless reachability check. An initial `Connect` carries no cookie, and the server answers with a `Challenge` holding a 16-byte HMAC cookie bound to the source host and port, the client salt and a ten-second monotonic-time bucket; the client echoes it in its next `Connect`. The server accepts the current and previous bucket and allocates a session only after validation, so a spoofed source address can no longer create session or pre-login application state. The client follows the server address that answered the challenge and accepts `Accept` only from it. The packet parser rejects unknown flags, a non-zero reserved field and `Connect`, `Challenge` and `Accept` packets with fields their type does not use. The UDP packet version is 2 and the compatibility marker is raised.

- The UDP server bounds allocation before it happens: at most 4096 sessions (or a lower positive `ServerNetwork.MaxConnections`), 256 sessions per source host and 256 datagrams per receive pass. An application-rejected connection is never inserted into the session maps. These ceilings stay active when `ServerNetwork.MaxConnections` is `0`.

### Migration

- Rebuild the client and the server together: the compatibility marker changed, and a UDP peer with the previous packet version times out and uses the existing TCP fallback. Projects require no data, script or configuration migration. A server that expects more than 4096 simultaneous UDP sessions, or more than 256 from one source host such as a shared NAT address, now rejects the excess.

## 2026.1.187-dev - 2026-12-04

### Fixed

- The `Examples/MinimalProject` and `Examples/NativeExtensionSample` smoke servers failed at startup on a clean checkout. An unpackaged server starts from zero-valued settings, and both configs lacked `ServerNetwork.ChannelSecretKey` (every server needs it, in-process connections included, even with `ServerNetwork.DisableNetworking = True`) as well as `Server.ProtoMapGridType` and `Server.MapInstanceGridType`, which have no valid zero value. Both configs now author them, and the `ProvisionStarterChannelKey` and `ProvisionNativeExtensionChannelKey` targets create a throwaway local channel key in the ignored `Workspace/` before every bake. Their smoke runners stop with an instruction when the key is missing.
- `Examples/MinimalProject/run_starter_smoke.py` decoded `Metadata.fometa-*` without skipping the fixed file header and failed with `truncated metadata while reading section 0 name`. It now checks the file marker and skips the header before reading sections.

### Documentation

- The project-creation guide, the first-project tutorial and the example READMEs state that an unpackaged server starts from zero-valued settings, list the map-grid and channel-key settings a minimal config needs, describe the local channel key and note that the Engine repository has no `.gitmodules`.

### Migration

1. Introduced in 2026.1.187-dev; the previous revision range is 2026.1.186-dev and earlier. Affects only the Engine example projects and the project-creation guide; no engine API, file format or runtime behavior changed.
2. Nothing is removed or replaced.
3. Detection: a project config copied from the old examples fails server startup with `Secure channel key must be 64 hexadecimal digits` (`ServerNetwork.ChannelSecretKey`) or `Unknown server map grid type` (`Server.ProtoMapGridType`).
4. Transformation: add `Server.ProtoMapGridType = Dynamic`, `Server.MapInstanceGridType = Dynamic` and `ServerNetwork.ChannelSecretKey = $TARGET_FILE{<secret file>}`, and create the secret with `python BuildTools/secure_channel_key.py ensure-pair <secret file> <public file>` before the first run.
5. No rebake or rebuild is required beyond the normal one.
6. No persisted data migration is needed.
7. No network compatibility marker change.
8. Acceptance: `python validate.py` in `Examples/MinimalProject`, the documentation checks and `BuildTools/tests/test_docs_examples.py`.

## 2026.1.186-dev - 2026-12-04

### Added

- The animation viewer list gets a `Sort by name` checkbox and a `Search` input. Sorting is stable and case-insensitive on the displayed `State / Action` label; search keeps the animations whose label contains the typed text (case-insensitive, surrounding spaces ignored) and shows `No animations match` when none do. Both only reorder or hide rows: the animation index used for playback and for highlighting the playing row is unchanged. The sort flag is saved with the other viewer toggles (`SortAnimations`); the search text is not saved.

### Migration

- The Engine API, formats and resources are unchanged: the change is limited to the `AnimationViewer` tool and its settings file gains one optional key that older files simply lack, so the project needs no migration.

## 2026.1.185-dev - 2026-12-04

### Fixed

- An empty `AngelScript.DebuggerBindHost` binds the AngelScript debugger endpoint to loopback instead of all interfaces. The debugger protocol has no authentication, so a blank override no longer exposes the TCP endpoint and UDP discovery to the network. The Engine default remains `127.0.0.1`; only an explicit `0.0.0.0` or `*` listens on every interface.

### Migration

- Projects keeping the default or an explicit bind host require no migration. A configuration that relied on an empty `AngelScript.DebuggerBindHost` to accept remote debugger connections must set `0.0.0.0` explicitly, within the trusted-network boundary of the debugging guide.

## 2026.1.184-dev - 2026-12-04

### Fixed

- The documentation gates follow the model cutting change, whose merge left two build-tool test modules behind. `test_docs_model_format.py` pinned the parser counts from before `CutVolume` and `Sever` (32 token groups and 59 parser tokens instead of 33 and 60), omitted the retired `Cut` from the removed legacy directives and quoted the `## Cut volumes` heading and the 36-vertex rule that the rewritten guide no longer contains. `test_docs_description_translations.py` pinned the description inventory at 5393 entries with 147 in the model-format domain instead of 5396 and 150. The `Validate documentation` job of the push validation stopped on the first of these tests.

### Migration

- The Engine API, formats and resources are unchanged: only the expected values of build-tool tests change, so the project needs no migration.

## 2026.1.183-dev - 2026-12-03

### Changed

- Model cuts are rebuilt around two new `.fo3d` directives. `CutVolume <volume> <layer-list|All> <shape-list|All>` (a `~` layer prefix removes a layer from the list, as in `All-~Layers::Backpack`) removes geometry inside baked primitives: `ModelInfoBaker` classifies every selected shape as a box (all vertices on the corners of its local bounds) or an axis-aligned ellipsoid and writes the primitive into the baked description, so the client no longer loads cut files. `Sever <bone> <layer-list|All>` separates the skin of a bone subtree: a vertex belongs to the subtree when at least half of its skin weight does, crossing triangles are split along that boundary into coincident vertices of both sides, and every vertex keeps only the influences of its own side. A cut mesh stays indexed, gains one interpolated vertex per cut edge, is cached per composition in `ModelManager`, and only an opened batch is drawn without back-face culling. The default `3D_Skinned` and `3D_NormalMapping` effects shade back faces as the inner side and discard body and shadow fragments that lie below the ground plane of a model with an active cut or sever (`GroundPosition.w` carries the tolerance, `0.04` model units).
- `MODEL_DESCRIPTION_SCHEMA_VERSION` is 6: a link stores cut-volume primitives and severs instead of cut entries.

### Fixed

- Box cut shapes never removed anything: the bounds were computed with minimum and maximum swapped, one vertex test compared `z > BBoxMax.z`, and the shape transform was ignored. A box exported with 24 vertices was treated as a sphere of half its X extent.
- Unskin left a vertex whose every influence lay on the other side bound to that side, because the reassignment branch was unreachable; the vertex stretched after the parts separated. It also skipped a whole batch that lacked one of the bone pair.
- A volume that crosses only the middle of a triangle cut nothing because the test looked at triangle vertices alone; such a triangle is now subdivided until a vertex falls inside.
- A cut no longer de-indexes every batched mesh and no longer multiplies the vertex count by three to four.

### Migration

1. Introduced in 2026.1.183-dev; the previous revision range is 2026.1.182-dev and earlier. Affects every `.fo3d` that uses `Cut`, the baked model description format, and client resources baked by an older Engine.
2. Removed: `Cut <file> <layers> <shapes> <unskin-bone-1|-> <unskin-bone-2|-> <unskin-shape|~shape|->`. Its shape kind came from the baked vertex count (36 vertices meant a box, anything else a sphere of half the X extent), and two bones with a sphere moved influences across a boundary. Replacements: `CutVolume <file> <layers> <shapes>` for geometry removal and `Sever <bone> <layers>` for skin separation. File paths, `All` layer expansion (every layer except the declaring one), hyphen lists and shape names keep their meaning.
3. Detection: `rg -n "^\s*(Root\s+)?Cut\s" --glob "*.fo3d"`; an unmigrated description fails `BakeResources` in `ModelInfoBaker` as an unknown token. Shapes that are neither a box nor an ellipsoid fail with `Cut shape is neither a box nor an ellipsoid`, flat ones with `Cut shape is flat along an axis`, skinned ones with `Cut shape must be a static mesh`, an unknown sever bone with `Bone for token not found in model`.
4. Transformation: `Cut F L S - - -` becomes `CutVolume F L S`. `Cut F L S B1 B2 U` becomes `CutVolume F L S` plus `Sever <subtree bone> L`, where the subtree bone is the root of the part that the unskin shape moved away; remove the unskin shape from the volume file or list the cut shapes explicitly, because `All` now includes every drawable shape. Re-check box shapes that were authored for the old box path: they now remove geometry.
5. Rebake resources (`BakeResources`); the `MODEL_DESCRIPTION_SCHEMA_VERSION` change rejects older baked descriptions with `Unsupported baked model description schema`. Rebuild the client.
6. No persisted data migration is needed.
7. No network compatibility marker change: server and client already require resources from one bake. Mixed old-client and new-resource sets are rejected by the schema check.
8. Acceptance: `RunUnitTests` (`[cut]` and the model baker cases), a clean `BakeResources`, and a visible check of every cut animation with and without attachments.

## 2026.1.182-dev - 2026-12-03

### Added

- Add the FOFRM root key `Effect = <path>.fofx`: the image carries its own render effect. The baker serializes the path into the sprite resource, and the client binds the loaded effect to the sprite and every frame of a sheet, so the picture draws with it on the map, in the Mapper and in the GUI. Only the descriptor's own key applies; `Frame`, `Frames` and `Source` references contribute pixels, not their effect. The key is root-only and must name a `.fofx` path; a missing effect file fails the sprite load in the client.
- Add the `Item.SpriteEffect` resource property: an explicit effect override for one item's map sprite. It wins over the image's FOFRM `Effect` and over the default effect of the item's draw pass (tile, roof, flat or generic); an empty value keeps them. The client resolves it when the item view is created and again whenever the property changes, so it survives item re-creation, map reloads and runtime static items and a script can set or clear it live. A missing effect resource fails the bake like any other `Resource` property.

### Changed

- Map sprites choose their effect as the item's `SpriteEffect`, then the sprite resource effect, then the entity's pass effect. Effect script values addressed to an entity target the effect the entity actually draws with.
- `Game.SetEffect` no longer rebinds the draw effect of one item or critter: `GenericSprite` and `CritterSprite` accept only the shared slot (subtype `0`), and any other subtype throws instead of silently doing nothing for a missing entity. An item picks its own effect through the `SpriteEffect` property.
- Sprite resources advance to version 4: the header carries a uint16 effect path length and its bytes after the direction count. `MigrationRule Version` advances 91→92, which also rebuilds every effect so its info artifact gains `[EffectVertexInputs]`.
- The bake now validates render effects named by resources. After every pack has baked, each authored FOFRM root `Effect` must exist in the baked output and read only `Vertex2D` vertex inputs, and `Item.SpriteEffect` values are checked the same way while prototypes and maps are validated. A mismatch fails the bake with the descriptor or prototype, the effect and the first offending input. `EffectBaker` records the live vertex inputs of every pass in a new `[EffectVertexInputs]` section of the `.fofx-N-info` artifact, and an image's `Effect` is now a declared resource dependency, so `Baking.FilterResources` keeps the effect in the shipped packs.

### Fixed

- The build-tool regressions job skips the Android format probe on a Clang without `-Wformat-signedness`. Its first hosted run stopped in the runtime group: `test_android_curve_diagnostic_matches_variadic_argument` fell back from the pinned `clang-20` to the runner's Clang 18, which rejects the option itself, so all three Android targets failed and the packaging and documentation groups never ran. The probe now compiles a one-line snippet with the option and skips the test when the compiler rejects the option itself.
- The native audits and the documentation gates accept the sprite effect change. The exception-safety baseline carries 88 re-derived bodies, nine new rows and one level change, and drops the removed `ImageImport::CheckEnabled`; `AudioBaker::IsBakeableExtension` is `NoThrow` now that the disabled-importer refusal is gone. The SPARK saver name is a literal again, because the allocator audit rejects the explicit `std::string` built for it, and the screenshot test and the description inventory counts follow the renamed constant and the regenerated references.

### Migration

- Rebuild the baker, clients and tools together and force-rebake every image: version 3 sprite resources are rejected with an explicit version error.
- FOFRM `Effect` is no longer refused with `FofrmRetiredEffect`. A descriptor that still carries an old `Effect` line now applies that effect; remove the line if the image should keep the consumer's effect.
- Replace `Game.SetEffect(EffectType.GenericSprite, itemId, path)` with a write of `Item.SpriteEffect` (an empty value restores the image or pass effect), and drop per-critter calls: critters have no per-entity effect property. The shared slot call with subtype `0` is unchanged.
- No data migration is required for `Item.SpriteEffect`: it is new and defaults to empty. Regenerate the managed API and rebake so the property reaches scripts and baked prototypes.
- The audit baselines, the build-tool test and the documentation counts need no project migration.

## 2026.1.181-dev - 2026-12-02

### Changed

- An unattended process (`Common.NonInteractive`, or any headless application) no longer ends on every reported error. The new `Common.FatalOnReportedError` (`bool`, default `false`) decides: with `false` a non-fatal report that code continues past, such as a script handler exception passed to `exceptions::report_and_continue`, is logged with its stack and ends only the action that raised it, so one failed action no longer disconnects every player. A fatal error (`report_and_exit`, `FO_STRONG_ASSERT`, a failed startup) and any error before the application exists still end the process. With `true` any reported error requests a failed exit, the previous rule for automated test and AI-control runs; the generic AiControl launcher sets it together with `Common.NonInteractive`. Direct `Application::ShowErrorMessage` calls are unchanged.

### Fixed

- A character whose stored holder list contains a custom entity with a prototype retired by a `///@ MigrationRule Proto <Type> Remove <Name>` rule loads again. `EntityManager::RestoreCustomEntity` treated the empty document that signals a deliberate drop as an unreadable record, so the whole critter load failed with `Critter data base loading error` and `Game.LoadCritter` threw at login. The retired entry is now skipped silently like a retired critter, item, map or location: the holder list loses only that id, siblings and the holder load normally, and the pruned list is stored. A genuinely missing or unreadable record still fails the load and leaves the stored holder lists unchanged.

### Migration

- Projects require no data or API migration. A save that previously failed to load because of a retired custom-entity prototype now loads without that entry; keep the `Proto <Type> Remove` rule as a permanent tombstone. Every main config that lists the `Common` settings, as the shipped examples do, must add `Common.FatalOnReportedError` after `Common.NonInteractive`: the config baker rejects a config that leaves an exported setting uninitialized with `Uninitialized server setting Common.FatalOnReportedError`. Behavior changes for every unattended process that does not set it: a reported non-fatal error no longer ends it. A project whose automated test, AI-control or CI launches relied on that exit must set `Common.FatalOnReportedError = True` for them (the Engine AiControl launcher does); `Common.NonInteractive` is unchanged. No network compatibility marker changes.

## 2026.1.180-dev - 2026-12-01

### Added

- `Map.ManualScroll` (`ScrollDirection`) and `Map.ManualScrollSpeed` (`int32`) are client and Mapper map properties (`Client Mutable`) holding the manual-scroll directions a map view follows each frame and the speed, in pixels per second, it follows them at. A new map view starts with `ManualScroll = None` and `ManualScrollSpeed` equal to the `Hex.ScrollSpeed` setting, so a script that never writes either property scrolls exactly as before. Zero stops manual scrolling and the speed must be zero or greater. Settings stay read-only, so writing the property is how a project offers a player-adjustable scroll speed. Neither property is saved or sent over the network, and both take the last two Map property indices, so the numbers of all existing Map properties are unchanged.

### Removed

- `Map.GetManualScroll()` and `Map.SetManualScroll(ScrollDirection dirs)` are replaced by the `Map.ManualScroll` property. The `ScrollDirection` flags, their per-frame consumption by the map view and the default `None` keep their meaning; only the access changed from two script methods to one property. The native `MapView::GetManualScroll()` and `MapView::SetManualScroll(ScrollDirection)` keep their names as the property accessors, but `SetManualScroll` is no longer `noexcept`.

### Migration

- Affected: client and Mapper scripts that call `Map.GetManualScroll()` or `Map.SetManualScroll(...)`, which exist through 2026.1.179-dev and are removed in 2026.1.180-dev. Server scripts never had them.
- Detection: search managed scripts for `GetManualScroll(` and `SetManualScroll(`. An unmigrated call fails compilation in the client and Mapper roles with `CS1061` (`'Map' does not contain a definition for 'GetManualScroll'`); a project without such calls needs no change.
- Before and after: `map.SetManualScroll(directions);` becomes `map.ManualScroll = directions;` and `ScrollDirection current = map.GetManualScroll();` becomes `ScrollDirection current = map.ManualScroll;`. To change the speed, assign `map.ManualScrollSpeed = pixelsPerSecond;`.
- Steps: update the scripts, regenerate the managed API, then rebuild and rebake the client and Mapper from the same build.
- No persisted-data conversion, `MigrationRule` or network marker change is needed: both properties have `Client` scope and are neither saved nor sent, and the existing Map property indices do not change. Use client and Mapper binaries, generated bindings and bakes from the same build.
- Acceptance: an unmigrated `GetManualScroll` or `SetManualScroll` call fails at compile time, and scripts that do not touch manual scrolling keep their results.

## 2026.1.179-dev - 2026-12-01

### Fixed

- Run the remaining build-tool regression tests in the validate workflow. 86 of the 205 files under `BuildTools/tests/` (the managed, runtime and platform, packaging and build, and documentation tooling; 954 tests) were named by no workflow step, so a change to them reached master without running there. The new `buildtools-regressions` job runs them in four `python3 -m pytest -q` groups on `ubuntu-24.04`; a test whose tool is absent still skips itself.

- The AiControl listener unit tests take the next port again when another process holds one. The retry compared `what()`, which carries the exception name and its context lines, with the bare message, so it never matched and an occupied test port failed the suite with `Address already in use` instead of being skipped.

### Migration

- Projects require no migration: only the validate workflow, its description in the testing guide and the retry of one engine unit-test helper changed.

## 2026.1.178-dev - 2026-12-01

### Fixed

- A zero-alpha map sprite stays eligible for explicit drawing through `Map.DrawEntitySprite` with its independent effect and color. Ordinary drawing and visibility queries keep the sprite invisible. Explicitly hidden sprites stay hidden in both paths, and items configured for hidden-sprite hit testing remain selectable.

### Migration

- Projects require no data, API, or configuration migration. Scripts using an independent effect may now draw an otherwise visible entity at zero map alpha.

## 2026.1.177-dev - 2026-12-01

### Fixed

- Give the database committer its stop-request grace in code. 2026.1.147-dev announced this change, but it did not reach master with those notes: the committer still panicked as soon as it woke on a failed backend with inactive commits, and a spurious wake between the failure and the owner's stop request ended in `Database panic shutdown timed out`, which terminated the whole unit-test run in CI twice. The committer now waits up to ten milliseconds for the stop request, or for a commit period to begin, before it panics; a failure nobody stops still panics. `DataBaseStopRequestOutrunsThePanicOfAFailureMetWhileCommitsAreInactive` pins the quiet shutdown.

- The standalone Effekseer editor links zlib again on MSVC. The zlib update renamed the static import library from `zs.lib` to `libzs.lib`, `libzsd.lib` in Debug, while `ThirdParty/Effekseer/CMakeLists.txt` still passed the old names to libpng and to the link of the viewer, the material editor and the renderer, so the editor failed with `LNK1181: cannot open input file "zs.lib"`. The names follow zlib's CMake, and `BuildTools/tests/test_effekseer_zlib_library_names.py` keeps them tied to it in the validation workflow.

### Migration

- Projects require no migration: only the shutdown grace of the database committer and the link names of the auxiliary Effekseer editor build changed.

## 2026.1.176-dev - 2026-11-30

### Added

- `Game.SetMouseGrab(bool enable)` lets client and Mapper scripts request mouse confinement while the window has focus. Confinement follows the rendered viewport, including letterboxed windows. The client also confines the cursor during manual map scrolling. Requests take effect immediately, while window and focus changes refresh the viewport bounds.

### Migration

- No project migration, ABI, compatibility marker, or resource format change is required. The script method is additive.

## 2026.1.175-dev - 2026-11-30

### Fixed

- The Russian model format guide links its model shadow flag to the Russian rendering page section again. The link carried the English anchor `sprite-and-model-atlas-geometry`, which the Russian page does not have, and `Build documentation site` failed in `docs_site_artifact.py` with `model-format-guide:ru: local fragment is missing`.

### Migration

- No project migration or compatibility change is required. Only the anchor of one link in the Russian page changed.

## 2026.1.174-dev - 2026-11-30

### Changed

- The documentation browser audit clips its full-page evidence screenshots to the first 134217728 device pixels when a page is taller, so a long changelog no longer fails `Build documentation site` with `Unable to capture screenshot`. Every layout assertion still covers the whole page, and the report lists each clipped image under `clipped_screenshots`. `npm test` under `BuildTools/docs-browser` now also exercises the capture budget.

### Migration

- No project migration or compatibility change is required. The browser report gains `clipped_screenshots`, and the evidence image of a page taller than the budget shows its first rows only.

## 2026.1.173-dev - 2026-11-30

### Changed

- Whitespace normalization of a vendored file no longer carries an `(FOnline Patch)` marker. Removing upstream trailing whitespace, which `git diff --check` rejects in a changed line, is not a local edit; the marker stays reserved for differences that change what the upstream code does. The SDL, Dear ImGui and glslang files that carried such a marker lose it, and the third-party guide states the rule.

### Migration

- No project migration or compatibility change is required. No upstream line changes, only marker comments are removed. An audit of a vendored tree against upstream accepts a difference in trailing whitespace without a marker.

## 2026.1.172-dev - 2026-11-30

### Changed

- Update FreeType from 2.14.3 to 2.15.0, the latest release. The engine's module list keeps its meaning, and its twelve option lines are re-applied to the new upstream `ftoption.h`. The release adds support for the Open Font Format Edition 5 tables (`VARC` variable composites, fonts with more than 65536 glyphs), uses heap memory instead of a fixed pool for large anti-aliased glyphs and improves the TrueType version 40 interpreter. Variable composite glyphs stay enabled as upstream ships them; variable font axes stay disabled. The release's experimental HVF driver is pruned together with `mkfile`, and the pruning manifest now also lists `.clang-format`, which the copy always dropped. The release contains the fixes for CVE-2026-50811 and CVE-2026-95512; neither code path is built by the engine.

### Migration

- No project migration is required. Glyphs rasterize through the engine's allocator as before; a large anti-aliased glyph now takes its raster buffer from the heap instead of a fixed pool.

## 2026.1.171-dev - 2026-11-30

### Changed

- Update xwin from 0.9.0 to 0.10.0, the latest release. With 0.9.0 the preparation of the Windows SDK tree fails against the current Microsoft manifests: the `x86` splat stopped with `unable to find SDK libs for 'x86'` and the `x86_64` splat with `unable to find x86_64 headers for Win11SDK_10.0.26100`. 0.10.0 reads the corrected manifest paths and completes both splats; it also installs the OneCoreUAP headers for each architecture and adds symlinks for more debug libraries.

### Migration

- No project migration is required. Run `prepare-workspace xwin` once to replace the tree: the preparer removes the previous `xwin`, `xwin-tool` and `xwin-extra` directories and downloads the pinned release.

## 2026.1.170-dev - 2026-11-30

### Fixed

- The `win32` cross build with clang-cl failed in `StackTrace.cpp`. `stack_trace::save_resume_point` is a naked function on x86, and clang-cl rejects the C++ statement in front of its assembly block (`non-ASM statement in naked function is not supported`). The statement is now left out of clang builds; the MSVC build does not change.

### Migration

- No migration is required.

## 2026.1.169-dev - 2026-11-30

### Changed

- Update Emscripten from 6.0.8 to 7.0.1, the latest stable release. The toolchain moves from LLVM 22 to LLVM 23 (libc++ 22.1.8 to 23.1.3), and the default minimum browser versions rise from Chrome 85, Firefox 79 and Safari 15.0 to Chrome 93, Firefox 92 and Safari 15.4. The engine sets no minimum of its own, so a Web client built with default settings now requires these browsers; the minimum Node.js version stays 18.3.

### Fixed

- Two vendored sources failed under the new toolchain. Effekseer's aligned allocation selected its Emscripten fallback for 4.0 and later, because upstream tests `__EMSCRIPTEN_minor__ < 38` alone and versions since 4.0 report minor version 0; the fallback is now limited to Emscripten before 3.38 and declares the `malloc` it calls. GLM's half-float `overflow()` squared a `volatile float` in one statement, an unsequenced access that Clang now reports in every translation unit that includes the header; it reads the value once per statement.

### Migration

- No project migration is required. Run `prepare-workspace emscripten` once to replace a 6.0.8 workspace. The browser runtime marker does not name the SDK, so an already prepared Web lane keeps the managed runtime built by the previous SDK; remove its build directory `Workspace/build-web-client-Release`, or the markers `CLONED_*`, `BUILT_*` and `READY_*` under its `dotnet` directory, to rebuild the runtime with 7.0.1.

## 2026.1.168-dev - 2026-11-30

### Changed

- Update the Android NDK from r29 (29.0.14206865) to r30 (30.0.16248370), the latest LTS release. r30 moves LLVM from clang-r563880c to clang-r574158c, raises the maximum API level of the NDK sysroots to 37 and brings compiler fixes, among them a runtime segfault with LTO and nested exception handlers, a compiler hang with `-O3` on ARM and a miscompilation involving references and pointers. The compiler still reports clang 21.0.0, and the engine's native API level stays 23.

### Fixed

- The managed runtime could not be built for Android with r30. dotnet/runtime's Mono offsets tool parses headers with unversioned Android target triples such as `aarch64---android`, and r30 headers fail such a target with `Unversioned target triples are not supported!`. The runtime build now patches the tool to use the NDK wrapper targets with an API level (`aarch64-linux-android21`, `armv7a-linux-androideabi21`, `i686-linux-android21`, `x86_64-linux-android21`) and to search the NDK sysroot explicitly, because an Android target adds no include roots of its own. The runtime's native shims also drew 126 C++-compatibility warnings from r30's Clang; they stay C and are exempted through checked options in upstream's own warning list. The Android runtime marker names these patches, so every Android lane rebuilds its runtime on the next build.

### Migration

- No project migration is required. Run `prepare-workspace android-ndk` once to replace an r29 workspace; the managed runtime of each Android lane is rebuilt by its next build. `setup-mono` now also removes markers of its own runtime version that were written for a retired source patch set, so such a marker no longer makes a later build skip the runtime.

## 2026.1.167-dev - 2026-11-30

### Changed

- Update the Android SDK command-line tools from build 15859902 (22.0) to 16111833 (23.0), the newest stable package of the official repository. SDK preparation downloads `commandlinetools-<host>-16111833_latest.zip` and installs the same `platform-tools`, build-tools 36.0.0 and platform android-35 as before.

### Fixed

- SDK preparation could not download the command-line tools on macOS. Since build 15859902 the archives are published once per architecture, `commandlinetools-mac_arm64-<build>_latest.zip` and `commandlinetools-mac_x86_64-<build>_latest.zip`, while the archive name was built with the host tag `mac`; the tag now follows the host architecture.

### Migration

- No project migration is required. Run `prepare-workspace android-sdk` once; it replaces a workspace prepared with the previous build.

## 2026.1.166-dev - 2026-11-30

### Changed

- Update dotnet/runtime from v10.0.12 to v10.0.15, the source of the managed (Mono) runtime that applications with managed scripting link and of the class libraries they ship. The pin covers the 10.0.13, 10.0.14 and 10.0.15 servicing releases with their .NET security and non-security fixes. Upstream changes that reach this engine's subset are a fix for building with the latest MSVC, unsigned handling of the browser runtime's 4 GB pointers, a Mono interpreter fix for a miscompiled `newobj` whose target assigns through aliased byref arguments, OpenSSL 4 support in the cryptography shim and a fix for silent `fsync` errors on Unix. The engine's thirteen source patches apply to the new tag unchanged; the runtime subset, the CMake arguments and the published layout stay the same. The tag still declares patch version 13, so assemblies built from source report `10.0.13` in their version strings.

### Migration

- No project migration or compatibility change is required; managed sources compile without changes. The runtime markers carry the tag, so the next build of every host and target lane clones and builds v10.0.15 instead of reusing a tree prepared from the previous tag.

## 2026.1.165-dev - 2026-11-30

### Fixed

- `buildtools.py setup-mono` left the marker files of another runtime version in the workspace. After a runtime pin change a stale ready marker of the previous version stayed beside the tree published from the new tag, so a later build of the previous version reported the runtime ready and linked the new tree. The command now removes the clone, build and ready markers of every other version before it checks whether the runtime is ready; files that are not markers are not touched.

### Migration

- No project migration is required. A workspace that still carries markers of another runtime version loses them on its next `setup-mono` run, without rebuilding anything.

## 2026.1.164-dev - 2026-11-30

### Security

- Update zlib from 1.3.2 to 1.4, including the `gzwrite` buffer overflow fix (CVE-2026-85091), the minizip vulnerabilities and the Zip64 extra-field overflow fix, and memory-safety fixes after `inflateSync`, `inflatePrime`, `deflatePrime`, `inflateBack` and `gzseek`. The `contrib/infback9` fix (CVE-2026-4738) is outside the vendored payload. The engine keeps its no-tests, static-only and no-install CMake defaults. The API, defaults and compressed output are unchanged, the default build keeps its C89 language level and needs no C11 atomics flag on MSVC, and `z_off_t` defaults to `long` again, which no engine or project call site uses.

### Migration

- No project migration or compatibility change is required. Streams, archives and resource packs produced by earlier versions decode unchanged, because deflate output for the same input and settings is byte-identical. Native extensions that need 64-bit `gzseek` and `gztell` offsets on native Windows must define `_FILE_OFFSET_BITS=64`; the engine has no such code.

## 2026.1.163-dev - 2026-11-30

### Changed

- Update unordered_dense from 4.9.2 to 5.3.3. The library moves to a grouped index with SSE2/NEON probing and bounded probing for adversarial keys, and renames its internal hash entry points: `detail::wyhash::hash` becomes `detail::hash_bytes` for byte ranges and `detail::hash_int` for integers. Engine hashing calls these directly; the internal `hashing_ex` alias is gone. The `segmented_map` and `segmented_set` aliases gained a non-type template parameter, so they can no longer be template template arguments; the `map_collection` concept matches unordered_dense maps through its structural requirement. A set and a map share one class template, so an overload for the map alias can deduce a void mapped type from a set; the `copy_hold_ref` overloads read the holder type from the container, which discards such a deduction. The vendored header keeps the 4.8.1-compatible byte hash because the engine persists and transmits string hashes, and keeps the two MSVC warning fixes, so hash values do not change.

### Fixed

- The hashers of the engine pointer types (`ptr`, `nptr`, `unique_ptr`, `refcount_ptr`, `shared_ptr` and their nullable and deleting variants) called `ptr_hash` by an unqualified name from outside the engine namespace. The call resolved only through argument-dependent lookup, so hashing a pointer to a type declared outside that namespace, for example in an anonymous or project namespace, failed to compile; the call is now qualified.

### Migration

- No project data migration is required: hash values, persisted `hstring` hashes and network hash values are unchanged. An old/new probe over byte lengths 0 to 1000, integer inputs and the library's string funnels gives identical results, and the `HashedString` tests lock the persisted values. Specializations through `FO_DECLARE_TYPE_HASHER` and `FO_DECLARE_TYPE_HASHER_EXT` need no change. Native extensions that called `hashing_ex::hash` directly must use `ankerl::unordered_dense::detail::hash_bytes` for byte ranges and `ankerl::unordered_dense::detail::hash_int` for integers. Upstream removed `bucket_type::standard`/`big` and the seventh `BucketContainer` template parameter of `map` and `set`; the engine uses neither.

## 2026.1.162-dev - 2026-11-30

### Changed

- Update vkd3d from 2.1 to 2.2. libvkd3d-shader adds integral expressions in HLSL attributes, a dot-product vectorisation pass, initial namespace support, `isfinite()`, `GetDimensions()` and `.mips[][]`, parsing of `this` operands in the tokenized program format, the legacy `texm3x2*` and `texm3x3*` instructions, and the global-flag, IEEE 754 and `packoffset` compile options of shader API 2.2. The effect baker keeps requesting shader API 2.1. The static-library import/export fix, the MSVC `<unistd.h>` guard and the constant-buffer dynamic-indexing fix are preserved; the HLSL lexer and parser are regenerated, the grammar and IDL headers now come from the official 2.2 release tarball, and the engine source list follows the upstream `utf8.c` to `string.c` rename.

### Migration

- No project migration or compatibility change is required. The engine still requests shader API 2.1 and the same Direct3D targets; effect sources, settings, persisted data and network formats are unchanged. Compiled effect payloads are produced by the resource bake, so run a full bake after updating to refresh the Direct3D outputs; the `EffectBaker*` tests and a full bake revalidate bytecode and level-9 code generation.

## 2026.1.161-dev - 2026-11-30

### Changed

- Update glslang and SPIRV-Cross as one Vulkan SDK boundary from 1.4.357.0 to 1.4.363.0. glslang brings the 16.5.0 and 16.6.0 releases: `GL_EXT_split_barrier`, `GL_QCOM_multiple_wait_queues`, `GL_QCOM_image_processing3`, `GL_EXT_function_control_attributes`, `GL_EXT_cooperative_matrix_maintenance1` and `GL_EXT_optional_input_attachment_index`, stricter `abortEXT` and `printf` argument checks, constant folding of bit casts and hyperbolic functions, and fixes for undefined shifts, macro recursion, several out-of-bounds reads and the iomapper. SPIRV-Cross brings GLSL long-vector support and conservative depth, fixes the `row_major` push-constant order, HLSL undef-block declarations and loop zero-initializers, and adds Metal depth-clip emulation, reserved type names and struct-array stride fixes. The MSVC `/W4` shadow fix and the no-tests/no-install CMake defaults are preserved.

### Migration

- No project migration or compatibility change is required. Effect sources, the effect format, settings, persisted data and network formats are unchanged. Compiled effect payloads are produced by the resource bake, so run a full bake after updating to refresh the SPIR-V and Direct3D outputs; the `EffectBaker*` tests revalidate Direct3D bytecode and level-9 code generation.

## 2026.1.160-dev - 2026-11-30

### Security

- Update LibreSSL from 4.3.2 to 4.4.1, including the TLSv1.2 renegotiation out-of-bounds read fix and interoperability with peers sending more than 32 signature algorithms. Preserve all ten existing build/platform and const-correctness patches.

### Migration

- No project migration or compatibility change is required. Existing TLS and Noise settings, certificates and persisted data keep their meanings; secure-channel and real network reconnect paths are revalidated.

## 2026.1.159-dev - 2026-11-30

### Changed

- Update Tracy from 0.13.1 to 0.15.0, including the lock-event rewrite, deadlock detection and profiling UI improvements. Upstream now disables profiling by default, so the former default-off patch is retired.

### Migration

- No project migration or compatibility change is required. Profiling remains opt-in under existing presets and disabled by default. Validate enabled and disabled profiler configurations separately.

## 2026.1.158-dev - 2026-11-30

### Changed

- Update Dear ImGui from 1.92.9b to 1.93.0, including the revised ImDrawList stroke rendering, font/backend fixes and table regressions. Preserve the fresh-table NaN-weight guard.

### Migration

- No project migration or compatibility change is required. Existing GUI declarations and settings keep their meanings. `ImDrawListFlags` is merged into `ImDrawFlags`; the obsolete names are unavailable under `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`, which the Engine configuration defines, so custom `ImDrawList` consumers read `Flags` as `ImDrawFlags` and replace `ImDrawListFlags_AntiAliasedLines` with `ImDrawFlags_AALines`. The overlay lines of the Animation Viewer are adapted in this step. Custom `ImDrawList` consumers should also expect the documented half-pixel rendering differences rather than legacy offsets; native GUI and embedded-client checks are revalidated.

## 2026.1.157-dev - 2026-11-30

### Changed

- Update SDL from 3.4.14 to 3.4.20, including Windows relative-mouse, Vulkan binding, Android audio/input and controller fixes. Preserve the Android Java glue boundary; the revision header and its template carry the revision of the official release archive.

### Migration

- No project migration or compatibility change is required. Existing input, windowing, audio and renderer settings keep their meanings; native client interaction and all client platform builds are revalidated.

## 2026.1.156-dev - 2026-11-30

### Changed

- Update Effekseer from 1.80.6 to 1.80.8. Preserve the source-first Editor, shared zlib/libpng/Ogg/Vorbis wiring, English-only resources and Latin font subset; upstream's `size_t` draw-index offset conversion supersedes the previous local formatting/cast delta.

### Migration

- No project migration or compatibility change is required. Existing `.efk` and `.efkproj` content keep their formats and meanings; embedded-client effects and the standalone Editor are revalidated.

## 2026.1.155-dev - 2026-11-30

### Security

- Update mongo-c-driver from 2.4.0 to 2.5.9, including CVE-2026-129939 redaction of URI values in errors and logs. Cross-build, pruned-test, packaging and protocol consistency patches are preserved; upstream's handshake grouping supersedes the former MSVC preprocessor-memory patch.

### Migration

- No project migration or compatibility change is required. Existing MongoDB connection settings and persisted records keep their meanings. Review logs for previously unredacted credentials only as part of normal security hygiene, not as a data migration.

## 2026.1.154-dev - 2026-11-30

### Changed

- Update SQLite from 3.53.4 to the official 3.54.1 amalgamation. The published SHA3-256 and source ID are verified, and the retained sources remain byte-identical to upstream with the engine allocator configuration kept in CMake.

### Migration

- No project migration or compatibility change is required. Existing database files, schemas and persisted records keep their meanings; database reconnect, snapshot and persistence tests are revalidated.

## 2026.1.153-dev - 2026-11-30

### Changed

- Update meshoptimizer from 1.2 to 1.3, including stable permissive simplification, geometry-border fixes and codec optimizations while retaining the complete upstream core, including the new experimental remesher and normal generation.

### Migration

- No project migration or compatibility change is required. Existing model assets and baked mesh formats keep their meanings; deterministic model baking and mesh tests are revalidated before adoption.

## 2026.1.152-dev - 2026-11-30

### Changed

- Advance the `llvm-libunwind` pin from 23.1.1 to 23.1.6. The retained `libunwind/` payload is byte-identical between those releases, so no vendored source or local patch changes are required.

### Migration

- No project migration or compatibility change is required. Existing stack walking and crash-reporting behavior is unchanged; native consumers are rebuilt and tested to confirm the dependency boundary.

## 2026.1.151-dev - 2026-11-30

### Security

- Update ufbx from 0.23.0 to 0.23.1, fixing buffer and integer overflows, out-of-bounds access, truncated DEFLATE handling and XML geometry-cache external-file loading on malformed inputs.

### Migration

- No project migration or compatibility change is required. Existing FBX/model source assets and baked model formats remain unchanged; rebuilding and rebaking model consumers is sufficient.

## 2026.1.150-dev - 2026-11-30

### Security

- Update libpng from 1.6.58 to 1.6.59, fixing CVE-2026-46675 use-after-free after incomplete zTXt, iTXt or iCCP decompression and upstream allocation/CMake regressions.

### Migration

- No project migration or compatibility change is required. Existing PNG assets and baked formats remain unchanged; rebuilding and rebaking consumers is sufficient.

## 2026.1.149-dev - 2026-11-30

### Changed

- Update `earcut.hpp` from 3.2.3 to 3.2.4. Upstream's scoped `bMinX` and `diagMinX` names supersede the two former `(FOnline Patch)` bbox shadow fixes, so the vendored header now matches upstream exactly.

### Migration

- No project migration or compatibility change is required. Sprite mesh geometry and deterministic output are preserved, and the retired local patches have no remaining semantic delta to reapply.

## 2026.1.148-dev - 2026-11-30

### Changed

- Add `--allow-unpublished-baseline` to the Engine version writer for exact local `HEAD` baselines when `origin/master` is an ancestor, preserving validation and published-history checks without publishing local work.

### Migration

- The local-baseline mode requires no project migration or compatibility change. Ordinary publication keeps using the fetched `origin/master` baseline; local dependency commits may advance through the explicit mode without changing remote refs.

## 2026.1.147-dev - 2026-11-30

### Changed

- Update the bundled Catch2 test framework from 3.15.3 to the official 3.16.1 release assets.

### Migration

- Catch2 3.16.1 requires no project migration. Test names, filters, reporter integration, native APIs, persisted data, the compatibility marker and resource formats remain unchanged.

## 2026.1.146-dev - 2026-11-30

### Fixed

- Guard the Animation Viewer's joint axis arrows and their constants with `FO_ENABLE_3D`. The arrows read `ModelAxisTips`, a 3D model type, so a configuration without 3D models could not compile the viewer.
- End the shutdown collection of managed entity wrappers after a pass that finalizes none. A wrapper that a root still holds kept every pass of the collection running until the five-second budget was spent, and a backend with a large heap then reported `Managed finalizer queue did not drain within the shutdown budget` although its finalizer queue had drained on every pass. Each wait for the finalizer queue now has the budget to itself, no pass starts once the budget is spent, and the timeout remains for a finalizer queue that does not drain.
- Run `BuildTools/tests/test_managed_shutdown.py` in the validate workflow. The regression tests of the managed wrapper collection and the static cleanup had no workflow step, so the published loop reached master without running there.
- Reconcile the exception-safety baseline after #242. Seven functions kept a row for a body that no longer exists next to the row of the current one, and the hash of two changed bodies was missing, so `native_safety_audit.py exception-safety --require-classified` reported nine errors on master and the `Check formatting` job failed. The stale rows are pruned; the hashes of the `EndRendering` callbacks of `EffekseerExtension.cpp` and of `AnimationViewer::DrawOverlays` are refreshed with their levels and reasons unchanged.
- Regenerate the example config, the API model and the generated reference pages. The soft shadow setting arrived without `Examples/MechanicsSandbox/FOnlineMechanicsSandbox.fomain`, so both example validators stopped at `stale generated config`; the line anchors of the API reference and the anchors and contract digest of the map-format pages follow `Common.h`.

### Migration

- Projects require no migration: only the shutdown collection of managed entity wrappers and the Animation Viewer's build guard changed. A log that reported the timeout together with `still reachable` wrappers reports those wrappers alone after the update. The core scripts are compiled into every managed role at bake, so bake the managed roles again; the Animation Viewer guard matters only to a build without 3D models, which has to be rebuilt. The baseline rows, the example config and the generated pages change no API.

## 2026.1.145-dev - 2026-11-30

### Added

- Add `Render.ModelShadowBlur`, the blur radius of the projected 3D model shadow in logical sprite pixels; the default `0` keeps the hard-edged shadow. With a radius set, the model sprite factory draws the shadow passes alone into a mask target and composites the mask into the scratch frame through the new engine-internal `ModelShadow_Blur` effect, which blurs it in the same draw with a fixed 9x9 Gaussian read by 25 bilinear fetches, before the body passes. A radius above `4` renders the mask `ceil(radius / 4)` times coarser instead of widening the kernel, so every radius costs one extra target switch and the same fetches per frame pixel. `RenderEffect::ShadowPassesOnly` keeps the marked shadow passes alone, and `RenderEffect::IsPassDrawn` is the single pass rule for every backend, and a build without 3D support draws every pass; sprite frame and crop bounds reserve `1.25` times the radius around the projected shadow. A negative or non-finite radius is the hard edge, and the radius is clamped to `16`.

### Fixed

- Model and particle sprites left the one-pixel border of their atlas place unwritten, so a linearly filtered magnified sprite blended in whatever an earlier occupant of the place had left there; at zoom this shows as a fringe or a line along the sprite edge. Both sprite factories now copy the frame into its place as one batch (`SpriteManager::DrawRenderTargetCopies` with `MakeAtlasPlaceCopies`) that also replicates the frame's edge texels into the border.
- The Animation Viewer's sprite mode drew the baked frame into a render target that ImGui blended a second time, which showed translucent pixels — the blurred shadow among them — with squared alpha. The frame now replaces the target's pixels (`SpriteManager::DrawSpriteSizeUnblended`) and is blended once; the root crosshair and the diagnostic overlays are ImGui lines around the image.
- Fix the on-demand `BakerDataSource` of the Animation Viewer, the Particle Viewer and the Mapper throwing `Baked output file write time is not available` while indexing a project whose `Image`-baker pack holds no image. The shipped `Embedded` pack lost its only image when the default font became a TrueType face, so every project with the documented `Bakers = Image Effect RawCopy` layout hit it as soon as a model description asked for the sprite info of all packs. The sprite info of an image pack is now current by its pack fingerprint even when the pack has no image, which also stops a pack that lost its last image from serving its stale entries. An output that is current by fingerprint and has no input time reports its own write time; an output whose currency depends on timestamps still requires an input time, and the failure message names the path.
- The Vulkan backend drew every pass of a model effect even when a draw disabled its shadow passes. It now asks `RenderEffect::IsPassDrawn` like the Direct3D, OpenGL and SDL GPU backends do.

### Migration

- The atlas border and the single-pass shadow blur change rendering only: no setting, format, protocol or ABI changes. `Effects/ModelShadow_Blur.fofx` changed again, so rebake the `Core` pack together with the binaries. `SpriteManager::DrawTexture` and `SpriteManager::DrawRenderTarget` keep their behavior; native code that writes a rendered sprite into an atlas page submits `MakeAtlasPlaceCopies` through `DrawRenderTargetCopies` so the border is filled.
- No project migration is required. The setting defaults to `0`, so existing configurations keep the hard-edged shadow; set `Render.ModelShadowBlur` in the project configuration and rebake so the `Core` pack carries `Effects/ModelShadow_Blur.fofx`. Model effects keep their `ShadowPass` contract. In native code `ModelInstance::DrawSpriteFrame` takes an optional `ModelSpritePasses` selection and `CalculateModelSpriteLayout` takes a trailing shadow blur radius; existing callers keep their behavior through the default arguments. Test fixtures that stub the default effects by name must include `ModelShadow_Blur`. Network protocol, the `MigrationRule Version` marker, Managed ABI and the resource schema are unchanged; the generated settings surface gains the setting, so regenerate bindings and roll back configuration, binaries and bakes together.

## 2026.1.144-dev - 2026-11-29

### Fixed

- Carry the notes of 2026.1.143-dev under their own version and UTC commit date, 2026-11-29. The squash merge of #241 appended them to the dated notes that were current before it, so the publication check could not match the version to its notes.

### Migration

- Projects require no migration: only the English and Russian changelogs changed. The TrueType and Animation Viewer notes that the same merge placed a second time above the 2026.1.141-dev notes are removed there; each of them stays once, in 2026.1.141-dev.

## 2026.1.143-dev - 2026-11-29

### Fixed

- Return the native references owned by managed entity wrappers when each script backend shuts down. The engine can release these references even while a shared Mono heap still holds the managed objects. The backend counts the wrappers of each entity on the entity and holds one native reference for all of them, so building or finalizing a wrapper of an entity that other wrappers already hold costs one atomic update and leaves the entity's shared reference count alone; only its first wrapper and last finalization take the backend's lock.
- Restore the Engine native gates: shorten two comments to two lines, replace a range-for over raw pointers and a direct `.get()` cast in the map trigger code and its test, shorten the glyph rasterizer comment to two lines, and refresh the exception-safety baseline for the changed map trigger, spectator, model-axes, Animation Viewer, script-project and managed teardown functions and for the new and changed FreeType font functions.

### Migration

- Regenerate and compile all managed roles with the matching baker. Bake resources again and replace the native runtime and managed assemblies together. The loader rejects stale entry assemblies with `Managed core method not found in entry assembly` when a required lifecycle method is absent. Roll back the native runtime and its matching bake together. Save data, network compatibility and baked resource formats keep their existing contracts.
- Generated non-global event handles now hold their owner and are managed structs. Obtain the handle from the entity at the point of subscription or removal. If C# raises `CS8377` for a handle used with an `unmanaged` generic constraint, keep the entity in managed code and get the event handle when needed instead of copying the handle into unmanaged storage. Global event handles keep their previous layout.
- The native gate fixes change comments, a test and the audit baseline only, so they need no project migration.

## 2026.1.142-dev - 2026-11-28

### Fixed

- Render the validation checklists of the data representation, script backend, AI-assisted maintenance and repository creation guides as plain lists. Their task-list checkboxes reached the documentation site as disabled form controls without a label and failed the browser accessibility audit of every profile in both locales.

### Migration

- Projects require no migration: only the list markup of eight documentation pages changed. The documentation site is rebuilt from the same sources; no API, configuration, resource format or saved data is affected.

## 2026.1.141-dev - 2026-11-28

### Added

- Add FreeType-backed TrueType faces. `Game.BindFont` accepts an ordered fallback-face list (it replaces the path signature, see Removed), pixel size, `FontOptions`, and preload ranges; remaining letters rasterize on demand. TrueType layout is one glyph per codepoint with simple kerning, without complex shaping.
- Built-in default font. `FontManager::BindDefaultFont(bool skip_if_loaded)` binds `FontDefaults::Default` (`Fonts/FOnline-Regular.ttf`) at `FontDefaults::DefaultPixelSize` (`10`) to `FontType::Default` with normal hinting, a one-pixel outline for `FontFlag::Bordered`, the preload ranges `32-126`, `160-255` and `1024-1279`, and `AtlasType::IfaceSprites`. The `ClientEngine` and `MapperEngine` constructors call it right after `LoadDefaultSprites`, and the `Updater` calls it in place of its former `.fofnt` bind, so a bare executable draws text before any script runs. A slot that is already bound is left alone, and a script that binds `FontType::Default` replaces the font. The face lives in the Embedded pack (`Resources/Embedded/Fonts/FOnline-Regular.ttf`, 726636 bytes, about 290 KB compressed, 2922 glyphs including the ruble sign); a project overrides it by shipping its own `Fonts/FOnline-Regular.ttf` in a resource pack that provides that path, or by binding other faces through `Game.BindFont`. `ResourceUsage` lists the face as the referenced resource `Engine default font`.
- Colored TrueType faces. FreeType is built with `TT_CONFIG_OPTION_COLOR_LAYERS`, so a face with `COLR` version 0 layers over a `CPAL` palette (`FontFace::IsColored()`) renders with `FT_LOAD_COLOR | FT_LOAD_NO_HINTING`, always antialiased; the `Monochrome`, `Hinting`, `ForceAutoHint` and `Embolden` options do not apply to it. `RasterizedGlyph::Colors` carries straight-alpha colors, the glyph sheet keeps them (ordinary glyphs stay neutral grey 128, which the font shader doubles into the text color), and the bordered variant keeps the glyph colors under the outline.
- `BuildTools/bitmap_font_to_ttf.py` converts a `.fofnt` descriptor with its image, or a binary BMFont v3 `.fnt`, into a TrueType face. One bitmap pixel is 100 font units and the native size is `LineHeight + YAdvance` (rejected outside 1..255). A single-color font embeds an 8-bit `EBDT`/`EBLC` strike at the native size, drawn pixel for pixel by FreeType, plus outlines traced from the glyph coverage for every other size, with a no-op `prep` program so FreeType never auto-hints it; a multi-color font becomes `COLR` v0 layers over `CPAL`, one layer per distinct pixel color. The output is byte-identical between runs. `--check` converts in memory and fails when the output file is missing or differs from a fresh conversion. It needs `fontTools`, Pillow, `numpy` and `potracer` (committed faces were produced with fontTools 4.68.0, Pillow 12.3.0, numpy 2.5.1, potracer 0.0.4); `BuildTools/tests/test_bitmap_font_to_ttf.py` covers synthetic single-color and two-color fonts, determinism, `--check` and `--style`, and the `validate` workflow installs those versions and runs it.
- The original bitmap sources of the shipped faces (`Default`, `Big`, `Fat`, `Thin`, `Special`, `OldDefault`, `Numbers`, `BigNumbers`, `SandNumbers` as `.fofnt` plus `.png`) are kept outside the Engine, in the `fonline-historical-stuff` repository (folder `FontSources`); that is a provenance pointer, not a build dependency, and no Engine path refers to them. `.gitattributes` marks `*.ttf` binary and `*.fofnt` as LF text.
- Generated faces: `Resources/Embedded/Fonts/FOnline-Regular.ttf` and `Resources/Core/Fonts/FOnline-Big.ttf`, `FOnline-Fat.ttf`, `FOnline-Thin.ttf`, `FOnline-Special.ttf`, `FOnline-Old.ttf`, `FOnline-Numbers.ttf`, `FOnline-BigNumbers.ttf` and `FOnline-SandNumbers.ttf`; the three number faces are colored.
- The font-format contract (`BuildTools/FontFormatInterface.json`, `BuildTools/docs_font_format.py`) gains authoring rules for the converter and its `--check`, a derived default-font binding, Embedded capacity default, colored-face load flags and shipped-face inventory, and `font-format.binding.default-font`, `.default-font-override`, `.embedded-capacity`, `.truetype-only`, `.format.truetype-colored`, `.format.bitmap-source`, `.rendering.colored-glyphs` and `.validation.converter-current` entries. The generated model has 45 entries over seven pages, with Russian translations of every new description.
- Animation Viewer draws the local X (red), Y (green) and Z (blue) arrows of every ticked bone and attachment, so the direction an attached effect emits along (its local Y) and the tilt of a bone are visible, and lists the bones that only an attached model has (a stove outfit's smoke bone) under `Bones of attached models`, with their attachments, instead of leaving them out of the tree. `ModelInstance::GetBoneSpriteAxes` and `ModelAttachPoint::SpriteAxes` return the joint frame as sprite pixels (`ModelAxisTips`).

### Changed

- The native-codegen metadata parser (`BuildTools/codegen.py`, `docs_api.py`) reads the description of an `ExportValueType` struct field from the trailing comment on the member or the comment lines right above it, in addition to the `// fieldName: description` lines before the tag, which stay the only form for aliases and strong types. Describing one field in both forms is an error. `FontOptions` uses the member form. Documentation only: the compatibility hash does not change.
- The Engine draws text only from TrueType faces. `FontManager` keeps no bitmap-font loader, bind-time downscale or grayscale conversion, and the per-font `BakeScale`/`MakeGray` fields are gone.
- `Baking.RawCopyFileExtensions` defaults to `ttf ogv json ini` (was `fofnt bmfc fnt ttf ogv json ini`). The five example `.fomain` files and the three example `generate_config.py` files use `ttf acm ogg wav ogv json ini`. `RawCopyBaker` no longer resolves the image a font descriptor names as a resource dependency.
- `FO_EMBEDDED_DATA_CAPACITY` defaults to `400000` (was `200000`) in `BuildTools/cmake/stages/Init.cmake` and `BuildTools/cmake/ProjectInterface.json`, so the Embedded pack holds the default font. The generated CMake reference and the BuildTools README follow.
- `Game.BindFont` keeps its single exported overload and its generated symbol ID `script.method.client.Game.BindFont`, but the signature changes from `(FontType font, string fontFname, float32 defaultScale = 1.0f)` to `(FontType font, string[] faceFnames, int32 pixelSize, FontOptions options, int32[] preloadRanges)`. The new `FontHinting` enum and `FontOptions` value type join the API, so the native-codegen `ApiContract` inventory goes from `SymbolCount=2622` to `2634` with a new `InventorySha256`.
- The `ContentShowcase` and `MinimalMultiplayer` example scripts no longer bind the default font themselves.
- The font guide, reference, rendering, client, baking, testing and tools pages, both locales, describe the TrueType-only pipeline.
- Native test rigs that build a client, Mapper or updater add the default font through `AddDefaultFont()`, and the script fixture font is a TrueType face.

### Removed

- The `.fofnt` text-descriptor loader (`FontManager::BindFoFont`), the binary BMFont v3 `.fnt` loader (`FontManager::BindBmfFont`), `FontManager::BuildFont`, and the bind-time scaling and grayscale helpers (`BakeFontScale`, `ResolveFontScale`).
- The script overload `Game.BindFont(FontType font, string fontFname, float defaultScale = 1.0)`; only `Game.BindFont(FontType font, string[] faceFnames, int pixelSize, FontOptions options, int[] preloadRanges)` remains.
- `FontDefaults::Updater` (`Fonts/Default.fofnt`), replaced by `FontDefaults::Default` and `FontDefaults::DefaultPixelSize`.
- `RawCopyBaker::CollectResourceDependencies` and its font-image dependency collection; the `fofnt`, `bmfc` and `fnt` entries of the default `Baking.RawCopyFileExtensions`.
- Shipped `Resources/Core/Fonts/` files: `Default.fofnt`, `Default.png`, `Big.fofnt`, `Big.png`, `BigNumbers.fofnt`, `BigNumbers.png`, `Fat.fofnt`, `Fat.png`, `Numbers.fofnt`, `Numbers.png`, `OldDefault.fofnt`, `OldDefault.png`, `SandNumbers.fofnt`, `SandNumbers.png`, `Special.fofnt`, `Special.png`, `Thin.fofnt`, `Thin.png` (moved out of the Engine, with the `Embedded` copies of `Default.fofnt` and `Default.png`, to the `fonline-historical-stuff` repository, folder `FontSources`, as converter sources), and `CourierNewSmall.fnt`, `CourierNewSmall_0.png`, `CourierNewSmall.bmfc`, `DefaultExt.fnt`, `DefaultExt_0.png`, `Settings.bmfc` (deleted without conversion: Courier New is a commercial face and `DefaultExt` duplicated `Default`).
- The `fofnt_fields` and `bmfont_rules` collections of the font-format model and the generated `fofnt.md` and `bmfont.md` pages in `Docs/en/reference/font-format/`, `Docs/ru/reference/font-format/` and `Docs/generated/font-format/`.

### Fixed

- Restore the Engine unit tests after the trigger and TrueType changes: the trigger map fixtures compile their own script bytecode again, and the client engine script passes the face-list signature to `Game.BindFont` in its rejection probe.
- Count `--require-yaml-front-matter` in the helper CLI inventory test, which pinned the argument total of the previous revision and stopped the documentation job.
- Refresh the exception-safety baseline for the map trigger, Animation Viewer, analyzer switch and TrueType font changes: removed and re-signed functions are pruned or derived again, and every new function carries its level.
- Format the map trigger and movement reconciliation sources with `format-source`.
- Keep the formatting job green: three comments fit two lines, the trigger group search picks its two lists by index instead of ranging over raw pointers, and a movement test tags its subscription with the trigger id instead of casting a wrapper to a raw pointer.
- Copy TrueType fonts into the MechanicsSandbox embedded pack: its generator still listed the removed bitmap font formats, so the example client could not bind the default font.

### Migration

- Regenerate bindings and metadata: `Game.BindFont` takes the face-list signature only (the path overload is removed below) under the same stable ID. Add `ttf` to resource coverage and rebake packs because the default `Baking.RawCopyFileExtensions` now includes it. No saved-data or network conversion is required.
- Baseline master `2026.1.140-dev` to the next master version. The removed contracts have been available since `2022.1.0.wip`. Apply this record once per project, in the order below. Affected roles: Client, Mapper and updater native code and scripts (AngelScript and Managed C#), the Baker configuration, native extensions and native test rigs, resource packs and `.fomain` files. Server-only and persisted-data code is unaffected.
- Detection. Search the project scripts, native sources, `.fomain` files and generators, authored content and resource lists: `rg -n "BindFont\s*\(" Scripts SourceExt`; `rg -n -i "\.fofnt|\.fnt\b|\.bmfc|BindFoFont|BindBmfFont|FontDefaults::Updater|Fonts/Default" .`; `rg -n "RawCopyFileExtensions" -g "*.fomain" -g "generate_config.py" .`; `rg -n "FO_EMBEDDED_DATA_CAPACITY" .`; `git ls-files | rg "\.(fofnt|fnt|bmfc)$"`. A project that matches none of them, and ships no `Resources/Core/Fonts` path by name, does not use a removed contract. Dynamic font paths (a `.foinfo` `ResourceSet.Files` entry, a configuration string) are found by the same `Fonts/` search.
- `Game.BindFont(font, path, defaultScale)` removed. The regenerated API has no such overload, so every call with a path (two or three arguments) fails at script compile or bake: AngelScript reports that no signature of `Game::BindFont` matches the call, and Managed C# fails with no `BindFont` overload accepting the arguments (CS1501 or CS1503). Nothing compiles to the old behavior. Before and after (a `Big` slot drawn at 0.8 of its 26 px native size, and the default slot):

  ```angelscript
  // Before
  Game.BindFont(FontType::Default, "Fonts/Default.fofnt");
  Game.BindFont(FontType::Big, "Fonts/Big.fofnt", 0.8f);

  // After: the Default line is deleted (the Engine binds it); the face path is a TrueType face from the table below,
  // the pixel size is the native size times the old scale (26 * 0.8 = 20.8, rounded to 21), the other arguments are neutral
  int[] ranges = {32, 126, 160, 255, 1024, 1279};
  string[] big = {"Fonts/FOnline-Big.ttf"};
  Game.BindFont(FontType::Big, big, 21, FontOptions(), ranges);
  ```

  ```csharp
  // After (Managed C#; the regenerated project API is authoritative for the exact parameter types)
  Game.BindFont(FontType.Big, new[] { "Fonts/FOnline-Big.ttf" }, 21, new FontOptions(), new[] { 32, 126, 160, 255, 1024, 1279 });
  ```

  Valid inputs keep their meanings: the slot value, the atlas (`AtlasType::IfaceSprites`) and the rebind semantics (replaces the slot, clears cached layouts) are unchanged. The scale parameter has no equivalent: bind at the pixel size you want. A face converted from a bitmap is exact at its native size and scales through traced outlines at other sizes (a colored face scales its pixel grid), so the old area-average downscale and the new rendering differ and each rescaled slot needs a visual check. Pass preload ranges for every codepoint the slot must not rasterize lazily, and `FontOptions()` unless you need hinting, outline width (`FontFlag::Bordered` now needs `OutlineWidth` above zero) or kerning.
- `.fofnt`, `.fnt` and `.bmfc` runtime support removed; shipped faces replaced. Native code that called `FontManager::BindFoFont` or `BindBmfFont` fails to compile: bind a TrueType face through `FontManager::BindTrueTypeFont`. A `.fofnt` or `.fnt` path passed to the face list throws at bind: `Font file not found` when the file is not delivered (it is no longer raw-copied by default), and `FreeType could not open the font` when it is. Replacement faces, with their native pixel sizes (bind at this size to reproduce the old layout):

  - `Fonts/Default.fofnt` (Core and Embedded copies) becomes `Fonts/FOnline-Regular.ttf`, native 10, in the Embedded pack and bound by the Engine;
  - `Fonts/Big.fofnt` becomes `Fonts/FOnline-Big.ttf`, 26; `Fonts/Fat.fofnt` becomes `Fonts/FOnline-Fat.ttf`, 20 (a project scale of `0.8` is pixel size 16); `Fonts/Thin.fofnt` becomes `Fonts/FOnline-Thin.ttf`, 28; `Fonts/Special.fofnt` becomes `Fonts/FOnline-Special.ttf`, 12; `Fonts/OldDefault.fofnt` becomes `Fonts/FOnline-Old.ttf`, 12;
  - `Fonts/Numbers.fofnt`, `Fonts/BigNumbers.fofnt` and `Fonts/SandNumbers.fofnt` become the colored `Fonts/FOnline-Numbers.ttf` (17), `Fonts/FOnline-BigNumbers.ttf` (24) and `Fonts/FOnline-SandNumbers.ttf` (13); a colored face is drawn in its own colors multiplied by the text color, and a neutral grey text color (128, 128, 128) shows them as authored;
  - `CourierNewSmall.fnt`, `DefaultExt.fnt` and both `.bmfc` files have no replacement. Ship a licensed TrueType face of your choice for a monospace or extended-glyph slot, or convert your own bitmap font. A project that owns its bitmap fonts runs `python BuildTools/bitmap_font_to_ttf.py SOURCE.fofnt OUTPUT.ttf --family "Name"` (a binary BMFont `.fnt` is also accepted) and runs the same command with `--check` against the source in its validation, keeping the sources outside every resource pack. The Engine's own bitmap sources are not in the Engine tree (see Added).
- `FontDefaults::Updater` removed. Native code that named it fails to compile; use `FontDefaults::Default` (`Fonts/FOnline-Regular.ttf`) and `FontDefaults::DefaultPixelSize`, whose meaning is the Engine default font in the Embedded pack. Native test rigs, and any code that builds a `ClientEngine`, `MapperEngine` or `Updater` over its own resource source, must provide `FontDefaults::Default`: the constructors bind it, and a missing face throws `Font file not found`.
- `Baking.RawCopyFileExtensions` default changed. A `.fomain` or generator that sets the value explicitly keeps it, so delete `fofnt`, `bmfc` and `fnt` from it only when no such file is shipped; keep `ttf`. A project that relied on the default to deliver `.fofnt`, `.bmfc` or `.fnt` no longer gets them, which is intended. With `Baking.FilterResources`, a font image is no longer retained by naming its descriptor; the descriptor is not parsed.
- `FO_EMBEDDED_DATA_CAPACITY` default raised to `400000`. A project that sets `FO_EMBEDDED_DATA_CAPACITY` explicitly, or has it cached, keeps its value and must make sure the compressed Embedded pack (about 290 KB with the default font) still fits it; use a multiple of `10000` at least `400000` when the default font is kept. Reconfigure after changing it.
- Ordered steps: update scripts, native code, `.fomain` files and generators as above; convert or replace the project's own bitmap fonts and run the converter `--check`; reconfigure (the capacity default and the changed settings default are configure and codegen inputs); regenerate the script API, managed bindings and metadata; rebuild Client, Mapper, Baker, native extensions and unit tests; force-rebake and deploy server and client resources from one bake (`ForceBakeResources`); repackage. Roll back binaries and resources together.
- Persisted data: none. No entity property, `MigrationRule` operation, stored document or save conversion is introduced.
- Compatibility: the manual `MigrationRule Version` marker is not advanced by this change and stays `0.0.90`. No network message, serialization, resource schema (`SpriteResource` v3 and the raw-copy resource container are unchanged), updater format, Managed ABI (`9`) or client runtime host ABI (`3`) changes. The removed script export and the changed `Baking.RawCopyFileExtensions` default are hashed by codegen into `FO_COMPATIBILITY_VERSION`, so a client, server and resource set built before and after this change reject each other without a manual bump. Deploy matching binaries and resources together.
- Acceptance: a script that still calls the removed overload fails to compile or bake before gameplay; a project without font usage keeps its results and gains a default font; migrated slots bind, measure and draw at the chosen pixel sizes. Run the font and documentation checks (`python BuildTools/docs_font_format.py --check`, `python BuildTools/tests/test_docs_font_format.py`, `python BuildTools/tests/test_bitmap_font_to_ttf.py`), the native unit tests and a visible client check of regular, bordered, colored and localized text for each bound slot. The native build and visible checks are separate gates from this documentation record.
- `ModelAttachPoint` has a new `SpriteAxes` member before `ParentIndex`; native code that builds it with positional or ordered designated initializers adds the member. Scripts, content formats, the runtime API and the compatibility marker are unchanged.

## 2026.1.140-dev - 2026-11-27

### Added

- Add `ManagedScript.DisableAnalyzers`, `False` by default. With `True` the generated script project carries `RunAnalyzers=false`, so the script compilation runs no Roslyn analyzer (the SDK `CA*` rules, the `IDE*` rules enforced in the build, project analyzers and analyzer packages) and its diagnostics no longer gate the bake. A project trades that gate for build time: in the measured Last Frontier script build one rule accounts for about 96% of the compilation, and skipping analysis takes one configuration from about 16 minutes to under one. The managed host is never analyzed, and flipping the value regenerates the script project, so the scripts recompile in either direction.

### Migration

- Projects require no migration. The default `False` emits nothing new, so existing builds analyze exactly as before. A project that sets `ManagedScript.DisableAnalyzers = True` for a quick local profile must keep a separate gate that analyzes the scripts, such as a CI step running the analyzers or a release sub-config that sets the value back to `False`, because a bake with `True` reports no analyzer diagnostic.

## 2026.1.139-dev - 2026-11-26

### Added

- Add the opt-in benchmark `StaticTriggerWalkStepCost`: it walks a critter with a footprint of 0 and of 2 across open ground, bands of 360 and 3600 hexes, a chain of identical and of differing touching items and a row of large identical blocks, and prints `TRIGGER_STEP_COST` lines in nanoseconds per step.

### Fixed

- Fire map triggers for the whole footprint of a critter. `Map::VerifyTrigger()` looked only at the hex under the critter's center, so a vehicle or other critter with `Multihex` above 0 could not trigger an item whose hexes lie within its footprint but never under its center, for example a global-map exit band that borders hexes the footprint cannot enter. A trigger is now entered when any footprint hex lands on it and none did before, and exited when no footprint hex remains on it; identical triggers that touch each other by hex (same prototype and the same properties apart from `Hex` and `MultihexMesh`) count as one trigger. This applies to static and dynamic triggers.

### Migration

- Projects require no data migration. `OnStaticItemWalk`, `TriggerScript` and `OnCritterWalk` now fire per trigger rather than per hex: a step between two hexes of the same trigger, or between identical touching triggers, no longer reports an exit followed by an entry, and a critter with `Multihex` above 0 reports triggers anywhere under its footprint, not only under the center. Review handlers that count entries per hex or assume `cr.Hex` lies on the trigger, and content that places a trigger within the footprint of a critter that should not set it off. The runtime API, compatibility marker and resource format are unchanged.

## 2026.1.138-dev - 2026-11-26

### Added

- Add `--require-yaml-front-matter` to `BuildTools/markdown_links.py`: it reports a front matter value that holds `: ` outside quotes, the shape YAML reads as a second mapping, so the defect is found before the site build. The Engine's formatting job enables it.

### Fixed

- Quote the English and Russian titles of the project quality-gates page, so their front matter parses and the documentation site builds.
- Build the ConfigBaker unit-test resource pack fixture with its metadata include pattern passed as a format argument.
- Shorten the comment of `Map::IsHexOffsetSettled` to two lines, so an embedding project's comment audit accepts it.
- Refresh the exception-safety baseline for the hex offset settle: the seven changed bodies keep `Basic` with their current body hash, and `Map::IsHexOffsetSettled` is classified `Strong`, so `exception-safety --require-classified` passes again.
- Regenerate the four public example configs (`MechanicsSandbox`, `MinimalMultiplayer`, `ContentShowcase`, `PackagingMatrix`) with their generators, so each carries the new `ServerNetwork.MaxPropertyDataSize` default of 8 bytes.

### Migration

- Projects require no migration: only documentation, a documentation checker option, a comment, generated example configs, the exception-safety baseline and test code changed. Enable `--require-yaml-front-matter` where a site generator parses front matter; a value it reports needs quotes.

## 2026.1.137-dev - 2026-11-26

### Fixed

- Settle the hex offset of a stopped critter on the server. A critter stopped between two steps (death, interruption) kept the lag offset of its plan, which can reach into the next hex, and the following plan inherited it as its end offset. The client re-homes such an offset to the next hex when a plan ends, so a stopped critter, a corpse after its death slide in particular, was drawn and interacted with one hex away from the hex the server used for distance checks. `StopCritterMoving` now drops an offset that leaves its hex, and a plan that ends with such an offset sends the final position to clients
- Add hex offsets to the `MOVESYNC` trace: `start_off`/`end_off` on `move_start` and `move_recv`, `off` on `stop`, server `send kind=pos` and `pos_recv`, `off_before`/`off_after` on `arrive`

### Migration

- Projects require no migration. A critter that stops between two steps now keeps its own hex offset, so a project that read the old offset of a stopped critter sees `0,0` instead of a value that reached into the next hex. The `MOVESYNC` trace lines gain fields; parsers that read `key=value` pairs are unaffected.

## 2026.1.136-dev - 2026-11-26

### Changed

- Lower the default of `ServerNetwork.MaxPropertyDataSize` from 65536 to 8 bytes, the size of the largest scalar property value. A client property write with a larger declared size is refused as a malformed frame before the rest of the message is read, so a client cannot push bulk data through a writable property by default. `0` still leaves only `ServerNetwork.MaxMessageSize`.

### Migration

- A project that lets clients write a string, array, dictionary or struct property larger than 8 bytes must set `ServerNetwork.MaxPropertyDataSize` to at least the largest such payload in its main config; a project that writes only scalars needs no change. Set the value to the size of its largest client-writable property to keep the ceiling as tight as possible. The bundled examples set the setting explicitly.

## 2026.1.135-dev - 2026-11-25

### Fixed

- Preserve JSON objects when copying AiControl listener test responses, so protocol, command and shutdown checks exercise the actual responses.
- Keep native safety audit subcommand help aligned consistently across supported Python versions, and regenerate the helper CLI reference.

### Migration

- Projects require no migration: only test code and CLI help formatting changed; runtime behavior and command syntax are unchanged.

## 2026.1.134-dev - 2026-11-25

### Fixed

- Compare pointers with `NULL` explicitly in the vendored libmongoc handshake and in the OIDC user-callback query, so the Windows server build completes with MSVC 19.52. After the BSON validator fix, both conversions still stopped that build with `C4047`.
- Drop the terminal periods of nine comments in `BuildTools` and the script test harness example so the embedding project's comment audit passes again.

### Migration

- Projects require no migration. The handshake reports a Kubernetes orchestrator only when `KUBERNETES_SERVICE_HOST` is set, and the OIDC cache reports a user callback only when one is installed, as on every other compiler. The runtime API, compatibility marker and resource format are unchanged.

## 2026.1.133-dev - 2026-11-25

### Added

- Add the Project Lifecycle documentation section (`Docs/en/how-to/project/`, Russian mirror under `Docs/ru`) for a game team that embeds the Engine: [Project Lifecycle](../how-to/project/index.md), workstation setup, repository creation, a VS Code workspace guide for the FOnline Tools and AngelScript debugger extensions, quality gates, project tests, continuous integration, data migrations, versioning and releases, and an optional AI-assisted maintenance pattern. Add [Troubleshoot Project Setup](../troubleshooting/setup.md), [Runtime and Tool Log Files](runtime/log-files.md), [Choose a Script Backend](../explanation/scripting-runtime/choosing-a-backend.md), [Choose How to Represent Game Data](../explanation/entity-and-property-model/choosing-a-representation.md) and the contributor page [Maintain the FOnline VS Code Extensions](../contributing/tooling/vscode-extensions.md). Extend [Upgrade an Embedding Project](../how-to/migration/engine-upgrade.md) with the Git commands that record the three Engine identities, the skipped-range changelog listing, the consumer-impact search, batching guidance and an update plan skeleton.
- Add `BuildTools/find-python.sh` and `BuildTools/find-python.cmd`. The BuildTools wrappers (`build`, `validate`, `toolset`, `format-source`, `setup-mono`, `setup-env`) use them to pick an interpreter that meets the new Python floor.
- Add `npm test` to `BuildTools/fonline-tools` and `BuildTools/angelscript-debugger`: relaxed-JSON tests for FOnline Tools, and target-selection tests added to the existing adapter tests of the debugger.
- Add three AI-evaluation tasks for the VS Code, project setup and Engine update journeys, and six external-project evidence records.
- Add Engine-owned tooling for game projects, each with a documented project extension point, tests and a page under [Project Lifecycle](../how-to/project/index.md): `BuildTools/markdown_links.py` (Markdown link and anchor checks, also used by `docs_validate.py`), `BuildTools/format_content.py` and `buildtools.py format-content` (`.fomain`, prototype and optional `.fos` formatting that refuses any meaning change), `BuildTools/fo_formats.py` (Engine-faithful readers for configuration, resource packs, inherited prototypes, text packs and `MigrationRule` tags), `BuildTools/migration_guard.py`, `BuildTools/native_source_audit.py` (allocator, smart-pointer, local-variable audits) and `BuildTools/native_safety_audit.py` (entity cover and exception safety) with Engine baselines in `BuildTools/audit_baselines/`, `BuildTools/check_script_bindings.py`, `BuildTools/check_angelscript_hygiene.py` and an opt-in `--comments` mode of `check_native_source_layout.py`, `BuildTools/check_text_packs.py`, `BuildTools/move_sync_analysis.py`, `buildtools.py managed-project-path`, `BuildTools/project_version.py`, `release_preflight.py`, `artifact_checksums.py`, `engine_upgrade_report.py`, and the `BuildTools/ai_control_mcp` MCP adapter core with a project tool registration point.
- Add the engine-contract analyzers `FOENTRY001`-`FOENTRY003`, `FOVERIFY001`-`FOVERIFY003` and `FOSTATIC001` to `FOnline.Analyzers`, with an acceptance probe and a CoreScripts conformance pass.
- Add the copyable script test harness example `Examples/GameplayTestHarness/ScriptTests` for AngelScript and Managed C# with a fixed `[Testing] COMPLETE status=...` marker contract for `gameplay_test_runner.py`.
- Copy `<DEV>_BakerLib` next to every client and server executable that prebakes resources on startup from the Applications stage. `CopyTargetRuntimeToTarget` aborts configure when the same pair is requested twice, and it and `CopyRuntimeToTarget` are documented project helpers.
- Add an optional native AiControl listener for development clients (`FO_AI_CONTROL`, default off; native code tests the derived compile definition `FO_HAVE_AI_CONTROL`, which is `1` only on Windows, Linux and macOS): `AiControlListener` is owned by the client runtime, binds loopback by default, refuses a non-loopback host without a non-empty token, bounds its queues and lines, and lets a project register its command handlers with `RegisterCommandHandler`; they run once per frame before `OnLoop`, between script calls, and `Game.AiControlPullCommand` takes only commands that no handler claims. The client script API gains `Game.AiControlAvailable`, `AiControlStart`, `AiControlStop`, `AiControlIsRunning`, `AiControlPullCommand`, `AiControlSetObservation`, `AiControlPushEvent`, `AiControlCompleteCommand` and `AiControlGetStatus`. `tcp_server::listen` gains a `reuse_addr` parameter and `tcp_socket` gains `set_nonblocking`.
- Add `Game.LoadImage` and the server `ServerImage` type (`GetSize`, `GetColor`) for reading pixels of baked single-frame images.
- Add the Build Game Mechanics documentation section (`Docs/en/how-to/mechanics/`, Russian mirror under `Docs/ru`): a hub, the recipes [Custom persistent character state](../how-to/mechanics/persistent-state.md), [Validated action request](../how-to/mechanics/validated-action.md) and [Timed effect that survives a restart](../how-to/mechanics/timed-effect.md), and the cross-cutting page [Lock several entities for one action](../how-to/mechanics/cover-transactions.md). Each recipe states what the Engine owns, what survives a restart and which traps exist, and quotes only code that its sandbox runs.
- Add `Examples/MechanicsSandbox`, an AngelScript fixture with one module per recipe, harness tests, a two-phase restart scenario on a JSON database, a validated-action drill with a real headless client, and Managed C# shapes that are checked by parity tests but not compiled. Add `BuildTools/mechanics_recipes.py` (helper `helper-cli.mechanics-recipes`, `--check`), which verifies the recipe manifest, the page structure, Russian mirrors, verbatim code slices and API symbols against `Docs/generated/api.json`. `validate.yml` runs `test_mechanics_recipes.py` and `test_mechanics_sandbox.py`.
- Add three AI-evaluation tasks for the timed-effect, validated-action and cover-transaction recipes, and four external-project evidence records for the recipe derivations.
- Add markerless-function coverage to `native_safety_audit.py exception-safety`. The audit now scans every definition without a zone, an export prefix or a baseline row and names the ones that contain `throw`, `FO_VERIFY_AND_THROW`, `FO_STRONG_ASSERT`, `FO_VALIDATE_ENTITY`, `numeric_cast` or `safe_alloc`, or that call a function the baseline classifies `Strong`, `Basic` or `None`. The list is a warning; the new `audit --require-classified` option makes it an error, and the new `update --add-markerless` option adds unclassified rows for the named functions. The Engine `validate` workflow runs the audit with `--require-classified`.
- Add the `examples` job to the Engine `validate` workflow. On `ubuntu-24.04` and `windows-2025` it links each example to the checkout, runs `Examples/MinimalMultiplayer/validate.py` and `Examples/MechanicsSandbox/validate.py` (configure, build, forced bake and smoke scenarios) and uploads the smoke reports of a failed leg; `job: examples` selects it manually.
- Add seven more recipes to [Build Game Mechanics](../how-to/mechanics/index.md), each runtime-verified in `Examples/MechanicsSandbox` and backed by a Managed C# shape: [item behavior selected by data](../how-to/mechanics/data-driven-item.md), [equip into a slot with one shared rule](../how-to/mechanics/equip-slot.md), [derived stats](../how-to/mechanics/derived-stats.md), [put and take between a critter and a container](../how-to/mechanics/container-transfer.md), [a trigger that sends a critter to another map](../how-to/mechanics/map-transition.md), [NPC patrol with awareness](../how-to/mechanics/npc-patrol.md) and [an interruptible long action](../how-to/mechanics/long-action.md). The sandbox gains 24 scenarios (32 in all), including restart pairs, negative controls and forged-input drills through a real headless client, and a third critter slot enabled through `Critter.CritterSlotEnabled`. Add two AI-evaluation tasks for them.
- Add the `Mapper.SparkEditorSource` setting. It names a raw `.spark` source that the Mapper opens directly in the SPARK particle editor at startup, and a name that is not an indexed raw source fails the startup with a verification error. The documentation, the `MinimalMultiplayer` configuration and the screenshot profile already named the setting, but no setting existed, so every run of them warned `Unknown setting`.
- Fire the server event `Player.OnLogout` and add `Player.OnCritterSwitched(cr, prevCr)`. The Engine fires `OnLogout` when a player's connection drops, right after `Game.OnPlayerLogout` and before the player's critter and view map are detached, and `OnCritterSwitched` after `Game.OnPlayerCritterSwitched` when the player takes over a critter while it controlled another one. They give a script a per-player subscription next to the global `Game` events; both have an Engine producer (`ServerEngine::ProcessPlayer()`, `ServerEngine::SwitchPlayerCritter()`).
- Add the `ServerNetwork.MaxPropertyDataSize` setting (default 65536 bytes, `0` leaves only `ServerNetwork.MaxMessageSize`) for the data of one client property write. `Process_Property()` used a fixed limit of `0xFFFF` bytes; it now reads the setting, so a write of exactly 64 KiB is accepted and a larger one still takes the malformed-frame path. A negative value fails the server start, as for the other `ServerNetwork` size limits.

### Changed

- Reject `FO_` names that are not declared options in `SetOption` and `SetOptionValues` at configure time. Removed names fail at the call with the replacement named (`FO_MONO_SCRIPTING` → `FO_MANAGED_SCRIPTING`, `FO_BUILD_EDITOR` → `FO_BUILD_MAPPER`, `FO_DISABLE_UNQLITE` → `FO_DATABASE_SQLITE`, `FO_INTERNAL_CONFIG_CAPACITY` deleted); any other undeclared `FO_` name fails right after the option declarations of the Init stage. Names without the `FO_` prefix are not checked. `SetOption(FO_BINARY_OUTPUT_POSTFIX ...)` now takes effect instead of being shadowed by a predefined empty value.
- Forward every feature from `prepare-workspace.sh`, `prepare-mac-workspace.sh` and `prepare-win-workspace.ps1` to `buildtools.py prepare-host-workspace`, which now rejects a feature name the host does not support (exit code 2, with the valid names) instead of dropping it or doing nothing. `linux` and `packages` are no longer feature names; `wix` and `msi-packages` work through the wrappers. `prepare-host-workspace macos` is documented as a host check only.
- Require Python 3.12 or newer for `BuildTools/buildtools.py`: an older interpreter stops with a clear message, `host-check` verifies the version on every host, and the wrappers skip an unsuitable interpreter.
- Make FOnline Tools read `tasks.json` as the relaxed JSON VS Code accepts (comments, trailing commas, a leading byte-order mark) and report a parse failure as `FOnline Tools: Cannot parse <path>: <reason>` instead of showing an empty menu. Rebuild its hotkey list from the current files on every press. Let a `processId` in an AngelScript `fos` attach configuration filter the discovered targets: one match attaches without a picker. Both extension packages typecheck cleanly; remove the stale tracked `fonline-tools/out/`, the `compile` scripts and the never-configured debugger `lint` script and its dependencies.
- Declare schema `"version": 3` in the `CMakePresets.json` of `Examples/MinimalProject`, `MinimalMultiplayer`, `NativeExtensionSample` and `ContentShowcase`. They used schema 8, which CMake reads only from 3.28, although each declares CMake 3.22 as its minimum; every preset feature they use belongs to schema 3.
- Set `FO_MANAGED_SCRIPTING` instead of the removed `FO_MONO_SCRIPTING` in the `CMakeLists.txt` of the five example projects, drop the ignored `RecursiveInput` key from the `.fomain` of `MinimalProject` and `NativeExtensionSample`, and remove the unknown `showcase-display-packages` token from the pinned repository template workflow.
- Exclude `/Engine/` in `Examples/MinimalProject/.gitignore` and document the `Engine` junction or symlink that running the example inside the Engine repository needs, in its README, in the First Headless Project tutorial and in their Russian counterparts. The tutorial described a `Workspace/validation-project` copy that `validate.py` does not create.
- Recognize the standalone native sample (`SourceExt/NativeExtensionCore.h` and its test) in `check_native_source_layout.py` when it is checked from its own repository root, not only from the Engine root.
- Remove the unused `BuildTools/cmake/helpers/RunAndLog.cmake` and the stale `*.fodlg` line of the root `.gitattributes`.
- Require a token for non-loopback endpoints in the AiControl reference client: `AiControlClient` takes `token`, authenticates every connection, raises `AuthorizationError` for a rejected token and drops a connection after a timeout or malformed exchange. The `--allow-remote` command line option without a token now exits 1.
- Make `docs_validate.py`, `docs_ai_eval.py` and `docs_ai_model_eval.py` use the shared link checker. Heading slugs keep one hyphen per space (`A / B` becomes `a--b`), matching GitHub Pages.
- Read configuration with the native `ConfigFile` grammar in one place (`fo_formats`): `foconfig.py` is a thin layer over it, so packaging honours quoted `#`, `+=`, line continuations and header suffixes, and a form feed or vertical tab at the edge of a line no longer opens a section or continues a line. Packaging passes the whole config text to the reader.
- Resolve relative paths in a config baked into a packaged application, such as `$TARGET_FILE{Workspace/Server.key}`, against the directory of the application executable on Windows, Linux and macOS instead of the working directory, so a Windows service started in `System32` or a Linux daemon started in `/` reads the same file. `GetEmbeddedConfigDir()` in `Source/Common/Settings.cpp` owns the rule for `SetupInternalConfig()`, `SetupResourceConfig()` and the packaged `Common.ResourcesPath` lookup. Absolute paths, authored configs, command-line values and the local-config cache keep their previous resolution.
- Add `DataBase::GetDbRequestsTotal()`, a monotonic request count, and assert batch-read request counts with it: the per-minute window drops requests older than a minute, so on a slow host the count could fall between two reads. The nested cross-entity sync test waits at its rendezvous instead of spinning and treats only a long stall as a deadlock, so host load no longer fails it.
- Make `native_safety_audit.py exception-safety` reject a baseline row that has a level but still carries the status `unclassified`: it is a warning by default and an error with `--require-classified`. Forty Engine rows were in that state; each level was confirmed against its body, five were corrected (`AnimationViewerApp` and `ParticleViewerApp` are `NoThrow`, both `DrawDebugToggles` and `ModelInformation::GetAvailableAnimations` are `NoThrow`, and the two `InputBufferView` helpers keep `NoThrow` with a reason that names the checked cast), and all forty are `annotated`.
- Resolve enumerator defaults of `Settings.inc` to integers in the configuration generators of `MinimalMultiplayer`, `ContentShowcase` and `PackagingMatrix` with `parse_enum_constants()` and `resolve_enum_constant()` from `BuildTools/example_config_settings.py`, taken from the fork-audit branch; an enumerator that cannot be resolved fails the generator. The explicit `Animation.PreviewStateAnim` and `Animation.PreviewActionAnim` overrides are removed, and the generated configurations do not change. The branch's fixed development channel keys and its project-side copies of the Baker library are not taken: the examples keep their provisioned `Workspace/` key pairs, and the Applications stage copies the Baker library.
- Remove `string_view_nt`, the string view that carried a null terminator. The Engine declares a constant as `constexpr string` where its uses need a `std::string`-style value or a terminator (the reserved document keys, the web canvas selector, the managed host names) and keeps every other constant a `string_view`; adjacent constants keep one type. Helpers that took a terminated view take `const string&` or `const char*`.
### Removed

- Remove the six server events that the Engine declared but never fired: `Critter.OnTalk`, `Critter.OnBarter`, `Map.OnCheckLook`, `Map.OnCheckTrapLook`, `Player.OnGetAccess` and `Player.OnAllowCommand`. They were hooks of an earlier dialog, barter and perception implementation that the Engine no longer has; a script subscription compiled and was never called. `Player.OnLogout` stays and is fired now (see Added). A project that wants such a hook declares its own `///@ Event` and fires it from the code that owns the action. Every event the Engine declares now has an Engine producer.
- Run every CMake configure, build and script step in `BuildTools/tests` with one shared timeout, `CMAKE_TIMEOUT_SECONDS` in `BuildTools/tests/_timeouts.py`: 600 seconds unless the `FO_TEST_CMAKE_TIMEOUT` environment variable sets another positive number of seconds. The former per-file limits of 30 to 240 seconds failed spuriously on a loaded host; an invalid override stops test collection instead of falling back.
- Create the channel key pair of `Examples/MechanicsSandbox/run_mechanics_smoke.py` with `secure_channel_key.ensure_key_pair` instead of a local copy of the same logic.
### Fixed

- Keep semicolons in `AbortMessage` and `StatusMessage` texts; six messages, including the retired-database option error, lost them. Configuring a repository without a first commit no longer prints a `git rev-parse` error before the fallback build hash.
- Resolve `$ENV{...}` and `$FILE{...}` in a `+`-prefixed `--Common.ResourcesPath`, `--Common.CachePath` and similar directory arguments without the leading `+`, which was appended to the path literally.
- Resolve the root before the path-escape check in `docs_ai_model_review.py`, so a root given in short (8.3) or non-canonical form no longer rejects valid in-root run paths, and cover the escape protection with a test.
- Correct the guides that described Engine-owned tools as project-owned, the `format_files` BOM statement (it removes the BOM), handler nullability matching (AngelScript ignores `?` when it matches handlers, so parity is checked by `check_script_bindings.py`), the `required_markers` ordering claim (presence only), the non-existent `Game.YieldAsync` (the API is `ScriptTask.Delay`) and the retired `FOSYNC006`/`FOSYNC007` ranges; drop the removed AngelScript CoreScripts pack inputs from the MinimalMultiplayer and ContentShowcase examples.
- Correct the description of widening synchronization cover. `Game.SyncWiden` keeps the held locks in place only for an entity already covered through its own parent chain; any other entity makes `SyncEntities` release the held locks and acquire the enlarged set, so earlier reads must be validated again. The Managed C# guide said the held entities were never released, the `Game.SyncWiden` API description said "in place", and the comment of `Sync.Widen` cited a document that does not exist.
- Provision a throwaway secure-channel key pair for `MinimalMultiplayer`, `ContentShowcase` and `PackagingMatrix`. Their generated configurations left `ServerNetwork.ChannelSecretKey` empty, which every server rejects at startup. Each example now reads the secret from its ignored `Workspace/` through `$TARGET_FILE{...}` and bakes the public pin through `$FILE{...}`; a CMake target in front of `BakeResources` and the smoke runners create the pair, and the package verifiers deploy the secret beside the packaged server only for the run. `BuildTools/secure_channel_key.py` gains `ensure-pair <secret> <public>`, which keeps an existing secret.
- Write `Animation.PreviewStateAnim` and `Animation.PreviewActionAnim` as integers in the generated configurations of `MinimalMultiplayer`, `ContentShowcase` and `PackagingMatrix`. Enum settings are read as integers, so the enumerator spelling made the configuration fail to apply.
- Keep the database record of an NPC that is persistent only through its map or location when `Game.UnloadCritter` unloads it. Removal from the map demoted such a critter and deleted its record, so a later `Game.LoadCritter` failed with "Critters document not found". `ServerEngine::UnloadCritter` now makes that persistence explicit first, as the server runtime guide already promised.
- Store the player's name as `_Name` in the record that `Game.LoginPlayerToNewRecord` creates. A new player whose persistent properties all kept their defaults produced an empty document, which the database rejects with "Cannot insert empty document"; `Game.LoginPlayerToExistentRecord` already restored the name from `_Name`.
- Store the item animation phase in `ItemHexView::SetAnimPhase` only after the sprite accepted it. A non-finite phase made `SpriteSheet::SetPhase` throw after `_animPhase` had been written, and every later `RefreshAnim` re-applied the rejected value. The exception-safety baseline was re-derived for the 38 functions that the movement and playback update changed.
- Drop a destroyed entity in the one-entity `Game.Sync(entity)` overload as the two-entity, three-entity and array overloads already did. It lacked `AllowDestroyedEntityArgs`, so an entity destroyed between the caller's liveness check and the call failed at the script boundary instead of leaving no cover, and the managed `Sync.Lock(Entity)` could throw in that window instead of returning `false` from its check after acquisition.
- Store a player's new name in its database record when `Player.SetName` (native `Player::SetName`) renames a player that has one. Only `Game.LoginPlayerToNewRecord` wrote `_Name`, so `Game.LoginPlayerToExistentRecord` restored the name the player had when the record was created. `LoginPlayerToExistentRecord` now restores `_Name` before it registers the player, so reading the name back writes nothing; temporary-session players have no record and are unchanged.
- Restart snapshot time events before the init events of a snapshot start: timers of the global engine entity before `Game.OnInit`, entity-owned timers after the world entities load and before `OnLocationInit`, `OnMapInit`, `OnCritterInit` and `OnItemInit` with `firstTime == false` (`EntityManager::LoadEntities()` no longer runs the init events; `InitLoadedEntities()` does). An init handler that re-armed a timer behind a `CountTimeEvent(...) == 0` check found no timer and added a second one next to the restored one.
- Refuse a forged remote call on a server by disconnecting only the sender instead of ending a headless server. An unknown call name, a negative or oversized payload length, a payload over its limit or one that fails `ValidateInboundRemoteCallData()` raised an exception that the player job passed to the exception reporter, which ends a headless application; they now raise `ClientDataValidationException`, which derives from `NetBufferException` and takes the malformed-frame path (one warning, `ProtocolError` hard disconnect of that connection). A property write that fails `ValidateInboundPropertyData()` takes the same path. A fault inside a server-side remote-call handler, such as a script exception the payload provoked, is logged as an error with the call name and caller and no longer reported (`ServerEngine::ReportRemoteCallHandlerFault()` overrides the virtual `BaseEngine::ReportRemoteCallHandlerFault()`, whose default still reports the exception, as a client does).
- Refuse the other values a peer can forge in a well-framed server message by disconnecting only the sender instead of ending a headless server. A message type the session may not send (`ProcessPlayer()` and `ProcessNotLoggedInPlayer()`), a `Process_Property()` request for an unknown property index or entity kind, a disabled, virtual or client-unwritable property or data over 64 KiB, a sender clock stamp outside the native clock range in `Ping`, `Move`, `MoveLease` or `StopMove` (`LinkDelayEstimator` verified it), a movement lease that is not finite, is beyond the range of a plan or is zero in a renewal, control steps that are unordered or do not end with the plan, a plan that walks off the map (`MovingContext` verified both), and a direction angle outside 0 through 359 raised `GenericException` or a verification failure that the player job passed to the exception reporter. They are now `UnknownMessageException` or `ClientDataValidationException` (new `ValidateInboundSenderStamp()`, `ValidateInboundMoveLease()`, `ValidateInboundMovePlan()` and `ValidateInboundDir()` in `Source/Server/ClientDataValidation.h`) and take the malformed-frame path. `Process_Move()` also drops a plan whose bridge from the critter's server hex makes it longer than the 16-bit control steps address, instead of failing a numeric cast.
- Keep an item with its holder when `Game.MoveItem` refuses the move: the refusal now happens before the item leaves. `ItemManager::MoveItem` detached the item and only then checked the destination, so `Game.MoveItem(bag, bag)` or a move into the container's own contents threw "Container cannot be placed inside itself" and left the item with no owner, and a move to a map with a static item or a hex outside the map did the same. The container-cycle check is now `Item::ValidateCanContain()` and the map placement checks are `Map::ValidateCanAddItem()`; the item and container overloads call them before `RemoveItemHolder()`, and `Item::AddItemToContainer()` and `Map::AddItem()` keep calling them.
- Classify the 100 Engine functions without a zone that the new scan reported as throw-capable, among them `GlobalMapGroup::BroadcastAttachments` (`Basic`), `Player::HasPlayerMovementControl` (`NoThrow`) and `CritterHexView::UpdateAnimFrame` (`Strong`). Before, a markerless function was audited only after a baseline row named it, so these functions had no level. Every new row is `annotated` with its reason; four carry a review note on a theoretical throw point.
- Write the PowerShell junction command of the example READMEs and tutorials as `New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)`: PowerShell 7 rejects a relative junction target, which Windows PowerShell 5.1 accepts.
- Drop the removed item count argument from the `AddItem` calls of `Examples/MinimalMultiplayer/Scripts/Tutorial.fos`, which no longer matched the script API and failed the bake, and bake the example configurations into the shared `Metadata` pack in the generators of `MinimalMultiplayer`, `ContentShowcase` and `PackagingMatrix`, as the packaging step expects (`Baking/Metadata/<config>.fomain-client|server`). `MinimalMultiplayer` now configures, bakes, passes its smoke and its packaged smoke on a Windows host; the other two were configured but not baked.
- Bind a checked non-null actor in `ServerEngine::MakePlayerMovementAuthority` instead of dereferencing the nullable handle in a ternary, which the smart-pointer audit rejects.
- Make the `test_silent_peer_times_out_and_the_next_call_reconnects` test of the AiControl MCP adapter deterministic. The peer held the first request for a fixed second against a 0.3 second deadline, and the reconnecting call used the same short deadline, so a loaded host failed it. The peer now holds the request until the test releases it, the reconnecting call has a generous deadline, and the test also checks the timeout type and that the second call opened a new connection.
- Integrate the fork-audit branch `fix/forks-audit-20261108` (21 commits, `c5101d149a..ef89118d2e`; its notes stay in [their own section](#fork-audit-branch-20261117-dev-fixforks-audit-20261108-2026-11-08)). Master gains its SDL_GPU texture-upload fix (bounded chunked submission and a 32 MB staging ring with at most four rings in flight, whose idle wait is checked), mouse coordinates scaled by the window pixel density, completion of interrupted database recovery log cleanup, lazy resolution of always-rebaked `ConfigBaker` outputs through `BakerDataSource`, tracking of the exact spelling of written Baker outputs for the stale-cased sweep, a warning-free `Critter.IsModel` without 3D support and the removal of an unused lambda from `ScriptSystem::FindFunc`. `SDLGpu_Texture::UpdateTextureRegion()` also releases a dedicated large-upload transfer buffer on every exit path; the branch leaked it when mapping the buffer or opening the copy pass failed. `Net_OnCritterMoveItem()` keeps master's `CritterView::ApplyAuthoritativeItemSlotMove()` but now calls it before the view refresh and `OnCritterAction`, replaces the public inventory of a non-chosen critter even from an empty snapshot, and no longer resets the detached action-context item to the previous slot after the callback. The occupied-hex movement rejection, the occluder fade, the visual-only item movement and the fly-frame delta clamp were removed on the branch itself and do not reach master.
- Read `file(line,column):` locations in `native_source_audit.py smart-pointer-ast`. `clang-query` prints them for a compilation database built with the MSVC driver, and the audit accepted only `file:line:column:`, so the audit dropped every match of such a run and reported nothing. The parser is now a testable function (`raw_pointer_ast.parse_query_locations`) that accepts both forms and reports a location once even when several bindings of one match name it; recorded clang-query output covers both forms, a mixed run, a path with spaces and parentheses, out-of-scope paths and malformed locations.
- Leave a constructor with an initializer list for manual review in `native_safety_audit.py exception-safety update --migrate-signatures`. The list is part of the signature and not of the body hash, so changing `member {Make(value)}` to `member {Make(value, false)}` kept the body hash and carried the old classification to the new signature as if only a parameter type had changed. A signature with a colon outside every bracket group now prints `note: cannot migrate signature for ...` and keeps its row; the scope operator and a colon inside parentheses or brackets (a conditional in a default argument) still migrate. Tests use a constructor fixture parsed by the audit.
### Documentation

- Correct the AngelScript setting names in the script style and lifecycle guides to `AngelScript.MutableGlobalsAllowedNamespaces`, `AngelScript.AttributedFunctionDirectCallAllowedNamespaces` and `AngelScript.ExtraDirectCallBlockingAttributes`; the guides, a documentation test and the AI evaluation set still used the removed `Script.*` spellings.
- State that `Settings.CompatibilityVersion` is a digest of the parsed codegen declarations rather than a value that changes with every build; describe the `RunUnitTests` log (`<build-dir>/Testing/<target>-<config>.log`, run through `RunTestExecutable.cmake`); state which migration rule kinds are consulted (`Property`, `Proto`, `Enum`; `Version` is a marker); state that `.foinfo` needs `Baking.ProtoFileExtensions`; make the unknown-setting statements agree; add `Baking.IgnoreInputDirs` to the baking guide; state that `format-source` formats `.cpp`, `.h` and `.cs` only; replace the retired `./linux.sh` examples in the BuildTools README with `build.sh`.
- Correct the `Item.ContainerStack` description: it selects items inside a container and merges nothing. State in the `Critter.TransferToMap` descriptions and the lifecycle guide that a transfer to another map also needs the destination map's location covered, and that a static-item trigger callback, which runs inside the walking step without that cover, defers the transfer to an `[[Async]]` critter time event. Add a known-pitfalls section to the AngelScript style guide: return after `catch`, not from inside it, and no nullable handle in an array initializer list.
- Add 13 mechanics terms to `Docs/translation-glossary.json` with the wording the Russian mechanics pages use: recipe, sandbox, validated action request, timed effect, persistent, restart, deadline, time event, cover, widening, revalidation, restore hook and negative control.
- Document `FO_TEST_CMAKE_TIMEOUT` in the testing guide and `BuildTools/README.md`, the `examples` job in the testing guide, and the markerless-function scan in [Native Safety Audits](../how-to/project/native-safety-audits.md). The mechanics hub and the sandbox README no longer state that Engine CI skips the example runtime routes.
- Bring the fork-audit branch's descriptions into the client runtime guide (slot order and snapshots of `Net_OnCritterMoveItem()`), the persistence and backup-and-recovery guides (recovery log cleanup order) and the baking guide (outputs with `ALWAYS_STALE_INPUT_WRITE_TIME`).
- Update the timed-effect and NPC patrol recipes and the sandbox README for the new snapshot restore order: captured entity timers exist before the entity's init events, so the `CountTimeEvent` guard sees them.
### Migration

- Baseline `60a5196608` (`2026.1.132-dev`) → `2026.1.133-dev`. No stored property, network protocol, `MigrationRule Version`, Managed ABI or resource schema changes, and no saved-data conversion is required. The new script methods (`Game.AiControl*` on the client, `Game.LoadImage` and `ServerImage` on the server) change the generated metadata and therefore the derived `CompatibilityVersion`: reconfigure, rebuild every native role and client runtime library, and rebake metadata and scripts together; mixed bakes are rejected as before. The central `MigrationRule Version` marker `0.0.90` and the Managed ABI identity stay the same.
- Search the project root file and included files with `rg -n "SetOption(Values)?\(" CMakeLists.txt cmake/` and compare every `FO_` name with the CMake option reference. Replace or delete removed names as listed in the Changed section, and rename project-owned variables that start with `FO_` to a project prefix. A project that set `FO_BUILD_EDITOR` now fails at configure until the line is removed or replaced. `SetOption(FO_BINARY_OUTPUT_POSTFIX ...)` in a project now changes the binary output directory name; remove the call if that is not intended.
- Search CI files and scripts with `rg -n "prepare-(host-)?workspace|prepare-(win|mac)-workspace" .` and remove the `linux` and `packages` tokens and every feature the host does not list; repository templates must drop `showcase-display-packages`. Install Python 3.12 or newer on every machine that runs BuildTools.
- A project that copied the example `CMakePresets.json` may keep schema 8 when its own minimum CMake is 3.28 or newer, or lower it to the lowest schema its presets need. Search `.fomain` files with `rg -n "RecursiveInput|Script\.(MutableGlobalsAllowedNamespaces|AttributedFunctionDirectCallAllowedNamespaces|ExtraDirectCallBlockingAttributes)"`: delete `RecursiveInput` (it never had an effect) and spell the settings with the `AngelScript.` prefix.
- Check `rg '"processId"' .vscode/launch.json`: a `processId` in an AngelScript attach configuration must now be the advertised `<pid>:<port>` or be removed to keep the target picker. Code that referred to `RunAndLog.cmake` or to `<DevName>_UnitTests.log` in the build directory should read `<build-dir>/Testing/<DevName>_UnitTests-<config>.log`.
- A project that kept its own copy of any tool above should delete the copy and its tests and call the Engine tool from a thin wrapper; the matching page under `Docs/en/how-to/project/` lists the search command, the option mapping and the baseline conversion. Search with `rg -n "CopyTargetRuntimeToTarget\([^)]*_BakerLib" CMakeLists.txt cmake/` first: a project that still copies the baker library itself now fails configure with a message naming the line. Projects that load `FOnline.Analyzers` get the new rules at Warning severity, which fails builds under `TreatWarningsAsErrors`; rename old project-prefixed severity keys as listed on the analyzers page. Callers that passed `--allow-remote` to the AiControl client or adapter without a token must set one.
- A project with its own AiControl listener deletes it (`Client_Game_AiControl*`, its asio include path and gate define), sets `FO_AI_CONTROL` from a project development option and registers its command set with `RegisterCommandHandler` from `ClientInitHook`; codegen fails on the duplicate script methods until the old ones are deleted. `AiControlStart` has no `enabled` argument, throws instead of returning false and rejects non-positive bounds; `AiControlPullCommand` has a new `paramsJson` output; observations and events must be JSON objects; command fields are type-checked. A project with its own `Server_Game_LoadImage`/`GetImageColor` deletes them and uses `img = Game.LoadImage(name); img.GetColor(pos)`. Search with `rg -n "AiControlStart|AiControlPullCommand|LoadImage|GetImageColor" Scripts SourceExt`. Projects that copied the example `.fomain` files drop the removed pack inputs with `git grep -n "AngelScript/CoreScripts\|Core.fos"`.
- Search `Scripts/` and `SourceExt/` with `rg -n "\b(OnTalk|OnBarter|OnCheckLook|OnCheckTrapLook|OnAllowCommand|OnGetAccess)\b"` and delete every subscription, unsubscription and handler found: the events never ran, so no behavior changes. A project that wants such a hook declares its own `///@ Event` and fires it itself; `Game.OnPlayerLogout` and `Player.OnLogout` are unchanged. Regenerate project metadata and managed bindings after the removal.
- The mechanics section, `Examples/MechanicsSandbox` and `BuildTools/mechanics_recipes.py` change no stored property, protocol, `MigrationRule Version`, Managed ABI or resource schema, and need no conversion. The `Game.SyncWiden` description changed and the Russian description catalog was updated with it. Example projects that copy a generated example configuration must write `Animation.PreviewStateAnim` and `Animation.PreviewActionAnim` as integers. `Game.UnloadCritter` now keeps the record of an NPC that was persistent only through its map and marks the critter `ExplicitlyPersistent`; a project that unloaded such NPCs in order to delete them must call `Game.DestroyCritter` instead. New player records carry a `_Name` key; existing records need no conversion.
- `Game.Sync(entity)` with a destroyed entity no longer throws; it leaves no cover. Code that relied on the exception tests `IsDestroyed` under the new cover, as for the other overloads; find the calls with `rg -n "Game\.Sync\(" Scripts` and, in Managed C#, `rg -n "Sync\.Lock\(" Scripts`.
- A player renamed before this change keeps the stored `_Name` of its record until the next `Player.SetName`; no conversion is required. A project that wrote `_Name` itself (`rg -n "_Name" Scripts SourceExt`) can drop that code.
- A packaged server whose `$TARGET_FILE{...}` file sits relative to a working directory other than the package root moves the file under the directory of the server executable or uses an absolute path; find the directives with `rg -n "TARGET_FILE\{" --glob "*.fomain"`. The example verifiers already place their secret at `<server package root>/Workspace/...`.
- Init handlers of a snapshot restore now see the restored timers: a re-arm behind a `CountTimeEvent` check keeps one timer, and a handler that stops or replaces timers affects the restored ones too. A native extension that called `EntityManager::LoadEntities()` itself calls `InitLoadedEntities()` after it. Review re-arm code with `rg -n "CountTimeEvent|StopTimeEvent" Scripts`.
- A server project that relied on a script exception in a remote-call handler ending a headless server finds the error in the log instead; watch for it with `rg "Remote call .* handler failed" Logs`. A native extension that catches `ClientDataValidationException` is unaffected; one that catches `NetBufferException` around validation now also receives it.
- A native extension or test that sends a movement message with a lease, control steps, direction or sender stamp outside these ranges, or a property write the client may not make, now gets a disconnect instead of a reported exception; the Engine client never sends them. Find such senders with `rg -n "SendCritterMove|SendCritterDir|SendStopCritterMove|SendProperty" SourceExt Tests`.
- A script that caught the exception of a refused `Game.MoveItem` and then repaired the orphaned item (`rg -n "MoveItem" Scripts`) no longer needs to: the item stays with its previous holder. Nothing else changes for a move that succeeds.
- A project that runs `exception-safety` over its native scopes may now see warnings for markerless throw-capable functions that have no row in its baseline. Find them with `python3 Engine/BuildTools/native_safety_audit.py exception-safety --scope SourceExt --config <config> --baseline <baseline> | rg "markerless function without a baseline row"`, add rows with `update --add-markerless`, derive each level, and then add `--require-classified` to the CI step. A test host that is too slow for CMake fixtures raises `FO_TEST_CMAKE_TIMEOUT` instead of editing test files. No stored property, protocol, `MigrationRule Version`, Managed ABI or resource schema changes.
- Set `Mapper.SparkEditorSource` only to a raw `.spark` source that the Mapper indexes; any other value fails the Mapper startup.
- Check a project baseline with `python3 Engine/BuildTools/native_safety_audit.py exception-safety --require-classified --scope SourceExt --config <config> --baseline <baseline>`: rows that have a level and the status `unclassified` now fail, so set their status after confirming each level against its body.
- The fork-audit integration changes no stored document, property, resource schema, network message, Managed ABI or `MigrationRule Version` marker, which stays `0.0.90` (the branch kept `0.0.88`); rebuild every native role and the Baker. Apply the [fork-audit migration notes](#fork-audit-branch-20261117-dev-fixforks-audit-20261108-2026-11-08) with this update. A project pinned to that branch (`VERSION` `2026.1.117-dev` from `fix/forks-audit-20261108`, such as `ef89118d2e`) already has them and instead applies the master entries from `2026.1.117-dev` through this one. Recovery journals left by the older committed-first cleanup order may still need the isolated recovery procedure; roll back to a runtime without retired-generation handling only with both journals empty. A client script that keeps the `OnCritterAction` context item past the callback now reads the destination slot rather than the previous one, and a non-chosen critter whose last public item moved away no longer shows stale equipment; review the handlers that `rg -n "OnCritterAction" Scripts` finds.
- A project that runs `exception-safety update --migrate-signatures` now sees constructors with an initializer list reported as `note: cannot migrate signature for ...` where the old run moved their rows. Find the rows with `python3 Engine/BuildTools/native_safety_audit.py exception-safety --scope SourceExt --config <config> --baseline <baseline>`, review each constructor and re-derive the row by hand; no baseline format changes. A project that builds its analysis database with the MSVC driver needs no change beyond new findings: the audit now reports declarations it missed before, so run `python3 Engine/BuildTools/native_source_audit.py smart-pointer-ast --scope SourceExt --compilation-database <dir> --all` once and review the new findings.
- Replace `string_view_nt` in native extensions: a constant becomes `string_view`, and a parameter or return value that reaches a C API becomes `const char*`. Find the uses with `rg -n "string_view_nt" SourceExt`.

## 2026.1.132-dev - 2026-11-24

### Fixed

- Export the `Critter` setting group to clients as well as servers. The client mirrors authoritative item slot moves through `Critter.CritterSlotMultiItem`, but baked client profiles omitted the group. A packaged client therefore started with an empty list, treated the inventory as a single-item slot and, after any move into the inventory, moved every other inventory item into the source slot. Mapper slot checks read the same settings.

### Migration

- Rebake configuration so `*.fomain-client` and `*.fomain-embedded-client` profiles carry `Critter.CritterSlotEnabled`, `Critter.CritterSlotSendData` and `Critter.CritterSlotMultiItem`. Configuration keys and server values are unchanged. Generated API identifiers move from `setting.server.Critter.*` to `setting.common.Critter.*`, and client and Mapper scripts can now read these read-only settings. ABI, resource formats and the compatibility marker are unchanged.

## 2026.1.131-dev - 2026-11-23

### Changed

- Add an explicit `--repair-baseline` mode to the Engine version writer for removing only empty `Current` headings from a malformed fetched baseline while preserving full candidate and historical-note validation.

### Added

- Opt-in Linux `Portable` AppDirs and real `AppImage` artifacts at packaging time, with a private loader/GLIBC, ELF closure validation, pinned tools, external writable storage and daemon lifetime supervision. Application builds and native updater byte identities remain unchanged.

### Migration

- The version-writer repair requires no project migration or compatibility change. Ordinary updates keep the strict baseline validation and do not use `--repair-baseline`.
- Existing package formats keep their build workflow. Select `Portable` with an artifact token or `AppImage` in a matching Linux packaging environment. Give read-only images an external writable directory; qualify GUI, crypto, persistence and process lifecycle on deployment targets. Replace the full image when native modules outgrow its private runtime; see [packaging](../how-to/release/packaging.md#portable-linux-runtime).

## 2026.1.130-dev - 2026-11-23

### Fixed

- Prewarm particles across the model hierarchy after posing it. Emitters attached inside a child model, such as a stove backpack, now warm when the root model enters a map or opens a preview.
- Pass explicit non-null conditions to three checks in the vendored BSON validator so it builds with MSVC 19.52.
- Declare prototype hashes as `hstring` in two native critter transfer tests so the explicit local type check accepts the fixtures.
- Keep the server connection alive until the current network job finishes reading and finalizing its input. When a session changes, the old job finishes the frame it already read and leaves subsequent frames to the current session.

### Migration

- Projects require no migration. Existing model and particle resources keep their attachment paths and formats. The BSON checks still require non-null pointers. The runtime API, compatibility marker and resource format are unchanged.
- Native code that constructs a `Player` directly passes the connection from `safe_alloc::make_shared<ServerConnection>`. Script APIs and wire formats are unchanged.

## 2026.1.129-dev - 2026-11-22

### Fixed

- Pose a model before warming its particles. `ModelInstance::PrewarmParticles` now establishes the frame layout and attachment-bone pose itself, because world-space particles keep the position they are born at. Previously a critter that entered a map was warmed right after `PlayAnim`, before any pose, so effects such as stove smoke were first drawn at an empty place and moved to the bone only after the warmed particles expired. `ModelSprite::Prewarm` no longer poses the model separately.

### Migration

- No project migration, ABI, compatibility marker, or resource format changes are required. Code that called `PrewarmParticles` directly no longer needs a preceding `PrepareFrameLayout` and `PoseSpriteFrame`; the extra calls are harmless.

## 2026.1.128-dev - 2026-11-19

### Fixed

- Let server property lock acquisition propagate cancellation instead of terminating the process. If shutdown aborts a frame job waiting for that lock, the frame job ends without scheduling another frame.
- Abort waiters parked on the Game lock when the shutdown drain exceeds `Server.ShutdownGraceMs`, as for entity locks. Previously the Game lock was aborted only when an engine-held custom entity shared it.
- Keep a critter in its source map or group when destination preparation fails after exit callbacks. A transfer between maps validates the destination map before searching it for a safe hex and reserves a new global trip ID before unlinking the critter.
- Keep a global-map critter's group and trip ID in `Critter.TransferToGlobalGroup()` when exit callbacks destroy the leader, move it onto a map or merge the groups. Previously the critter left its group for a new solo group with a new trip ID. Global-map regrouping no longer reserves trip IDs, and `MapManager::RegroupOnGlobalMap` rejects a critter whose map transfers are locked, as `MapManager::Transfer` does.
- Keep the graphical server log buffer alive while clearing callbacks on fatal exit, and preserve the original fatal error if a pending log summary fails to flush.

### Migration

- Rebuild native extensions that use `Entity::LockForPropertyAccess` or `LockForPropertyAccessShared`. Both acquisitions may throw; code that acquires the lock must allow cancellation to unwind and must release only a successfully acquired lock. Releases remain `noexcept`.
- A script whose `OnGlobalMapCritterOut` handler removes the leader during `Critter.TransferToGlobalGroup()` now finds the critter still in its original group. Check the critter's group after the call if the script must react to the failed join. No resource, persistence, or network migration is needed.

## 2026.1.127-dev - 2026-11-17

### Changed

- Client script calls no longer destroy entities. `ClientEngine::DeferTeardown` queues the removals that client script APIs request, and `ClientEngine::ProcessDeferredTeardown` runs them at the start of the next client or mapper frame and during shutdown.
- `Critter.MoveItemLocally` with `CritterItemSlot.Outside` no longer destroys the dropped inventory item inside the script call. The item leaves the critter inventory at once with `Ownership = Nowhere` and `CritterId = 0`, and the deferred teardown destroys it, so a script that still holds the item sees it detached instead of destroyed until then.
- `Game.Disconnect` on the client requests the disconnect: the transport closes, the session entities are destroyed and `OnDisconnected` fires at the start of the next frame. `Game.IsConnected()` stays true until then, and a `Game.Connect` in the same call still reconnects after the teardown.
- `Map.UnloadRuntimeStaticItems` on the client releases the ids at once; the item views stay on the map until the next frame boundary and are destroyed there.
- Client inventory slot reconciliation rechecks only inventory membership after slot callbacks, without destroyed, ownership or critter-id checks.
- Document the contract in [script lifecycle](../how-to/scripting/lifecycle-and-concurrency.md#client-destruction-happens-between-script-calls) and in the Engine agent instructions.

### Migration

- No ABI, compatibility marker, or resource format changes are required. Client scripts that relied on an immediate effect must wait for the next frame. A dropped item is still absent from the critter inventory and from `Game.GetItem` immediately after `MoveItemLocally`; code that tested `IsDestroyed` on it in the same frame must test `Ownership == Nowhere` instead. After `Game.Disconnect`, poll `Game.IsConnected()` or react to `OnDisconnected` instead of expecting the session to be gone within the same call. After `Map.UnloadRuntimeStaticItems`, the views remain reachable through `Map.GetItem` until the next frame, and their ids cannot be loaded again before then. Find affected code by searching client scripts for `MoveItemLocally` with `CritterItemSlot.Outside`, `Game.Disconnect` and `UnloadRuntimeStaticItems` and reviewing the statements that follow each call. Mapper editing calls are unchanged.

## 2026.1.126-dev - 2026-11-17

### Fixed

- Update the CMake documentation model and interface checks for `FO_MAX_CALL_ARGS`, including its default, category and baking effect.
- Remove redundant critter retention and destruction checking during client inventory slot reconciliation; client callbacks cannot destroy the critter.
- Narrow the optional movement actor before reading its attachment revision, preserving the existing absent-actor value.

### Migration

- No project migration, ABI, compatibility marker, or resource format changes are required.

## 2026.1.125-dev - 2026-11-16

### Fixed

- Remove redundant critter lifetime checks and retention from the client inventory-move handler; client action callbacks do not destroy the critter.
- Restore the `integration` fragment on the Russian particle guide so existing links to its integration section resolve on the rendered site.
- Supply the default call-argument limit in the standalone CMake options fixture, and align translation inventory assertions with the newly documented CMake option.

### Migration

- No project migration, ABI, compatibility marker, or resource format changes are required.

## 2026.1.124-dev - 2026-11-16

### Added

- Add the `FO_MAX_CALL_ARGS` CMake option (default `16`, range 16 to 64): the most arguments one script call may carry, counting the entity or client receiver. It is passed to codegen as an engine define and `MAX_CALL_ARGS` takes its value, so a project whose exports need more arguments raises it next to the other `FO_*` options. See [native extensions](../how-to/native-extensions.md).
- Add `ImGuiExt::BeginOpaqueTextures` / `EndOpaqueTextures`: ImGui images drawn between the two markers are drawn without blending (`RenderEffect::DisableBlending`), because a presented render target carries blending residue in its alpha channel, not coverage.

### Fixed

- Draw the embedded client frame in the server host window without blending. The frame was drawn with the default ImGui effect over a black rectangle, so every translucent layer of the client lowered its alpha and the window showed a darker picture than the client; the window now shows the same colours as the client frame. Other ImGui output keeps normal blending.
- Make a script call that carries more arguments than the bridge holds an error instead of a memory overrun. A native script export that declares more than `FO_MAX_CALL_ARGS` parameters (receiver included) now fails to compile (`static_assert` in `NativeCall`), and the managed boxed-call path throws `Managed method argument count exceeds bridge limit` instead of writing past the call frame. Before this, an export with 17 parameters received an arbitrary value in its last argument.
- Close the scissor and blending state with scope guards. `Application::EndFrame` (ImGui draw commands), `SpriteManager::FlushBatch`, `DrawSpriteWireframe` and `DrawPoints` end `DisableScissor` on every exit path, so a failing draw no longer leaves the scissor test enabled. `SpriteManager::DrawTexture` restores the effect's previous `DisableBlending` after the draw instead of leaving it set for later uses of the same effect.

### Migration

- Baseline `2026.1.123-dev` to `2026.1.124-dev`. No API, property, serialization, network or resource format changes, and no rebake is needed. No published contract is removed or replaced.
- Reconfigure CMake and rebuild native code: codegen now defines `FO_MAX_CALL_ARGS` (default `16`, the previous fixed limit), so the value of existing projects does not change.
- A project native script export with more than 16 parameters, counting the `ptr<ServerEngine>` / `ptr<ClientEngine>` or entity receiver, now fails to compile. Pass related values as one `fpos32`, `isize32` or struct parameter, or raise `FO_MAX_CALL_ARGS` in the project CMake file (16 to 64). Search the project's `///@ ExportMethod` declarations for the longest parameter list.
- A project that relied on `SpriteManager::DrawTexture` leaving `DisableBlending` set on the flush effect must set the flag before its own draw.

## 2026.1.123-dev - 2026-11-15

### Fixed

- Stop applying vertex light to map sprites drawn below the light pass. `ItemHexView::SetupSprite` pointed every item without `NoLightInfluence` at the light of its hex, so a flat static item (`DrawFlatten` with `Static`, drawn as `FlatItemPreLight`) was lit twice: by the light render target composited over it, like the ground, and again by the per-hex light mixed into its colour, like an upright object. Near a light source such a puddle or snowdrift glowed brighter than the ground around it. Sprites whose draw order is below `DrawOrderType::PreLight` now take only the light target, so they are lit exactly like tiles. Sprites drawn after the light pass (upright items, dynamic flat items, critters, flat bodies) keep their vertex light.

### Migration

- Baseline `2026.1.122-dev` to `2026.1.123-dev`. No project migration is required: no API, property, serialization, network or resource contract changes, and no rebake is needed for this change alone. Flat static items without `NoLightInfluence` now look darker and blend with the ground near light sources; a project that added `NoLightInfluence` to such prototypes only to hide the glow may remove it. Rebuild the client runtime library and host to pick up the change.

## 2026.1.122-dev - 2026-11-15

### Fixed

- Align the translation inventory regression counts with the 360 particle descriptions in the generated model, and format the managed timespan conversion as required by the source formatter.
- Qualify the client-server integration startup helper so unity builds do not confuse it with the server test helper of the same name.
- Restore the frame index, sprite and presentation offsets together when an animation-frame update throws, allowing a later update to retry the frame.
- Include the managed wrapper type alongside the entity name and id in deep shutdown diagnostics, so a name such as `Player` does not hide the entity kind.
- Record the native-extension contract disposition for the loadable client runtime startup hook across the 2026.1.118-dev to 2026.1.120-dev integration range.
- Construct the outgoing-buffer guard directly in the secure-channel regression test so Clang thread-safety analysis sees its acquisition and release. The message transaction and test assertions are unchanged.
- The published `2026.1.120-dev` commit was made on 2026-11-13 UTC; its retained heading says 2026-11-12. This correction records the discrepancy without changing the published record.

### Migration

- No project migration, compatibility marker, ABI, or resource format changes. Deep diagnostic text now includes wrapper types. Rebuild and run native tests with Clang thread-safety analysis enabled.

## 2026.1.121-dev - 2026-11-15

### Added

- Add `Game.OnPlayerMovementAuthority` for game-owned indirect movement policy,
  bone and visible-sprite map anchors, and `MapSpriteHolder.DepthOffset`.
  Existing `Elevation` and `GetBonePos` retain their meanings. See [network authority](../explanation/authority-and-networking/index.md)
  and [particle integration](../how-to/content/particle-format.md#integration).
- Add `Critter.GetLastMovingRevision`, the movement revision the most recently
  stopped plan had.

### Fixed

- Release a Vulkan effect's pipelines, pipeline layout and shader modules
  through the frame-slot deferred-destroy queues, so unloading an effect while
  a frame is in flight no longer violates the pipeline lifetime requirement and
  does not stall the device.
- Publish Vulkan image handles only after successful creation, allocation and
  binding, and reset the nonpending staging command buffer before releasing
  resources recorded by a failed texture construction. Recoverable host/device
  OOM submit failures still propagate; other submit failures and any failed wait
  terminate through the immediate native exit instead of unwinding into GPU or
  application teardown.
- Commit a server movement step's hex and map-field membership together, so
  script reactions to the step observe both already moved. A post-setter or
  re-entrant event that destroys or relocates the critter, or an authority
  callback that rejects the committed step, stops the movement without leaving
  the hex inconsistent with the map.
- Prepare visible direct-scene critters before `OnRenderMap_BeforeSprites` and
  reuse their pose across repeated draws. Independent bone followers can use
  that event; particle projection refresh does not advance simulation time.
- Keep the committed model frame and projection coherent after a layout failure,
  and validate movement timing before replacing accepted tracks or completion
  events. A failed mesh rebuild discards partial batches and remains retryable
  through `StartMeshGeneration`.
- Abort failed Mapper frames before returning to the application frame, and stop
  on unexpected exceptions in the Effekseer runtime manager instead of resuming an
  incomplete operation. Resource and render callbacks retain their existing
  recovery contracts.
- Publish the complete server startup queue before execution so a failed stage
  cannot be followed by jobs submitted after its failure handler cleared the queue.
- Make Effekseer bounds baking independent of process random state and effect
  order while preserving an explicitly authored seed.
- Place newborn model particles after a complete pose, retain live Effekseer
  bounds and finite rotations for collapsed axes, and initialize scene placement
  before simulation. Track speed events integrate across frame boundaries;
  one-shot endpoints and loop callbacks retain their documented phase behavior.
- Drain browser Mono finalizers before backend teardown, retain managed list
  owners through native array transfers, hydrate browser storage before settings
  load, and correct the browser zlib dispatch build.

### Migration

- Server revisions follow one convention: a `uint64` named `*Revision`, never `0`,
  produced by one engine-wide sequence, so a value never repeats across entities,
  sessions or kinds. `Critter.GetMovingUid()` (`uint32`, increasing by one at each
  plan start or stop) is replaced by `Critter.GetMovingRevision()` (`uint64`,
  changes at each plan start or stop, values are not consecutive). The old method
  no longer exists: scripts using it fail to compile with an unknown member. Find
  uses by searching `GetMovingUid`. Compare revisions by equality only; code that
  computed `GetMovingUid() == saved + 1` to recognise the plan that just stopped
  uses `GetLastMovingRevision() == saved`, where `saved` is `GetMovingRevision()`
  taken while the plan was active. A script property that stored the value cannot
  be `uint32`: properties have no `uint64`, so use `int64` and convert explicitly.
  Before: `uint id = cr.GetMovingUid(); ... cr.GetMovingUid() == id + 1`. After:
  `ulong id = cr.GetMovingRevision(); ... cr.GetLastMovingRevision() == id`. The
  `CritterMove` and `CritterMoveLease` messages carry the revision as `uint64`
  instead of `uint32`; the compatibility marker `0.0.90` already separates these
  endpoints, so rebuild and rebake every role together and do not mix endpoints.
  Regenerate bindings and rebuild every role. The value is runtime-only and never
  stored, so no saved data or resource format changes.
- Engine properties (`CoreProperty`, every `///@ ExportProperty`) accept
  post-setters only. Registering a value-transforming setter for one (native
  `Property::AddSetter`, an AngelScript `Game.AddPropertySetter` handler with a
  by-reference value, or a Managed `ref T` handler) now throws
  `Engine property accepts post-setters only` during module initialization, before
  gameplay. Find such registrations by searching `AddPropertySetter(` and `AddSetter(`
  for engine property enums whose handler takes the value by reference. Move each
  to an entity-only post-set reaction (Managed `Game.AddPropertyDeferredSetter` or
  the entity-only `AddPropertySetter` overload) that reads the new value and derives
  the transition from state it can read; project-declared properties keep
  transforming setters. Regenerate bindings and rebuild every role. This rule alone
  changes no saved data, resources or network marker.
- An engine property may now synchronize without `Mutable`; native engine code
  then writes it and scripts only read it. `Map.RemovedStaticItemIds` uses this,
  and the Engine pre-setter that refused shrinking writes is removed: script code
  that assigns the property, or writes it through `SetAsAny`/`SetAsInt`, now fails
  to compile or is rejected as immutable. Replace such writes with
  `Map.RemoveStaticItem()`, the only writer; it appends and returns `false` for an
  id already removed. Search scripts for `RemovedStaticItemIds` to prove no other
  writer remains. Regenerate bindings, rebuild and rebake metadata. Stored lists,
  their synchronization and reads keep their meaning, so saved data needs no
  conversion. A client-modifiable property must still be `Mutable`.
- Integrating feature baseline `27067e77ac80daf7d0c88a2868224e44948662f2` with master `9af8dc5ff4a80fda232d2539e61c1d0a52f62942` advances the compatibility marker from master `0.0.89` to `0.0.90`. Rebuild all native roles and rebake matching metadata and resources; do not mix client, server or resources across that boundary. Apply the intervening master migrations in order. The integration itself adds no saved-data conversion.
- For independent sprites following a changing bone, update and reattach the
  holder in `OnRenderMap_BeforeSprites`. Bone queries remain non-advancing reads
  of the retained pose; hidden/offscreen model timing is preserved. Rebuild native
  roles and verify atlas/direct rendering. No saved-data or resource-format
  conversion is introduced by this render-phase correction.
- From Engine `56683c4737ebbb1386ae3365be49416ac1678432` (`2026.1.90-dev`),
  regenerate script bindings and metadata, rebuild matching server, client,
  Mapper, Baker and tools, force a matching resource bake, and package all roles
  together. Runtime compatibility advances from `0.0.84` to `0.0.85`; do not mix
  endpoints or baked metadata across that boundary. Roll back matching binaries
  and resources together. This change introduces no saved-data conversion.
- Movement authority defaults to the selected actor. Projects allowing indirect
  movement subscribe to `OnPlayerMovementAuthority` and apply their own control
  policy; the engine rechecks current session, actor, map and control revision.
  Native `Player::HasPlayerMovementControl` is removed; native extensions use the
  same event. Revalidate existing vehicle and attachment paths with ordinary clients.
- Consumers of bone particles should account for first-pose placement and
  expanded live bounds; unposed owners defer their first draw. `DepthOffset` is
  a finite view-depth correction in logical map pixels and defaults to zero;
  `Elevation` remains independent. Recheck overlays and screen anchors on each
  supported renderer. Browser packages need a fresh build and normal-quit and
  persistence checks; writes formerly outside the persistent mount are not moved.
- Fully rebake existing Effekseer resources to replace previously sampled bounds.
  A fixed simulation seed provides repeatability, not coverage of every trajectory;
  inspect effect framing in representative scenes.

## 2026.1.120-dev - 2026-11-12

### Added

- `BuildTools/docs_engine_version.py --write-next --branch master --baseline-git-ref <fetched-master-sha>` writes the next master `VERSION` after preparing both changelogs. It checks the full fetched baseline commit, the version transition, both dated migration notes and the unchanged bodies and order of preceding release records, then replaces `VERSION` atomically. The existing value must be the baseline, the next version, or the exact unresolved `HEAD`/`origin/master` merge conflict backed by its index stages; stale or abbreviated baselines, other edits and inputs that change during preparation are refused. The writer neither publishes nor replaces the build, integration and validation gates. The versioning guide also records that a merge of published histories must keep the previous master tip on the target's first-parent chain for the `--history` check.

### Changed

- Reconcile the feature branch's lifecycle, attached movement, playback, message transaction, Mapper and build-marker contracts with the current master settings, persistence, synchronization and large-map changes. The feature-branch notes below retain their original revisions and migration details because their version numbers overlap independent master history.
- Complete the exact-base generated API contract review and fix native test helpers and callback cleanup for unity and lifetime validation. These changes do not alter production runtime behavior.
- The attached-controller movement authority check is the `Player::HasPlayerMovementControl` query instead of a server-file helper; every movement request path keeps the same decision. `Critter.GetAttachedCritterIds` records its first master version, `2026.1.120-dev`, as its `Since`.
- Client `Net_OnCritterMoveItem` retains the moved critter from lookup through every script callback and stops after a callback destroys it. Attachment snapshots are not published for a critter that is being destroyed.

### Migration

- Merge feature baseline `589756e6b368f1363b46b160b36a72911d3758b5` (`2026.1.101-dev`) with master baseline `54863a068c6c0dc73d0660a0147cfff601f74396` (`2026.1.119-dev`). Apply the intervening master migration notes in order and the feature-branch notes below. The manual compatibility marker advances from master's `0.0.88` to `0.0.89`: the retained attachment delivery for global groups, ordered snapshots, attached-controller movement authority and RPC refusal change network/runtime behavior that master `0.0.88` builds do not share. Client, server and resources built from master `2026.1.119-dev` are rejected by this revision and the other way round. No additional stored-document conversion is introduced by the merge itself.
- Reconfigure and rebuild affected native roles, extensions and tests, regenerate matching metadata and managed bindings, then bake and deploy server/client resources from one coherent source revision. Review settings and resource paths, holder synchronization for persistence, native map consumers and runtime library startup. Roll back matching binaries and resources together; do not mix generations.

### Feature-branch records retained at merge

#### Feature branch 2026.1.101-dev - 2026-11-02

##### Fixed

- Apply the requested cut and gag callback in the same client path search. A valid route through an admitted gag is no longer discarded by an earlier callback-free cut search.

##### Migration

- Base `c811962f25ae6d551316b76996b5e69e7436fa7a` (`2026.1.100-dev`) to `2026.1.101-dev`: rebuild Client, Mapper and the native test host. Existing callback signatures, hex coordinates, cut units, invalid-argument errors and the adjacent-hex shortcut retain their meanings. This restores positive-cut routing through admitted gag items; no project source, settings, saved-data or resource conversion is required.
- The native map owner handles cut-zero exact targets, negative-cut normalization and starts already within cut. Refused gag items and solid blockers remain impassable. The regression uses a real exported callback and script-function conversion on a wall-separated client map; project gameplay and presentation acceptance are separate.
- No manual compatibility-marker, Managed ABI, network, resource-schema or updater-format change is introduced. The marker remains `0.0.86`, Managed ABI `9`, SpriteResource v3 and snapshot format4 remain unchanged. Normal revision/metadata regeneration still applies; use one matching client/server/resource set when adopting or rolling back the Engine revision.

#### Feature branch 2026.1.100-dev - 2026-11-02

##### Fixed

- End standalone Mapper map output with exactly one LF while retaining blank separators between sections.
- Keep the separator before the next retained section when replacing a map in a multi-map container; untouched sibling blocks remain byte-exact.
- Retain the Mapper freeze documentation and its source-bound check with the normalized phase-zero API adopted in `2026.1.98-dev`; first-frame authoring behavior is unchanged.

##### Migration

- Base `f083ca17d5a36d6be921bdd579e48ed556f7694d` (`2026.1.99-dev`) to `2026.1.100-dev`: rebuild the Mapper and native test host, then re-save edited maps through the native Mapper. Existing map input, including old final blank lines, remains readable. No project script, setting, source-map or saved-data conversion is required; map IDs, property values, placement order and ownership links retain their meanings.
- Only the selected map is normalized. An untouched final sibling retains its existing EOF bytes; do not trim the entire container or use another writer to normalize it. Review the complete canonical diff and rebake both map outputs through the normal content workflow.
- No API, network, managed ABI, resource schema, updater format or manual compatibility-marker change is introduced. Native regressions cover returned text, actual disk save paths, first/middle/last multi-map replacement, exact siblings, reload and repeat saves; this does not qualify other platforms or all embedding-project map content.

#### Feature branch 2026.1.99-dev - 2026-11-02

##### Fixed

- Keep Git configuration dependencies file-only, including the first loose branch ref after `pack-refs`. Visual Studio regeneration no longer reports a Git directory as a missing file (`MSB8064`).
- Write native build markers from a stable target-specific configured hash file. A direct Visual Studio build that regenerates late now writes the same project revision as its generated header and compiled executable on that first build.

##### Migration

- Base `027a6b38a343658f383bab3ea613ef173cfc3d32` (`2026.1.98-dev`) to `2026.1.99-dev`: reconfigure and rebuild the affected native targets. No project source, setting, content or saved-data conversion is required; existing project and Engine revision identities retain their meaning. Exact-ref creation detection remains active for normal and linked Git worktrees.
- `WriteBuildHash.cmake` retains the existing literal `BUILD_HASH` mode and adds the exclusive `BUILD_HASH_INPUT_FILE` mode. Supply exactly one non-empty literal or existing non-empty file; missing, directory, empty or ambiguous inputs fail before the output is changed. The configured build helper selects the file mode automatically; callers using the literal mode need no changes.
- No network, managed ABI, resource schema, updater format or manual compatibility-marker change is introduced. The marker remains `0.0.86`, Managed ABI `9` and SpriteResource v3 remain unchanged. Reconfiguration restores the old helper on rollback; build/package markers must still describe the binaries they accompany. Windows Visual Studio and Ninja fixture checks are separate from full project build/bake and other-platform qualification.

#### Feature branch 2026.1.98-dev - 2026-11-02

##### Fixed

- Preserve loop, one-shot and frozen sprite playback through refresh and reentrant animation selection. Use explicit normalized-phase APIs: native `Sprite.GetTime/SetTime` → `GetPhase/SetPhase`, script `Game.SetSpriteTime` → `Game.SetSpritePhase`, `Item.SetAnimTime` → `Item.SetAnimPhase`, and `OnCritterAnimationInit` → `OnCritterAnimationPlaybackInit` with ref `normalizedPosition`.
- Abort an outgoing message if its writer unwinds or finalization fails, retaining earlier complete queued messages and releasing the buffer lock. Successful packets keep their existing layout, field types, units and order.
- Retain the inventory owner, moved item and peer snapshot across synchronous post-setters; stop after owner/item invalidation and skip peers removed by reentrant callbacks.
- Preserve the published monotonic movement sender contract and extend real-wire tests for ping, movement and lease payloads, paused/clamped game time and delayed dispatch. Earlier receipts remain bound to their original sources.

##### Migration

- Base `7bda9a657966d8db2e4328b5402746036564756f` (`2026.1.97-dev`) to `2026.1.98-dev`: apply the exact native, AngelScript and Managed replacements in the [sprite animation migration](../how-to/migration/script-owned-sprite-animations.md). Old API/event names are removed and unmigrated calls fail compilation/baking; no old-name aliases or persisted-data conversion are introduced. Project-owned animation roles and numeric identities retain their meanings.
- Regenerate API, bindings and metadata; rebuild affected client/server/Mapper/Baker/test roles and extensions, then force-rebake one coherent set of CoreScripts, assemblies, metadata and packs. Deploy or roll back that set together and reject mixtures.
- The manual marker stays `0.0.86`: the replaced callable/event identifiers are already hashed by codegen, while transactional buffer recovery restores the packet invariant without adding a wire field or changing its meaning. Managed ABI `9` and SpriteResource v3 are unchanged. Recheck playback/phase, reentrant slot lifetimes, failed-message recovery and real transport clocks; final native/build/bake/player qualification remains separate.

#### Feature branch 2026.1.97-dev - 2026-11-02

##### Added

- Client-only `Critter.GetAttachedCritterIds()` returns a copy of the received ordered IDs, including unloaded views. Editing it changes no attachment or authority; `Game.GetCritter(id)` may return null.

##### Fixed

- Revalidate attached movement permission, controller/connection/map identity and leases after callbacks, including renewals and speed-zero stops.
- Order global attachment snapshots with group membership and queued map context; refresh them after bounded map viewing without exposing other groups.
- Use canonical client critter paths/cuts, reject blocked neighbours, and reconcile exclusive item slots without displacing multi-item slots or retaining invalid entities across setters.
- Refuse disconnected outbound client RPC before packet mutation. Admit retained destroyed handles only to the existing native `Game.IsEntityLocked` coverage probe, without acquiring cover or weakening ordinary argument rejection.
- Compact generated search indexes by a bijective document-position permutation after the existing term filter. Preserve all documents, metadata, terms, scores and posting order under the unchanged locale byte limit.

##### Migration

- Baseline `efefc47f3ace19b4e45428a20c2a1b12fc7f7666` (`2026.1.96-dev`) to `2026.1.97-dev`: the combined lifecycle/attachment contract advances the manual marker from `0.0.85` to `0.0.86`. Incoming fault continuation, VisualOffset and coordinate/grid fixes remain. Default coordinates stay16-bit/4000; field types, units, IDs/defaults, persistence and packet order retain meaning. Managed ABI9, SpriteResource v3 and snapshot format4 are unchanged; no saved-data conversion is required.
- Regenerate API/bindings/metadata; rebuild native extensions and Client/Server/Mapper/Baker/tests, then force-rebake matching CoreScripts, assemblies and packs. Deploy/roll back that whole set; reject mixed generations. Movement handlers permit re-evaluation after callbacks; RPC callers wait for connection and cancel/defer on disconnect. The coverage probe grants no missing backend API.
- Qualify paths/cuts, slot lifetimes, attachment ordering/privacy, view return, attached/reentrant movement, covers and save/restart through the existing owners. Prior results remain historical until final combined-source native and player checks.

## 2026.1.119-dev - 2026-11-10

### Fixed

- Call `ClientStartupSettingsHook` from the loadable client runtime library. `ClientLib.cpp`, the runtime that the client host loads by default, constructed `ClientEngine` without the hook, while `ClientApp.cpp` (embedded runtime), `ServerApp.cpp` and `ServerHeadlessApp.cpp` called it, so a project that adjusted client startup settings there saw its change only in the embedded runtime. The loadable runtime now calls `ClientStartupSettingsHook(GetApp()->Settings, 1, false)` after resource synchronization and immediately before constructing the client, exactly like `ClientApp.cpp`.

### Migration

- Baseline `2026.1.118-dev` to `2026.1.119-dev`. No project migration is required: no API, property, serialization, network or resource contract changes, and the hook declaration and default stub are unchanged. A project that already defines `ClientStartupSettingsHook` now has it run in the loadable runtime as well; a hook that was written only for the embedded runtime should be reviewed once, because it now applies to the default standalone client too. A project without the hook keeps the generated no-op stub. Rebuild the client runtime library (`<Project>_ClientLib`) and host to pick up the change.

## 2026.1.118-dev - 2026-11-08

### Fixed

- Resolve map pixels exactly on a hex boundary far from the origin like the same pixels near it. `GetHexPosCoord()` rounded the lattice coordinates through `double`, so a boundary pixel millions of pixels out could pick a different neighbour than its translated counterpart; wide-coordinate maps and the `GetHexPosCoord far out on a large map` test exposed it. Lattice coordinates, cube rounding and the inside test now use exact integer arithmetic.

### Migration

- Baseline `2026.1.117-dev` to `2026.1.118-dev`. No project migration is required: no API, property, serialization, network or resource contract changes. A pixel exactly on a hex boundary may resolve to a different adjacent cell than before when floating-point rounding picked it; the result is now the same at every map distance. Rebuild the client and server roles to pick up the fix.

## 2026.1.117-dev - 2026-11-08

### Fixed

- Keep the release-safety documentation test aligned with the zero-based settings initialization. `ResolveSettingValue()` receives the baking mode as a parameter, so its target-directive guard reads `!baking_mode`; the test still expected the former member expression and failed the documentation job on every commit after `8b1a9d5547`. No Engine behavior changes.

### Migration

- Baseline `2026.1.116-dev` to `2026.1.117-dev`. No project migration is required: only a documentation test expectation changes; no API, property, serialization, network or resource contract changes.

## Fork-audit branch: 2026.1.117-dev (fix/forks-audit-20261108, 2026-11-08)

These notes were published as the `Current` entry of the side branch `fix/forks-audit-20261108` (baseline `c5101d149a`, `2026.1.116-dev`; tip `ef89118d2e`), whose `VERSION` was `2026.1.117-dev`. That identifier is not the master `2026.1.117-dev` above. Master receives these changes in `2026.1.123-dev`, whose entry records how each of them landed. A project pinned to the branch already has them and applies the master entries from `2026.1.117-dev` onward when it moves to master.

### Fixed

- Stop losing SDL_GPU texture uploads. A burst of region updates cycled one transfer buffer inside a single command buffer, and Metal silently dropped some copies, leaving atlas regions transparent. Uploads now submit in bounded chunks, and a transfer buffer is submitted before it is replaced. A 32 MB staging ring with at most four rings in flight bounds memory during a map load instead of growing one buffer per upload.
- Scale mouse coordinates by the window pixel density. SDL reports pointer positions in window points while the renderer works in pixels, so clicks, hover, wheel and relative motion landed at half the distance on 2x displays. `SetMousePosition` converts back to points.
- Apply the chosen critter's authoritative equipment slots before refreshing its view and firing `OnCritterAction`; a single-item slot also moves its displaced item to the previous slot. Non-chosen critters replace their public inventory even with an empty snapshot, before view refresh, so moving the last public item clears stale equipment.
- Finish interrupted database recovery cleanup. Cleanup now retires and syncs the pending log before truncating committed progress; an empty pending log with surviving committed progress is treated as interrupted cleanup rather than replayed. If cleanup fails in-process, the next failed-backend commit finishes it before appending to the pending file.
- Track the exact spelling of written baker outputs, so the stale-cased output sweep cannot rename a deliberately renamed resource back. Resolve always-rebaked `ConfigBaker` outputs lazily through `BakerDataSource` instead of failing with "Baked output is not current for its source inputs".
- Compile the client critter model query without an unused-variable warning when 3D support is disabled, and remove an unused lambda from `ScriptSystem::FindFunc`.

### Changed

- Refresh the bundled examples for the current Engine: generated enum setting defaults are numeric, the removed AngelScript `CoreScripts` input is no longer referenced, `MinimalMultiplayer` calls `AddItem` without the removed count argument, every example declares its own development secure-channel key pair, and server targets receive the Baker runtime library.

### Migration

- Baseline `c5101d149a` (`2026.1.116-dev`) to `2026.1.117-dev`. No stored document, property, resource-schema, network-message or `MigrationRule Version` change; rebuild every native role and the Baker. Existing project scripts and configs keep their meaning. Journeys left by the older committed-first cleanup order may still need the isolated recovery procedure, and rolling back to a runtime without retired-generation handling requires both journals empty. Example packs need a rebake only when a project uses them.

## 2026.1.116-dev - 2026-11-08

### Fixed

- Restore the Linux server build. `EntityManager::ReserveRegistrationId()` declared its `FO_TSA_EXCLUDES(_registryLock)` attribute after a trailing return type, which clang does not late-parse, so the lock declared further down the class was an undeclared identifier. MSVC ignores the attribute, which hid the error on Windows. The method now has a leading return type, so the attribute is parsed after the class is complete.
- Shorten the `StaticMap` class comment and the `PathFindingCost` test comment to the two-line limit of the comment standard audit.

### Migration

- Baseline `2026.1.115-dev` to `2026.1.116-dev`. No project migration is required: no API, property, serialization, network or resource contract changes; the edits are a declaration form and two comments. A project baseline of exception-safety classifications keyed on function bodies is unaffected, because neither function body changes.

## 2026.1.115-dev - 2026-11-08

### Fixed

- Stop a server-wide freeze between entity registration and the Game singleton lock. Every `Server.EntityIdReserveBatch` ids a registration persisted the next `LastEntityId` bound while it held the entity registry and waited for the Game lock, while a `Game.Lock()` holder that looked an entity up waited for the registry. Both threads stopped, and every following Game property access, entity lookup and registration stopped behind them, so the worker pool and connection handling stopped. A fresh id is now reserved before the registry is taken, the bound is persisted under the Game lock without the registry, and `FlushExactEntityId()` takes the Game lock first. `ServerEntityIdReserveWaitsForGameLockOutsideRegistry` covers the order.
- Stop the same kind of freeze between a player's connection and the Game singleton lock. `Player::Send_LoginSuccess()` and `Player::Send_InitData()` held the connection while they waited for the Game lock to encode the global values, and a thread inside a `GameLock` scope that wrote a public Game property or called a client waited for that connection. The global values are now encoded before the connection is taken. `PlayerGlobalVarsAreCapturedBeforeTheConnectionIsTaken` covers the order.

### Migration

- Baseline `0d1a56de63` (`2026.1.114-dev`) to `2026.1.115-dev`. No project migration is required: entity ids stay unique and monotonic, the `LastEntityId` bound is still stored before any id of its range is handed out, and stored documents, property IDs, network messages, Managed ABI, resource schemas and the `MigrationRule Version` marker are unchanged. `Server.EntityIdReserveBatch` must be positive: a zero or negative value previously stored a bound below the id it handed out and now fails the first fresh registration. Rebuild the server role to pick up the fix.

## 2026.1.114-dev - 2026-11-06

### Fixed

- Register the shared `ExplicitlyPersistent` core property for custom entity types as well. Custom types registered only `CustomHolderId` and `CustomHolderEntry`, so `MakePersistent()` with an explicit request, including the script `Entity.MakePersistent(bool)`, wrote the flag into the custom type's next property and failed or corrupted it.
- Regenerate the API, image-format, map-format and prototype-format references, whose source anchors went stale with the SPDX header change.

### Migration

- Baseline `320c982767` (`2026.1.113-dev`) to `2026.1.114-dev`; central `MigrationRule Version` `0.0.87` to `0.0.88`. Every custom type gains the persistent `bool ExplicitlyPersistent` core property right after `CustomHolderEntry`, which moves the registration index of each later custom-type property by one. Reconfigure, rebuild every native role and rebake metadata and scripts together; mixed builds and resource sets are rejected by the compatibility check. Stored documents keep their named fields and need no conversion: a missing `ExplicitlyPersistent` reads as `false`. Scripts that call `Entity.MakePersistent(bool)` on custom entities now work instead of failing. Roll back the binaries and resources together.

## 2026.1.113-dev - 2026-11-06

### Fixed

- Keep every holder's restore index equal to the held entities that have their own records: map, critter-inventory and nested-container lists for items, `Map.CritterIds` for critters that are not player-controlled, `Location.MapIds` for maps and persistent holder entries for custom entities. Attaching or detaching a persistent entity, promotion and demotion change the listing strictly; a temporary entity leaves it untouched. Promotion records children before their holder and demotion removes a holder's record before its children's, so an interrupted change leaves unreferenced records rather than references to missing ones.
- Validate the holder of the entity's restore index before changing persistence flags, storage or restore membership. Cover rejection in both directions with two workers, and real removal, destruction and unload/load of items, critters, maps and custom entities.

### Migration

- Baseline `8b32281d50` (`2026.1.112-dev`) to `2026.1.113-dev`. `MakePersistent(bool)` retains its argument and persistence meaning. Cover the entity and the holder of its restore index before calling it: the immediate holder of an item, the map of a critter that is not player-controlled, the location of a map and the holder of a custom entity, as required by the complete native call graph. Review callers that change the persistence of held entities before adoption. An uncovered holder raises `Entity access without sync` before mutation. Native callers need the same cover.
- Rebuild matching server/baker and native consumers, regenerate the API reference and rebake project scripts. Property IDs, declared document layouts, network messages, the `MigrationRule Version` marker, Managed ABI and resource schemas are unchanged. The read-only `Map.ItemIds`, `Critter.ItemIds`, `Item.InnerItemIds`, `Map.CritterIds`, `Location.MapIds` and persistent holder-entry `<Entry>Ids` properties no longer list temporary entities, also in temporary holders; read the held entities through the runtime getters such as `Map.GetItems()`, `Critter.GetItems()` or `Location.GetMaps()` instead. Search with `rg -n 'ItemIds|CritterIds|MapIds|InnerItemIds' <project-source-dirs>`. Already missing records remain load errors; there is no startup pruning or implicit repair. Preserve coherent binaries/storage and review pre-existing inconsistencies through an isolated restore. Rollback uses the preceding matching binaries/data without a new conversion.

## 2026.1.112-dev - 2026-11-06

### Fixed

- Order flat map sprites by their sub-layer before their row. A flat sprite has no ground depth, so below `DrawOrderType::NormalBegin` the draw-order key is now `[group 6][sub-layer 8][gap 4][hex Y 24][hex X 22]`: `Item.DrawOrderSubLayer` is a paint layer that outranks the hex row, and rows and X order only sprites of one sub-layer. Before, a flat decal on a later row covered a flat marker with a higher sub-layer on an earlier row, so ground decals showed through a marker strip wherever their hex happened to sort after the strip's cell. The standing key is unchanged. `Test_MapSprite.cpp` pins both orders.

### Migration

- Baseline `6ea95ac28d` (`2026.1.111-dev`) → `2026.1.112-dev`. No project source, generated-model or persisted-data migration is required, and no stored property, network protocol, `MigrationRule Version`, Managed ABI or resource schema changes. Rebuild the client and the Mapper; a bake is needed only to apply project content that now relies on the order. Flat sprites whose sub-layers differ may paint in a different order than before: a flat sprite with a higher `DrawOrderSubLayer` now covers a lower one on any row, whereas it used to do so only on the same row. Sprites with equal sub-layers keep their row-then-X order. Check flat decals that carry a non-zero sub-layer (for example a flat carryable at `+1`).

## 2026.1.111-dev - 2026-11-06

### Fixed

- Measure map scene depth from the view's top pixel row instead of absolute map depth. `GeometryHelper::GetHexMapDepth(rawHex, hexOffset, elevation, originY)` gives a sprite's depth relative to that row with the row difference in integers, `SpriteManager::DrawSprites` takes the origin row, and `MapView::DrawMap` sizes the ortho depth range per frame from the view instead of from the map corners. Far from the origin of a continent-sized map, depths of millions rounded away the layer bias and the standing-sprite depth slope, so direct-draw models and particles z-fought against walls; depths now keep the precision of a small map.
- Resolve screen and map pixels to cells in `GeometryHelper::GetHexPosCoord` exactly: square geometry solves its diamond lattice in integers, so a pixel on a cell edge rounds the same way everywhere, and hexagonal geometry finds its lattice coordinates in `float64_t`. Pixels millions away from the origin of a large map no longer resolve to a neighbouring cell near its edges.
- Take the vector difference in integers before scaling in `GeometryHelper::GetLineDirAngle`, so a short vector between far map positions keeps its angle.
- Square the segment offset of `MovingContext` in `float64_t`; a segment longer than about 46,000 pixels overflowed `int32` before.
- Trace light rays in `MapView::TraceLightLine` from the step count relative to the source hex, so rays end on the same cells wherever the light stands; the float accumulator drifted by up to a fifth of a hex far out on a large map.
- Clamp the client scroll against the scroll area with integer edges relative to the view, so the camera no longer jitters by up to half a pixel at the area border far out on a large map.
- Keep `ModelInstance` body rotation within one turn: a completed turn lands on its target instead of adding 360 degrees per lap.
- End an item flight at its start offset plus the travelled direction (`ItemHexView`); the end point multiplied the start offset by the distance before.
- Compute `Map.GetHexScreenPosF` for hexes far from the view in `float64_t` before narrowing the screen result, and decide the last SPARK bounds simulation step from the step count instead of a float accumulator.

### Migration

- Baseline `b055b5da22` (`2026.1.110-dev`) to `2026.1.111-dev`. No API, settings, wire protocol, `MigrationRule Version`, Managed ABI, saved data or resource schema change. Rebuild every native role. Native code calling `SpriteManager::DrawSprites` passes the depth origin row after the draw area (`MapView::GetMapDepthOriginY()` for a map view). A pixel exactly on a cell edge, a light ray near a half-hex tie and a SPARK effect whose simulated duration falls on a step boundary may resolve differently than before; rebake to refresh particle bounds.

## 2026.1.110-dev - 2026-11-06

### Changed

- Build the large-map tests with 16-bit map coordinates: `TraceIsTheSameAnywhereOnTheMap`, `VeryLongTracesReachTheirTargetAndStayInvariant`, `VeryLongSquareTracesFollowTheExactLine` and `PathFinding::RoutesMatchOnContinentSizedMaps` no longer put a literal above the `mcoord_t` range into a map size on the skipped wide-coordinate branch, so `LF_UnitTests` compiles without `FO_MAP_WIDE_COORDS`.
- Identify a pending baked-map read in the server static-map cache by its shared promise instead of the integer value of the promise address. No behavior changes.

### Migration

- Baseline `9e096e8f6f` (`2026.1.109-dev`) to `2026.1.110-dev`. Tests and an internal cache token only: settings, script API, wire protocol, the `MigrationRule Version` marker, Managed ABI, saved data and resource schemas are unchanged, so no project migration is required. Projects built with 16-bit map coordinates (`FO_MAP_WIDE_COORDS` off) can compile `2026.1.109-dev` tests only with this step; rebuild every native role and the tests.

## 2026.1.109-dev - 2026-11-05

### Changed

- Index `ChunkedTwoDimensionalGrid` blocks through a two-level table: the top level holds one owner per 32x32 block slots, and a slot table is allocated on the first write inside it. A grid at the maximum map size no longer allocates a map-sized block index (512 MB for 128,000 cells per side with 16-cell blocks). Field addresses, empty-cell reads and resize semantics are unchanged.
- Store each client map field's applied light in `MapView::Field::Light` instead of a dense per-map colour buffer. `MapView::SetupSpriteLight(mspr, corner)` resolves the sprite's hex and corner neighbours and writes those fields; `MapSprite::SetLight` now takes the three resolved light pointers. Mapper resize needs no per-cell light pass.
- Number client roof groups from the tracked set of roof fields in the former x-major, y-minor order, clear scroll blocks of a map without a scroll axial area from the previously blocked fields only, and destroy views outside a resized map from the view lists. Group numbers and blocked cells are unchanged.
- Size the block index of a path search by the window its length limit allows around the start (`MaxLength` plus the multihex footprint and the goal ring, clipped to the map) instead of by the whole map, so a search costs the same on a continent-sized map as on a small one; the enclosure probe tracks hexes it floods outside the window separately. Routes are unchanged.
- Read a proto map's baked server content when it is first needed instead of at server startup. `MapManager::LoadFromResources()` only checks that every `.fomap-bin-server` has its proto map; `MapManager::GetStaticMap()` reads the content on first use (a map instance, `Map.LoadRuntimeStaticItems`, `Map.GenerateContent` or `Game.GetStaticItemsForProtoMap`) and caches it; concurrent first requests for one map share a single read. A damaged or missing map file is reported then, as a `MapManagerException`, instead of failing startup.
- Trace `LineTracer` lines in `float64_t` relative to their start hex, take each square-geometry position from the step count instead of summing steps, and cast the ray of the angle-and-distance form from a hex at the map origin with the start's column parity. Rounding no longer depends on where a line lies on the map or on how long it is: a line far out on a continent-sized map takes the same steps as the same line near the origin, and a square line tens of thousands of cells long stays on the cells nearest its exact course. Before, a `FreeMovement` route straightened around coordinate 120,000 could drift by a fraction of a hex. Anywhere on a map, a straightened route may now pick the other of two nearly equal hexes; results, reachability and route lengths of path searches are otherwise unchanged.

### Added

- Add the `float64_t` math constants `SQRT3_FLOAT64`, `SQRT3_X2_FLOAT64`, `RAD_TO_DEG_FLOAT64` and `DEG_TO_RAD_FLOAT64` beside their `float32_t` counterparts in `BasicCore.h`, and `wrap_angle(angle)` in `SafeArithmetics.h`, which wraps an angle in degrees of any floating-point type by whole turns into [0, 360] (a negative whole turn gives 360).
- Add `TwoDimensionalGrid::ClearArea(origin, size)`, implemented by the static, chunked and dynamic grids. It resets every cell of the clipped rectangle; the chunked grid releases blocks the area covers completely and slot tables it empties. `ChunkedTwoDimensionalGrid::GetAllocatedChunkCount()` reports allocated blocks.
- Add runtime loading of other maps' content into a map instance. Server and client `Map.LoadRuntimeStaticItems(mapPid, destHex, idOffset)` copy the static items of proto map `mapPid` into the map as runtime static items, with the source's first hex landing at `destHex` and return the copies' ids, each the baked id plus `idOffset` (an overload with `sourceHex` and `sourceSize` before `idOffset` copies only the items of that area, its first hex landing at `destHex`); an id that overflows, is zero, repeats or is already used on the map rejects the whole load; `Map.UnloadRuntimeStaticItems(runtimeStaticItemIds)` removes them again, and the client releases the field blocks they leave empty. Server `Map.GenerateContent(mapPid, destHex)` creates the proto map's critters and dynamic items as entities of the map and returns their ids. Runtime static items take part in every static query, blocking and triggers like baked ones, are not persisted and cannot join `RemovedStaticItemIds`. Server `Game.LoadStaticMap(mapPid, asyncLoad)` and `Game.LoadStaticMaps(mapPids, asyncLoad)` read one or several proto maps' content ahead, on the calling thread or on worker threads returning at once, `Game.UnloadStaticMap(mapPid)` frees it when no map instance uses it, and `Game.IsStaticMapLoaded(mapPid)` reports a finished read.

### Migration

- Baseline `90061a40d4` (`2026.1.108-dev`) to `2026.1.109-dev`; this reapplies the large-map work that `2026.1.103-dev` reverted. Settings, wire protocol, the `MigrationRule Version` marker, Managed ABI, saved data and resource schemas are unchanged; no content or save conversion is required. The script API only gains the methods listed above. Rebuild every native role (Server, Client, Mapper, Baker and tests) and regenerate both scripting backends, because the grid template and the `MapView` and `Map` layouts change. `StaticMap::ApplyItemToField()` becomes a private member, `StaticMap::MergeFieldInto(hex, field)` adds a map's items on a hex to another field, and `StaticMap::BuildFieldWithout()` is no longer `const`, because both hand out the map's items as mutable.
- Baked maps are no longer read at startup: the first instance of a map reads its file on the creating thread, and an error in a map nobody creates goes unreported. A project that relied on startup to validate every baked map can call `Game.LoadStaticMap(mapPid, false)` for each one in a check. Native code that called `MapManager::GetStaticMap()` for a missing file got a failed lookup before and gets a `MapManagerException` now.
- Native code: replace `mspr->SetLight(corner, map->GetLightData(), map->GetSize())` with `map->SetupSpriteLight(mspr, corner)`; `MapView::GetLightData()` is removed and its old dense-buffer call no longer compiles. Detect callers with `rg -n "GetLightData|SetLight\(" SourceExt` (or the project's native source roots). A custom `TwoDimensionalGrid` subclass must implement `ClearArea`; the pure virtual reports a missing override at compile time.
- Acceptance owners are the `TwoDimensionalGrid` cases (continent-sized index, area release, bounded load/unload cycles, dynamic/static `ClearArea`), `ClientMaximumSizeMapLoadsWithoutMapSizedWork`, `PathFinding::RoutesMatchOnContinentSizedMaps`, `MapLoadsAndUnloadsContentOfOtherMaps`, `ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps`, and the existing static map, removal, roof, light, scroll and hit-test cases.

## 2026.1.108-dev - 2026-11-05

### Changed

- Repair test fixtures for fresh metadata settings, packaged viewer resource mounts and embedded profile line endings across Windows and Linux.

### Migration

- No project migration is required: these changes affect tests only and preserve runtime, resource, ABI and network contracts.

## 2026.1.107-dev - 2026-11-05

### Changed

- Separate initial `SetupConfigAtPath`, `SetupInternalConfig`, `SetupResourceConfig` and `SetupDefaultSettings` from partial `Apply*` overlays. Each setup requires a fresh zero snapshot; repeated/mixed setup rejects before mutation, and failed file/profile setup permits retry. Successful setup adds no clear/default pass.
- The packaged marker is private to application initialization. Runtime reads packaged mode and runtime identity from settings; C++ pack mounts take an explicit mode as their first argument, and auto settings take the runtime identity. No config/metadata format changes.
- Restart after a resource configuration update only when effective Engine settings or pack declarations change. Refresh custom/game settings, removed values and typed caches in place before ClientEngine creation; preserve local/CLI/auto precedence and native settings storage.
- The targeted refusal of retired `Baking.ResourcesDir`, `Baking.CacheResources`, `Baking.PlatformBinaries`, `Baking.ClientResources` and `Baking.ServerResources` is marked `FO_TEMPORARY_COMPAT(RetiredBakingDirectorySettings, "2026-12-31")` in the implementation and its rejection tests. The dated marker tracks removal of this diagnostic and adds no runtime work or old-name aliases.
- The packager moves the main-section `Common.ResourcesPath` line to the first line of each embedded profile so bootstrap finds it immediately. Its value and all other line ordering are preserved; full resource profiles and baked source files are unchanged.
- Interthread game clients request the common resource descriptor matching their shared client distribution; updater connections and network game clients retain platform-specific payload selection. Resource hash and metadata checks remain strict.
- Produce separate full resource profiles (`.fomain-server/client`) and embedded Engine/bootstrap profiles (`.fomain-embedded-server/client`). Package executables and updater runtime modules from the embedded profile, retain full profiles for resource loading and package-time settings, and require both outputs.
- Startup applies one main profile to zero: resource config when present, otherwise the binary config. Bootstrap scans only embedded `Common.ResourcesPath`; the unselected profile is not parsed or applied. Unpackaged startup applies authored config/sub-configs without reference defaults. Local preferences, CLI and auto keep their order; CLI and auto run once. Packaged sub-config requests use `FO_VERIFY_AND_CONTINUE`.
- Config/ClientConfig bakers omit typed zeros and retain all nonzero declared game values. Resource config initializes fresh settings before overlays; repeated or misplaced calls are rejected, with full zero checks in debug. The clean-state flag and successful replacement copy/allocation are removed; failed partial Apply restores a zero snapshot. Ordinary Apply operations retain overlay semantics. Updater compares raw config before validation, validates changed text once and preserves preferences before a cache-path restart.
- Replace `Baking.ServerResources` / `Baking.ClientResources` with one runtime `Common.ResourcesPath=Resources`. Server packages keep own packs at that root and client distribution in `Client`. CLI path overrides and Android APK asset URIs remain supported. No resource-directory CMake option is introduced.
- Metadata Setting records contain only name/type; remove metadata initial-value storage and BaseEngine application. Author completeness checks remain, including explicit empty values. Metadata file version advances from 5 to 6.
- Increase the generated internal-config reservation from 20000 to 40000 bytes; the packager enforces each binary's actual capacity.

### Migration

- Rename C++ `ApplyConfigAtPath`, `ApplyInternalConfig`, `ApplyResourceConfig` and `ApplyDefaultSettings` to their `Setup*` counterparts. Select one base before overlays; keep `ApplyConfigFile` for preferences and partial input. Migrate fixtures that loaded a root after defaults to construct directly from the root. Existing completeness state now distinguishes fresh/initialized/complete without changing `HasCompleteConfig` meaning. Rebuild native consumers; this API change adds no metadata, serialized or network migration.
- Main loading uses the existing StandaloneClient flag for client-only writable overlays; server/tool profiles use their base packs. Packaged embedded-client clones point to the server distribution's Client child. Game integer ranges and enum resolution are validated before zero filtering.
- Baked profiles carry a native compatibility comment. During a standalone client's native-first restart, optional older/incompatible profiles defer to the embedded engine/bootstrap fallback before any obsolete keys are parsed; the following resource synchronization installs the matching profile. No old-name aliases or extra Apply are introduced. Keep the cache location unchanged for first adoption, or move preferences explicitly before a native-only transition.
- Move directory settings into Common: `Common.ResourcesPath`, `Common.CachePath` (renamed from `Baking.CacheResources`) and `Common.PlatformBinariesPath`. Update authored configs, generated/native readers, package integration and CLI flags; the old Baking keys are rejected.
- Baseline `3d56c1f3f9` (`2026.1.106-dev`) → `2026.1.107-dev`; central `MigrationRule Version` `0.0.86` → `0.0.87`. Reconfigure, rebuild all native roles/client runtime libraries, rebake metadata/config/scripts together and repackage every distributed target. Metadata v5/three-column Setting input is rejected. No persisted entity/property conversion is required; Managed ABI remains 9.
- Replace both old resource settings and their native/generated/CLI consumers with `Common.ResourcesPath`. Recreate server delivery as `<ResourcesPath>/` plus `<ResourcesPath>/Client/`; update deployment/smoke paths together from one bake. Content Showcase retains `Resources-Baked` in its authored config. Keep a coherent previous native/resource set for rollback.
- Resource reader callers use `ReadResourceConfig(const FileSystem& metadata, bool required)`. Caller mounts the Metadata view before reading it. ApplicationInit scans the canonical embedded ResourcesPath line before resource lookup; ResourceApply never reads the binary. Directory relocation must update the embedded locator or supply a CLI override. The chosen profile owns all values, including those formerly carried by metadata.
- Author every required setting, including intentional zeros; filter only baked profiles. Strings `0`/`false`, nonempty arrays and runtime directives keep their meanings. BootstrapGameSettings selects the only game values included in the embedded config. Update fixtures expecting implicit unpackaged defaults or metadata values; use explicit defaults only where the fixture requires them.
- Deploy compatible native runtimes before zero-based resources. Native promotion/restart precedes resource synchronization/restart; platforms without native self-update need a new bundle. Never deliver these profiles to runtimes restoring defaults or metadata baselines. Offline cache-path changes require an explicit preference move; live updater migration keeps an existing destination.

## 2026.1.106-dev - 2026-11-04

### Fixed

- Reconcile the generated-description translation test with the existing `Game.SimulateTouchScroll` description: 5003 translated entries across nineteen domains, including 2596 API descriptions. Preserve strict completeness, stable-locator and missing-translation checks.

### Migration

- Baseline `4375450b39` (`2026.1.105-dev`) → `2026.1.106-dev`. No project source, content, generated-model or persisted-data migration is required: this update changes only stale test expectations and release notes. The translated description already exists in the source-owned catalog. Runtime declarations, existing values, ownership, network protocol, `MigrationRule Version`, Managed ABI and resource schemas remain unchanged; there is no additional rebuild or bake boundary.

## 2026.1.105-dev - 2026-11-04

### Fixed

- Load the real CMake command wrappers in the isolated coverage-companion fixture before including the Applications stage. `AppendSourceProperty` now has the same implementation as in normal configuration; the fixture retains its library-reuse, quick-exit profile, and resource-pack hash instrumentation checks.

### Migration

- Baseline `28b3a9b22a` (`2026.1.104-dev`) → `2026.1.105-dev`. No project source, content, generated API or persisted-data migration is required: only a test fixture and its documentation change. Production CMake behavior, runtime declarations, existing values, ownership, network protocol, `MigrationRule Version`, Managed ABI and resource schemas remain unchanged. Run `python -m pytest BuildTools/tests/test_codecoverage_llvm_objects.py`; its five platform configurations exercise the actual CMake stage on the host and do not establish runtime acceptance on another platform. There is no additional rebuild or bake boundary.

## 2026.1.104-dev - 2026-11-04

### Fixed

- Reconcile the API model test's fixed inventory expectations with the existing `Game.SimulateTouchScroll` export: 2593 source-owned symbols, including 2592 experimental symbols and one internal symbol. Keep the independent source-inventory and model checks intact.

### Migration

- Baseline `0bd0702354` (`2026.1.103-dev`) → `2026.1.104-dev`. No project source, content or persisted-data migration is required: this update changes only test expectations and release notes. Runtime declarations, generated API models, defaults, units, IDs, ownership, network protocol, `MigrationRule Version`, Managed ABI and resource schemas remain unchanged; there is no additional rebuild or bake boundary. Earlier update migrations still apply in order.

## 2026.1.103-dev - 2026-11-04

### Changed

- Revert the large-map integration published as `2026.1.102-dev` (`82ac7d57fe`..`72c1be91a0`): it reached master without review and returns as a pull request. Sources, scripts, generated models and documentation are again those of `2026.1.101-dev`.

### Migration

- Baseline `72c1be91a0` (`2026.1.102-dev`) to `2026.1.103-dev`. Code built on `2026.1.102-dev` that uses `Map.LoadStaticItems`, `Map.UnloadStaticItems`, `Map.GenerateContent`, `Game.LoadStaticMap`, `Game.LoadStaticMapsAsync`, `Game.IsStaticMapLoaded`, `Game.UnloadStaticMap`, `Game.OnGenerateStaticItemIds`, `TwoDimensionalGrid::ClearArea` or `MapView::SetupSpriteLight` no longer compiles until the pull request lands; the `2026.1.101-dev` notes apply unchanged. Rebuild every native role, regenerate both scripting backends and rebake together; `MigrationRule Version` stays `0.0.86` and Managed ABI stays `9`.

## 2026.1.102-dev - 2026-11-04

### Changed

- Index `ChunkedTwoDimensionalGrid` blocks through a two-level table: the top level holds one owner per 32x32 block slots, and a slot table is allocated on the first write inside it. A grid at the maximum map size no longer allocates a map-sized block index (512 MB for 128,000 cells per side with 16-cell blocks). Field addresses, empty-cell reads and resize semantics are unchanged.
- Store each client map field's applied light in `MapView::Field::Light` instead of a dense per-map colour buffer. `MapView::SetupSpriteLight(mspr, corner)` resolves the sprite's hex and corner neighbours and writes those fields; `MapSprite::SetLight` now takes the three resolved light pointers. Mapper resize needs no per-cell light pass.
- Number client roof groups from the tracked set of roof fields in the former x-major, y-minor order, clear scroll blocks of a map without a scroll axial area from the previously blocked fields only, and destroy views outside a resized map from the view lists. Group numbers and blocked cells are unchanged.
- Index path-search blocks through a hash table when a map has more than 65,536 search blocks, instead of a map-sized block index per search. Smaller maps keep the dense index; routes are unchanged.
- Read a proto map's baked server content when it is first needed instead of at server startup. `MapManager::LoadFromResources()` only checks that every `.fomap-bin-server` has its proto map; `MapManager::GetStaticMap()` reads the content on first use (a map instance, `Map.LoadStaticItems`, `Map.GenerateContent` or `Game.GetStaticItemsForProtoMap`) and caches it; concurrent first requests for one map share a single read. A damaged or missing map file is reported then, as a `MapManagerException`, instead of failing startup.

### Added

- Add `TwoDimensionalGrid::ClearArea(origin, size)`, implemented by the static, chunked and dynamic grids. It resets every cell of the clipped rectangle; the chunked grid releases blocks the area covers completely and slot tables it empties. `ChunkedTwoDimensionalGrid::GetAllocatedChunkCount()` reports allocated blocks.
- Add runtime loading of other maps' content into a map instance. Server and client `Map.LoadStaticItems(mapPid, offset)` copy the static items of proto map `mapPid` with their hexes moved by `offset` and return the copies' ids (an overload with `sourceHex` and `sourceSize` copies only the items of that area, its first hex landing at `offset`), which handlers of the new server and client event `Game.OnGenerateStaticItemIds(map, mapPid, offset, itemIds)` choose; `Map.UnloadStaticItems(ids)` removes them again, and the client releases the field blocks they leave empty. Server `Map.GenerateContent(mapPid, offset)` creates the proto map's critters and dynamic items as entities of the map and returns their ids. Loaded static items take part in every static query, blocking and triggers like baked ones, are not persisted and cannot join `RemovedStaticItemIds`. Server `Game.LoadStaticMap(mapPid)` and `Game.UnloadStaticMap(mapPid)` read a proto map's content ahead and free it when no map instance uses it; `Game.LoadStaticMapsAsync(mapPids)` reads several on worker threads and returns at once, and `Game.IsStaticMapLoaded(mapPid)` reports a finished read.

### Migration

- Baseline `20998dd3e8` (`2026.1.101-dev`) to `2026.1.102-dev`. Settings, wire protocol, the `MigrationRule Version` marker, Managed ABI, saved data and resource schemas are unchanged; no content or save conversion is required. The script API only gains methods and the event listed above. Rebuild every native role (Server, Client, Mapper, Baker and tests) and regenerate both scripting backends, because the grid template, `MapView` and `Map` layouts and the event list change.
- Baked maps are no longer read at startup: the first instance of a map reads its file on the creating thread, and an error in a map nobody creates goes unreported. A project that relied on startup to validate every baked map can call `Game.LoadStaticMap(mapPid)` for each one in a check. Native code that called `MapManager::GetStaticMap()` for a missing file got a failed lookup before and gets a `MapManagerException` now.
- Native code: replace `mspr->SetLight(corner, map->GetLightData(), map->GetSize())` with `map->SetupSpriteLight(mspr, corner)`; `MapView::GetLightData()` is removed and its old dense-buffer call no longer compiles. Detect callers with `rg -n "GetLightData|SetLight\(" SourceExt` (or the project's native source roots). A custom `TwoDimensionalGrid` subclass must implement `ClearArea`; the pure virtual reports a missing override at compile time.
- Acceptance owners are the `TwoDimensionalGrid` cases (continent-sized index, area release, bounded load/unload cycles, dynamic/static `ClearArea`), `ClientMaximumSizeMapLoadsWithoutMapSizedWork`, `PathFinding::RoutesMatchOnContinentSizedMaps`, `MapLoadsAndUnloadsContentOfOtherMaps`, `ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps`, and the existing static map, removal, roof, light, scroll and hit-test cases.

## 2026.1.101-dev - 2026-11-03

### Fixed

- Store native image-import direction sequences in Engine `array` to avoid the GCC 13.3 aggregate-initialization compiler crash in FOFRM/FRM and their Baker/Mapper consumers. Preserve seven additional directions, empty defaults, direction order, frame data and SpriteResource v3 serialization.
- Qualify the updater fixture's server factory so ordinary and unity native test builds select the same integration resources.

### Added

- `Game.SimulateTouchScroll(pos, offsetPos)` injects an aggregated scroll gesture through the ordinary client input path, updating `MousePos` and delivering `OnTouchScroll` with signed pixel coordinates. Client/Mapper scripts can use it in both scripting backends; built-in engine events retain subscription-only script surfaces.

### Migration

- Baseline `1ad91af9998feab93c63d6abc9932bcc4db21fdc` (`2026.1.100-dev`); target `2026.1.101-dev`. This replaces the native `ImageImport::FrameCollection::Dirs` field type `FrameSequence[MAX_DIRS_MINUS_ONE]` with `array<FrameSequence, MAX_DIRS_MINUS_ONE>`. `Main` remains direction zero; the seven additional sequences retain their ordering, independent durations, motion/placement, shared-frame indices, copy/move ownership and empty initial state. The direction-storage migration requires no script API or authored asset changes. The additive scroll simulation operation extends the source-owned API inventory; regenerate bindings and metadata together with both scripting backends.
- Search custom native loaders for `FrameCollection`, `.Dirs`, C-array references and implicit pointer conversions. Keep range iteration and element access; for a signed nonzero direction use `collection.Dirs[numeric_cast<size_t>(direction - 1)]`. Replace `FrameSequence* first = collection.Dirs;` with a sized span where possible, or `FrameSequence* first {collection.Dirs.data()};` only at the final foreign-API boundary. A C-array-only overload or old implicit pointer conversion now fails compilation; no compatibility conversion is supplied. Recompile custom loaders against the selected headers, including ones loaded through `ImageBaker::AddLoader`.
- Reconfigure and rebuild Baker, Mapper, native tests and affected extensions, regenerate metadata, then bake one matching client/server resource set before packaging. Native record layout is revision-specific: rebuild binary extensions and replace their host together. There is no persisted-data conversion, renamed property/identity, network protocol change, Managed ABI marker bump or SpriteResource schema change; `MigrationRule Version` stays `0.0.86`, Managed ABI stays `9`, and the image container stays v3. The generated dense method inventory and ABI content hash change with the addition; metadata, bindings and assemblies must come from one bake. Back up the executable/resource set and roll it back together.
- Validate the affected Fofrm/Frm translation units with GCC 13.3, native image import/transform/dependency and invalid-loader cases, then ordinary/unity native tests and the embedding-project bake. Compiler checks do not establish another platform's runtime or project visual acceptance.

## 2026.1.100-dev - 2026-11-03

### Fixed

- Construct native network buffer guards directly so Clang Thread Safety Analysis associates braced initialization with lock acquisition. Keep message IDs, payload operations, explicit unlock/relock and the original named or full-expression temporary lifetime.
- Declare the DNS lookup scoped lock directly for annotated libc++ builds. Use explicit `data_writer` locals in two AngelScript test helpers and refresh generated API source-line references after the formatter include correction.
- Use Engine `array` for Vulkan in-flight frame slots to avoid the GCC 13.3 compiler crash when constructing the aggregate renderer context. Preserve the slot count, default state and cyclic indexing. Complete braced initialization of the platform-specific null log path in native logging tests.
- Keep Clang's try-lock result association in synchronization tests through a separate assignment. Corrupt the updater rejection fixture in place so its pinned reader receives the altered bytes; atomic publication correctly preserves an existing reader's snapshot.

### Migration

- Baseline `9d838ea0ab99895e2063da56fa128e3a36258546` (`2026.1.99-dev`); target `2026.1.100-dev`. No API is added or removed, and no saved-data conversion is required. Buffer contents, message IDs, ownership and unwind behavior remain unchanged; the network protocol, `MigrationRule Version` `0.0.86`, Managed ABI `9` and resource schemas do not change.
- In native callers with braced factory-result guards, replace `auto output {connection->WriteMsg(message)};` with `ServerConnection::OutBufAccessor output {connection, message};`, `auto output {connection->WriteBuf()};` with `ServerConnection::OutBufAccessor output {connection, std::nullopt};`, and `auto input {connection->ReadBuf()};` with `ServerConnection::InBufAccessor input {connection};`. These existing constructors and factories remain available. Direct construction avoids Clang's unmatched-release diagnostic; do not suppress it. A reference receiver uses `make_ptr(&connection)`. Preserve temporary guards as temporaries at their existing full-expression boundary; see [local variables](../contributing/coding-contracts/local-variables.md#braced-initialization).
- Reconfigure and rebuild affected native applications, tests and custom extensions, regenerate metadata and bake one matching client/server resource set. Roll back executables and their matching resources together.

## 2026.1.99-dev - 2026-11-03

### Changed

- Remove the byte-size limit from documentation search indexes. Generate the complete English and Russian indexes without a capacity gate; retain document membership, token rules and search validation.

- Reconcile the published native-refactoring branch with master `ac37c9d217b314b3f3a1f567f67be535cfe15cac` (`2026.1.98-dev`). Keep sprite resource v3, independent per-direction timelines, FOFRM transforms/dependencies, configurable map coordinates, packaged client configuration and the Managed no-result event-fault behavior introduced by master.
- Deduce `checked_add/sub/mul/div` from equal operand types, align internal counts/dimensions/shared indices to signed fixed-width integers, and retain checked conversion at container, external and serialized boundaries. Check arithmetic before buffer mutation, allocation, drawing and division.
- Keep ordinary native records passive and move their operations to free functions; encapsulate behavior and lifetime owners in classes. Essentials, settings and `ExportValueType` retain their struct APIs. Clarify the upper public query block and meaningful `[[nodiscard]]` annotations, semantic spacing and synchronization descriptions. Initialize variable definitions with braces while preserving overload selection, container cardinality and types.

### Migration

- This is the `2026.1.98-dev` to `2026.1.99-dev` source integration step. Rebuild Server, Client, Mapper, Baker, tests and custom native extensions, regenerate metadata and rebake a matching resource set. The retained incoming v3 sprite/FOFRM/configuration changes require the migrations in versions 64–98 below when updating from the old feature checkout; do not combine old binaries or metadata with new resources. The integration adds no save conversion, property/identity renumbering, wire format, Managed ABI or resource schema beyond master's changes; `MigrationRule Version` remains `0.0.86` and Managed ABI remains `9`. Roll back the complete matching executable/resource set.
- Replace `checked_mul<int64_t>(a, b)` with `checked_mul(a, b)` after converting both operands to `int64_t`; apply the same rule to add/sub/div. Explicit arithmetic template arguments and mixed operand types fail deduction (MSVC C2672). A cast after an unchecked operation cannot repair overflow. Search custom native roots for `checked_(add|sub|mul|div)\s*<` and retain `numeric_cast` for differing numeric types. Integer overflow and non-finite floating results throw `OverflowException`; zero division throws `DivisionByZeroException`, including `Game.DivRem`. Finite underflow and valid units/results remain unchanged.
- Replace consuming `FileReader::GetStrNT/GetUInt8/GetInt8/GetBEUInt16/GetBEInt16/GetLEUInt16/GetLEInt16/GetBEUInt32/GetBEInt32/GetLEUInt32/GetLEInt32` calls with the corresponding `Read*` names. The old names no longer compile; reader advancement, bounds checks and returned byte interpretation remain unchanged. Retain unrelated information queries such as `GetCurDataSpan`.
- Rebuild consumers of sprite/import records and use signed `int32_t` for native quantities and shared indices; keep `Size`, `Offset`, `Motion`, typed per-frame `Duration` and per-direction frame arrays from sprite v3. Counts stay 1–65535, dimensions positive 16-bit, and a shared index must be nonnegative and reference an earlier frame. Whole sequence milliseconds use v3's uint32 range, with positive per-frame durations; the old v2 uint16 duration rejection and ART saturation no longer apply. Check wide pixel/byte products before allocation. Apply final wire limits and exact RGBA validation after FOFRM transformations: raw frames may acquire their canvas, motion and timing there, and a wide PNG may be resized into the output range. TGA unsigned wire dimensions retain their high bit correctly.
- Replace record member operations with their declared free-function counterparts and stop depending on newly private implementation fields; compile affected native consumers to find each old member use. Settings/value-type APIs, script-visible types and event signatures remain intact. Braced initialization must retain selected constructors: a vector/string count constructor is preserved explicitly when a direct list would select `initializer_list`, and JSON copies remain object copies. Existing `Get` queries retain `[[nodiscard]]`; consuming/mutating methods remain in the operation block.
- Validate `SafeArithmetics`, buffers, image import/resource/animation tests, ordinary and AngelScript native builds, generated contracts and documentation, then bake and exercise the affected project. Native Windows checks do not establish another platform or renderer's runtime acceptance.

## 2026.1.98-dev - 2026-11-02

### Fixed

- Recover a corrupted native updater payload within the current launch: a temporary file with a wrong size, hash or prefix is removed and requested once from offset zero, a valid prefix still resumes, and a refused removal or second failure aborts without promotion. Reject `///@ Enum <Name> <Entry> = -`.

### Migration

- Baseline `d6742fb78664773f64f09d497243db08106aed35` (`2026.1.97-dev`) to `2026.1.98-dev`: no conversion is required. The protocol, `MigrationRule Version` `0.0.86`, Managed ABI `9` and resource schemas are unchanged.

## 2026.1.97-dev - 2026-11-02

### Added

- `ClientConfigBaker`, derived from `ConfigBaker` in the same module, writes complete client settings to the existing `.fomain-client` outputs. A paired `Metadata` pack has no duplicate compact client outputs.

### Changed

- Remove the `OGL` package token. Windows client packages and server-staged runtime payloads no longer include `_OpenGL` binaries; `package.py` rejects every pack token absent from `BuildTools/PackageInterface.json`.
- Rename the application startup flag to `AppInitFlags::StandaloneClient`. It distinguishes the player-client application, including its runtime DLL, from client engines embedded in a server; window policy and startup behavior are unchanged.

### Fixed

- Verify multiple external source snapshots from the two repository checkouts using their pinned commits. Current HEAD and dirty files do not replace pinned content; unsupported repositories and missing commits or sources remain errors.
- Load the selected client or server settings from `Metadata` before application initialization; no new profile selector or configuration cache.

### Migration

- Base `efefc47f3ace19b4e45428a20c2a1b12fc7f7666` (`2026.1.96-dev`); update `2026.1.97-dev`.
- Native startup and early-hook callers must replace `AppInitFlags::ClientMode` with `AppInitFlags::StandaloneClient`. The flag retains bit `0x01`; there is no old-name alias or additional ABI/network change.
- Keep `InitApp(args, flags)`: all applications prefer a resource `.fomain-server`, then `.fomain-client` when the server config is absent.
- Use a shared `Metadata` pack with `Bakers=Metadata Config ClientConfig`, rebuild native roles, and rebake/repackage server and client resources together. Config outputs now live in `Baking/Metadata`; each archive retains its role metadata alongside the selected config. Retain the existing package `--config`: only its selected `.fomain-client` belongs in client resources and only its selected `.fomain-server` in server resources. Missing configs leave the startup bootstrap active; after updater synchronization a declared config is required. Multiple files of the preferred suffix fail loading. Ordinary `Bakers=Config` retains its outputs. No new config setting, sub-config selection or saved-data conversion is required.
- Remove `OGL` from package declarations and select OpenGL with `--Render.ForceOpenGL 1` or a local setting; packaging no longer patches per-binary settings into the embedded config. An installed `_OpenGL` client finds no staged runtime update and must be replaced by the regular client.
- Runtime compatibility advances from `0.0.85` to `0.0.86` for startup/configuration consumers. Host ABI and updater wire layout are unchanged. Preserve user preferences and CLI precedence; CLI and auto settings apply once. Builtin settings stay read-only. Changed downloaded client settings require a restart before gameplay; unchanged text proceeds directly.
- Validate matching embedded/resource sub-configs, false/zero/empty values, removed settings, precedence, first launch, changed-config restart and subsequent launch. Web/mobile acceptance must prove persistent writes and relaunch independently.

## 2026.1.96-dev - 2026-11-02

### Fixed

- Release a partially created Vulkan buffer and its allocated memory when memory-type selection, memory allocation or buffer binding fails. Leave caller output handles unchanged on failure and transfer ownership only after successful binding.

### Migration

- Baseline `1ab76a88f25c1ee9116275768e227896c5d21039` (`2026.1.95-dev`) to `2026.1.96-dev`: no project source, settings, saved-data or resource conversion is required. Rebuild Client, Mapper and other targets that include the Vulkan renderer. The successful allocation path, deferred destruction of completed resources, ABI, wire protocol, compatibility marker and resource schemas are unchanged. Normal version/metadata regeneration still applies when selecting the new Engine revision; keep clients, servers and resources on one matching revision.

## 2026.1.95-dev - 2026-11-01

### Fixed

- Update the CMake project-interface test to expect the 62 options declared by the current interface, including `FO_MAP_MAX_SIZE` and `FO_MAP_WIDE_COORDS`. Keep exact stage/helper counts and the declaration and baking-impact checks.
- Update the native-extension interface test to expect all 10 hooks, including the two existing map-view visibility hooks. Preserve role routing and rejection of incomplete role/path pairs.

### Migration

- Baseline `c1b3f7114d8c7ec7299ab936fe3c36ee20726dd1` (`2026.1.94-dev`) to `2026.1.95-dev`: no project source, settings, saved-data or resource conversion is required. These test corrections change no runtime contract, ABI, wire protocol, compatibility marker or resource schema. Run `cmake -P BuildTools/tests/validate_project_interface.cmake` and `cmake -P BuildTools/tests/validate_native_extension_interface.cmake` to verify the current interfaces. Normal version/metadata regeneration still applies when selecting the new Engine revision; keep clients, servers and resources on one matching revision.

## 2026.1.94-dev - 2026-11-01

### Fixed

- Use scoped mutex ownership for named simulation hold control so Clang can verify every acquisition and release. Preserve startup control, non-blocking control under a drained external lock, and `VerificationException` when that control is busy.
- Regenerate the ContentShowcase and PackagingMatrix configurations from the current Engine settings.
- Initialize the standalone web/database option test through the real CMake helpers and provide the map-size defaults required by the project-options stage. Restore canonical formatting in the Managed `mpos(string)` constructor.

- Reject an overflowing map/grid resize before changing map state; publish static-grid dimensions only with the replacement cells.

### Migration

- Baseline `27553fd71d553bb46c47d0c8e7de6b8e8e4301ca` (`2026.1.93-dev`) to `2026.1.94-dev`: no project source, setting, persisted-data or resource conversion is required. Rebuild every affected native role (Server, Client, Mapper, Baker and tests), because the grid template is shared. Simulation hold reasons, pause ownership, startup behavior, exception type and retry rules keep their existing meanings; a failed non-blocking acquisition leaves all holds unchanged. The example configuration defaults remain unchanged. The central `MigrationRule Version` marker, Managed ABI, wire protocol and resource schemas are unchanged by these fixes. All clients, servers and baked resources must still use the same configured Engine revision as required by the preceding map-coordinate update.

## 2026.1.93-dev - 2026-11-01

### Added

- Add the `FO_MAP_WIDE_COORDS` CMake option (baking, default `OFF`). When it is `ON`, `mpos` and `msize` components are signed 32-bit instead of signed 16-bit. Native code names the component type `mcoord_t`. Both `ExportValueType` layouts declare the field type `mcoord`; `codegen.py` resolves it to `int16` or `int32` from the `FO_MAP_WIDE_COORDS` engine define and hashes the resolved layouts into `FO_COMPATIBILITY_VERSION`. AngelScript registers the `mpos`/`msize` fields from that metadata layout, and generated Managed C# structs follow it (`short`/`int`).
- Add the `FO_MAP_MAX_SIZE` CMake option (baking, default `4000`) as the source of `GameSettings::MAX_MAP_SIZE`. It must be from `200` to `32767`, the `int16` coordinate range, or to `4194304` with wide coordinates. `4194304` is `GameSettings::MAP_SIZE_LIMIT`, the widest map side the client sprite draw-order key orders: the key holds a cell X in 22 bits and a screen row, at most twice a side, in 24 bits. Configure rejects a value outside the range with `FO_MAP_MAX_SIZE must be an integer from 200 to <limit> (<reason>)`, and static assertions in `Common.h` and `MapSprite.cpp` repeat the bounds; another assertion keeps pixel positions within half of the `int32` range for the configured hex size.
- Add the `wide-coords` CI job, which runs the `unit-tests` validator with `FO_MAP_WIDE_COORDS=ON`, and run `BuildTools/tests/test_codegen_value_type_layouts.py` in the `engine-update` job.

### Changed

- Generated Managed `mpos` and `msize` constructors take `int` arguments at either width. 16-bit fields are narrowed under the scripts' `CheckForOverflowUnderflow` arithmetic, so an out-of-range argument throws `OverflowException`; `mpos(string)` parses through the same constructor.
- Map area and per-map storage no longer overflow `int32` or a 32-bit `size_t`: `isize::square()` becomes `square<R>()`: the caller names the result type, and the area, multiplied as `int64_t` with `checked_mul`, converts to it with `numeric_cast<R>`, so `square<int64_t>()` keeps an area past the 32-bit range on every target and a narrower type rejects it. Allocation sites call `square<size_t>()`: static and chunked two-dimensional grids, the client hex-light buffer, the path-search block index (`checked_mul<int64_t>`), `Map.GetVisibleHexes` and the renderer readback buffers throw `OverflowException` for a size that `size_t` cannot hold instead of wrapping, and every two-dimensional grid constructor (`DynamicTwoDimensionalGrid`, `StaticTwoDimensionalGrid`, `ChunkedTwoDimensionalGrid`) is no longer `noexcept`: a negative size now throws instead of logging and leaving an empty grid. Native callers name the type they need. Cell indices derived from coordinates (grid cells and chunks, hex light, path-search blocks) are computed in `int64_t` and converted with `numeric_cast<size_t>`, so a coordinate range that a 32-bit `size_t` cannot index is detected instead of wrapping. The client hex-light buffer holds one entry per hex instead of three, of which only the first third was read. The path-goal deviation uses 64-bit arithmetic. The sprite draw-order key keeps 64 bits but is packed as `[group 6][primary 24][layer 4][sub-layer 8][secondary 22]` instead of `[8][24][8][8][16]`; the relative order of every key the engine produced before is unchanged.
- Server static-map loading and client `MapView` construction reject a map whose `Size` is not positive (`Map size must be positive`) or exceeds `GameSettings::MAX_MAP_SIZE` (`Map size exceeds the engine maximum`). Previously only Mapper resizing enforced the limit.

### Migration

- Baseline `50e1ddb1ea7405d9b52ef44ec338fa4d473e4cac` (`2026.1.92-dev`); this unpublished working change is `2026.1.93-dev`. Affected roles: native Server, Client, Mapper, Baker and unit tests, `codegen.py`, the AngelScript and Managed backends and the CMake project interface.
- Default builds keep 16-bit coordinates. Native layout, network message bytes, baked property data, database documents and resource schemas are unchanged. `FO_COMPATIBILITY_VERSION` still changes because the declared layout text is hashed: rebuild and deploy clients, servers and resources from the same revision; mixed old/new builds fail the compatibility check. The `MigrationRule Version` marker stays `0.0.85` and Managed ABI `9` is unchanged. No data conversion or `MigrationRule` is required, and rollback restores the complete matching baseline artifact set.
- Map size limit: a map larger than 4000 cells per side that was authored outside the Mapper used to load; it now stops server startup or client map loading with `Map size exceeds the engine maximum`. Detect it with `rg -n "^Size\s*=" --glob "*.fomap"` and compare both numbers with the limit. To keep such maps, add `SetOption(FO_MAP_MAX_SIZE <largest side>)` to the project `CMakeLists.txt` before `StartProjectGeneration()`, reconfigure, rebuild and rebake. A value outside the allowed range fails compilation with `FO_MAP_MAX_SIZE is out of range`, `FO_MAP_MAX_SIZE exceeds the sprite draw-order key range` or `FO_MAP_MAX_SIZE exceeds the int32 pixel range for this hex size`.
- Native code: `GameSettings::MAX_MAP_SIZE` keeps its name and default value. Use `mcoord_t` instead of `int16_t` for map coordinates and for loop counters over map dimensions, `numeric_cast<mcoord_t>` instead of `numeric_cast<int16_t>` when narrowing into `mpos`/`msize`, and `sizeof(mcoord_t) * 2` instead of a literal `4` for their size. Detect candidates with `rg -n "int16_t" SourceExt` (or the project's native source roots) near `mpos`, `msize`, `GetHex` and `GetSize`. Default builds keep compiling the old code; with `FO_MAP_WIDE_COORDS=ON` narrowing a component into `int16_t` is reported by the compiler.
- Native code: replace `size.square()` with `size.square<size_t>()` where the area sizes a container or buffer, and with `size.square<int64_t>()` where it is a value; inside a template on the size type write `size.template square<size_t>()`. The old call no longer compiles because the result type cannot be deduced (MSVC `C2783`, GCC/Clang "couldn't deduce template parameter"), and the conversion throws `OverflowException` for a negative area or one the named type cannot hold. Detect callers with `rg -n "\.square\(\)"`. Grid constructors (`DynamicTwoDimensionalGrid`, `StaticTwoDimensionalGrid`, `ChunkedTwoDimensionalGrid`) are no longer `noexcept` and throw for a negative size; construct them where an exception can propagate.
- Managed scripts: `new mpos((short)x, (short)y)` and `new msize((short)w, (short)h)` keep compiling with the same meaning; the casts are no longer required, and `new mpos(x, y)` with `int` arguments now compiles and throws `OverflowException` for a value the component type cannot hold. Reading a field into `int` works at both widths; storing it in `short` or passing it to a `short` parameter compiles only with 16-bit coordinates (`CS0266` otherwise). `mpos(string)` keeps throwing `FormatException` for non-numeric text and `OverflowException` for an out-of-range value.
- AngelScript scripts see `int16` or `int32` fields as selected; the `mpos(int x, int y)` constructor keeps its signature and range check. Use `int` locals for components to stay width-independent.
- Enabling wide coordinates: add `SetOption(FO_MAP_WIDE_COORDS ON)`, reconfigure, rebuild every native and Managed role and rebake all resources; the option is part of the baking configuration hash, so the Baker rebuilds the complete set. Network messages and baked property data grow by four bytes per position; per-hex grids do not grow. Database documents store coordinates as numbers and load unchanged. Switching back to 16-bit fails to load any stored coordinate above 32767, so keep the pre-switch database backup for rollback.
- Acceptance owners are `Map coordinates use the configured component width`, `MapManagerRejectsMapLargerThanEngineMaximum`, the generated-type checks in `Test_ManagedScriptBaker.cpp`, `test_codegen_value_type_layouts.py`, and the complete unit-test suite in both the ordinary `unit-tests` and the `wide-coords` CI jobs.

## 2026.1.92-dev - 2026-11-01

### Added

- Add the client-only `Critter.VisualOffset` (`ipos`, pixels): a mutable, unsynchronized, non-persistent offset that `CritterHexView::RefreshOffs` adds to the movement, extra and animation offsets of the critter's map sprite; the client refreshes the offsets from the property's post-setter. A client script can now draw a critter off its logical position, for example along a smooth flight curve over a hex path, without changing logical state. Zero draws exactly as before.

### Migration

- Base `680c444d1d54d5120e1cb87b080cbe14dd81a081` (`2026.1.91-dev`) to `2026.1.92-dev`: additive; no source/data conversion. Rebuild all native roles/tests and Baker, then rebake all metadata and managed roles together. The new Critter property is registered after `LightColor`, so the registry index of every Critter property declared after it, including all embedding-project Critter properties, advances by one; the manual compatibility marker advances from `0.0.84` to `0.0.85`, and mixed old/new executables and resources are refused. Existing scripts, prototypes, maps and saves are unaffected: the property is client-only, not persisted and not synchronized, defaults to zero and changes no rendering until a script sets it. Managed ABI `9` is unchanged. Roll back matching executables and resources together.

## 2026.1.91-dev - 2026-10-31

### Fixed

- Keep an event chain running after a Managed handler without a result faults. `Native.InvokeEvent` and the generated `AdaptInvoke` reported the fault and handed `StopChain` back for every handler, so `Entity::FireEvent` took a failed `void` or `Task` handler for a decision and skipped every lower-priority subscriber. On a client the first faulting `Game.OnStart` handler kept back the subscriber that connects to the server, and the player stayed on a black screen. A handler without an explicit result now returns `ContinueChain` after its fault is reported once; a handler that returns `EventResult` still ends the chain with `StopChain`. `Entity::FireEvent` reports a `StopChain` from a callback without an explicit result as a contract violation, and `ServerEngine::FireEvent` and `ServerEntity::FireEvent` delegate to it instead of repeating the loop. See [exception safety](../contributing/coding-contracts/exception-safety.md).

### Migration

- Base `56683c4737ebbb1386ae3365be49416ac1678432` (`2026.1.90-dev`) to `2026.1.91-dev`: no setting, data, resource or save conversion is required. Rebuild every native role and rebake the managed scripts, because the generated event adapters change. A Managed handler declared without a result can no longer refuse an event by faulting: its fault is reported once and the event result stays `ContinueChain`, so login, load and startup gates proceed. A handler that must be able to refuse returns `EventResult` or `Task<EventResult>`. A native C++ subscriber that returns `StopChain` must set `EventCallbackData::HasExplicitResult`; without it `Entity::FireEvent` reports a contract violation and still stops the chain. AngelScript handlers keep their behavior, because their exceptions still reach `Entity::FireEvent`. The central migration marker, Managed ABI, event frame layout and resource schemas are unchanged. Acceptance: run `EventChainStopsOnlyForCallbacksWithExplicitResult` and the ManagedScriptBaker event tests natively, then start a client whose `Game.OnStart` handler throws and check that the connecting subscriber still runs.

## 2026.1.90-dev - 2026-10-30

### Changed

- Make `ServerEngine::ValidateServerSnapshotState` a public static preflight. An embedder can apply the restore constructor's structural snapshot checks to a stored `ServerSnapshotState` before it stops a live session; the check reads no world and does not decide compatibility or content identity, which remain the caller's checks. `CreateSnapshot()` and snapshot restore keep calling the same validator.

### Fixed

- Permit named `HoldSimulation(reason)` / `ReleaseSimulationHold(reason)` from the same server's drained off-main external `Lock()`. Busy control under that lock throws `Simulation control is busy; retry after releasing the external lock` before any hold changes instead of waiting for a controller that may itself wait for the lock; outside callers still wait. Quiescence callbacks, the main worker's own `Lock()` and ordinary job/script contexts still refuse before mutex acquisition. `Unlock()` now verifies that the external lock belongs to the calling server, and the first hold under a matching external lock drains through it instead of locking again. See [calling contexts and busy retries](../explanation/runtime/server.md).
- Reject a requested sub config in a packaged build without an unconditional-throw loop, removing MSVC C4702 from `LoadAppSettings`; the first requested name is still reported.

### Migration

Base `f2a8756706384c0dfe5aa77cb03caf3a7ec04475` (`2026.1.89-dev`) to `2026.1.90-dev`: rebuild native roles and the unit-test target. No settings, data, resource or save conversion is required. Callers outside `ServerEngine` use `ServerEngine::ValidateServerSnapshotState(state)` and catch `ServerSnapshotException`; there was no earlier public spelling. A controller that held an external `Lock()` used to receive `Simulation control must be requested outside a server execution context` for named hold changes; it may now change holds under the lock, but must handle the busy exception by unlocking, then retrying or reconciling its own earlier mutations. Existing outside, startup and refused contexts keep their behavior. Network protocol, the `MigrationRule Version` compatibility marker `0.0.84`, Managed ABI `9`, updater generation and resource schema are unchanged; deploy and roll back matching native binaries together.

## 2026.1.89-dev - 2026-10-30

### Fixed

- Reject a non-handshake first application message as a protocol error without reporting an engine exception or affecting other connections.
- Qualify the integration test server helper so its call remains unambiguous in Unity builds. Check snippet corpus coverage without fixing the test to one documentation revision, and regenerate the snippet report for the current corpus.

### Migration

- Base `522d825ef32dfdcd3889ffdba664f9f0dfee5293` (`2026.1.88-dev`) to `2026.1.89-dev`: rebuild native server roles to apply the invalid-input handling change. Valid messages, project source, settings, data, saves, ABI, wire protocol and resource formats remain unchanged; no conversion or deployment pairing is required.

## 2026.1.88-dev - 2026-10-30

### Fixed

- Let a restarted server reopen its WebSocket port on POSIX while the previous process's closed connections still hold it in `TIME_WAIT`. `NetworkServer_WebSockets` now sets `SO_REUSEADDR` before `listen` on every platform except Windows, so a normal stop followed by a fast start no longer spends `ServerNetwork.ListenRetryTime` on `Address already in use (system:98)`. A live listener, with or without the option, still refuses the bind; Windows keeps its default because there the option would let a second process share a live port. Each `ServerEngine::StartConnectionServer` retry line now ends with the failure it follows. See [listener retries](../explanation/authority-and-networking/index.md#a-listener-that-cannot-bind-is-retried-before-the-startup-gives-up).

### Migration

- Base `e8eb12f279b70c73852bdc0fb1a24ae51b5927bc` (`2026.1.87-dev`) to `2026.1.88-dev`: no project source, setting, script, content or saved-data conversion is required: no API, setting, message or file format is added, removed or reinterpreted. Rebuild every native server role with the matching Engine revision. The retry log lines gain a trailing `: <reason>` suffix after the existing text, so match them by their prefix. The central migration marker stays `0.0.84`, Managed ABI `9` and every resource schema are unchanged, and the listener option is not part of the wire protocol, so deployment order and rollback need no pairing. A server built before this step leaves `TIME_WAIT` sockets without `SO_REUSEADDR` when it closes connections first, and one new listener with the option does not bypass them: the first restart over such a build may still wait for them to expire, and neither a different port nor an unbounded retry is a remedy. Acceptance: run the `NetworkServerWebSockets*` cases and `SecureChannelRunsOverWebSockets` natively on Linux as well as Windows, because the `TIME_WAIT` regression can fail only where the kernel reserves the port.

## 2026.1.87-dev - 2026-10-29

### Added

- Add the `Game.CreateItem(protoId, properties)` overload for `Dictionary<ItemProperty, any>`. It uses `SetValueAsAnyProps` to apply mutable overrides, including complex values, to a prototype copy before `OnItemInit` and `InitScript`. Immutable, disabled and virtual keys are rejected before item registration; an unknown prototype fails before creation.
- Expose `MapSpriteHolder.Elevation`, applied when attaching the client-local sprite independently of `Offset`.

### Fixed

- Remove the unpublished Common-property snapshot bypass. Initial item packets again use ordinary PublicSync/OwnerSync filtering and two visibility caches; immutable Common and NoSync values are excluded.
- Rebuild dynamic roof groups after coverage changes and preserve the selected hidden-roof hex. Clearing old groups reads absent chunked-map cells without allocating their storage.

### Migration

- Baseline `f116c907c192b1ca3e243d1538705c831a7dd362` (`2026.1.86-dev`); this unpublished working change is `2026.1.87-dev`. Existing integer-property `CreateItem` overloads and `StoreData(with_protected)` retain their semantics. Replace the unpublished `CreateItemWithInitialProperties` name with `Game.CreateItem(pid, new Dictionary<ItemProperty, any> { [ItemProperty.Offset] = "7 -11" })`; the old callable is removed. This overload enforces Mutable through the ordinary property setter: define immutable structure in the shared prototype. Keep ordinary mutable integer overrides on the existing integer overload. Native item initialization still resets ownership and placement fields; call `MoveItem` to place the returned item. Existing prefab/save-layout business transformations remain project-owned.
- `Entity::StoreData(with_protected)` and `Properties::StoreData(with_protected)` retain their ordinary signature and synchronization semantics. Drop the unpublished second inclusion argument and any reliance on unsynchronized Common transport. `PicMap`/`Offset` already have PublicSync; unsynchronized structure must match shared prototypes. The working compatibility gate advances from the published `0.0.83` to `0.0.84`; rebuild and deploy the matching artifact set rather than mixing earlier local experiments with this corrected build.
- Regenerate API models/references and metadata; rebuild native Baker, server, client, Mapper and tests, then rebake all affected script/resource roles and package the matching set. The new public field changes the private/native holder layout: do not mix old object files and new headers. Deploy matching binaries/resources together; old/new mixed artifacts must fail compatibility. Managed ABI `9` and database/resource schemas stay unchanged; no saved-data conversion is required for these additions. Rollback restores the complete matching baseline artifact set and the project's previous compatible snapshot/layout data when project migrations changed it.
- Retain the current `HasFactory`/`NativeRefTypeLifetime` implementation from published `.29` and later fixes: `new MapSpriteHolder()` uses the native factory, and drawing cleanup is `StopDraw()` followed by `Dispose()`. Do not restore public `__Factory`, `__AddRef`, `__Release` or the superseded temporary-wrapper constructor. This reconciliation adds no new ownership API.
- Acceptance owners are `ServerItemCreationAnyPropertiesRespectMutability` (mutable scalar/complex overrides, prototype and sibling isolation, immutable-input rejection before registration), `PropertiesSnapshotNeverTransmitsUnsyncedProperties` (public/owner filtering, immutable Common and NoSync exclusion, prototype-backed/full storage, cache alternation and invalidation), `PropertiesOverlayFiltersAndCopies`, `MapViewDynamicRoofGroupsFollowCoverageChanges`, Managed ref-type constructor/lifetime tests, and the embedding project's item-init, preview, migration and restore routes.

## 2026.1.86-dev - 2026-10-29

### Fixed

- Correct the migration record of the `Client.UserWritablePath` replacement in `Docs/contract-change-dispositions.json`. It told projects to supply `--UserWritablePath <path>`, a spelling `ResolveWritableRoot` never recognized: the early writable-root scan matches only the fully qualified `Common.UserWritablePath` option, so the unqualified flag was accepted as an unrelated custom setting and the process kept the portable working-directory layout. The record now names `--Common.UserWritablePath <path>`, as the configuration reference, the release operations guide and the client updater guide already did. No unqualified alias is added; the supported spellings, `*`, the installer marker and the portable fallback are unchanged. A documentation test now ties the supported spelling to `ResolveWritableRoot` and rejects the unqualified spelling in the English and Russian guides and in the ledger.

### Migration

Base `47f2e992cd0dbbb1c3bad0f8ba52140d50a0c8c4` (`2026.1.85-dev`) to `2026.1.86-dev`: documentation correction only. No source, settings, data or save conversion is required. Search launch scripts, service registrations, Android launchers and CI for the unqualified spelling with `rg -n --pcre2 '(?<![\w.])--?UserWritablePath\b'` and replace every hit with `--Common.UserWritablePath <path>` (or `-Common.UserWritablePath <path>`); `*` as the path still selects the per-user directory. A process that was started with the unqualified flag has been using the working-directory layout, so data it wrote there stays there: move it deliberately before the switch, otherwise the process starts on an empty writable root. Network protocol, the `MigrationRule Version` compatibility marker, Managed ABI, updater generation and resource schema are unchanged, so mixed deployments remain compatible and rollback restores the previous text only.

## 2026.1.85-dev - 2026-10-29

### Fixed

- Drop only the offending connection when a peer sends a malformed or truncated frame after the handshake or after login, instead of reporting it as an engine exception. `NotLoggedInPlayerJob()` and `PlayerJob()` now treat every `NetBufferException` (including `UnknownMessageException`) as a protocol fault of that peer: one warning with the remote host/port and the exception's message and context values, then a `ProtocolError` hard disconnect. In non-interactive and headless mode a reported exception requests application quit, so a single `Ping` frame with a missing sender clock used to stop the whole server; other connections and other exception types are unaffected, and the application exception policy is unchanged.
- Report the real read position, frame end and buffered end in `NetBufferException` context values. `NetInBuffer` and `NetOutBuffer` captured them after `ResetBuf()` had zeroed them, so `Invalid read length`, `Invalid shrink pos`, `Invalid discard length`, `Incoming network message extends past buffered data` and `Property data count exceeds remaining buffer` printed zeros.

### Migration

Base `843a470bb47c20cb7be609e40c461646dbfdab66` (`2026.1.84-dev`) to `2026.1.85-dev`: server-side handling of malformed peer frames and exception context values. Rebuild the server roles and the unit-test target; no client, source, settings, data, resource or save conversion is required, and no scripting API changes. A malformed `Ping` (or any other `NetBufferException` raised while a not-logged-in or logged-in player's input is read) no longer reaches the exception reporter, so log monitors that count `NetBufferException` console records for peer framing faults will instead see the `Invalid network data from host <host>:<port>: <message> (<context>)` warning (`Invalid handshake data` before the handshake completes); internal exceptions keep their reports. Detection: search server logs for those warnings; to prove the project does not depend on the old behavior, search custom monitors for the exception name. Network compatibility marker, runtime `0.0.82` and Managed ABI `9` remain unchanged; client and server builds of the same compatibility set interoperate in either order and roll back independently.

## 2026.1.84-dev - 2026-10-29

### Fixed

- Correct the BuildTools README for the current documentation pipeline. It named 20 generated contract models for `docs_description_translations.py`, which inventories the 19 models of `MODEL_PATHS`; it promised a later switch of the description catalog from `registered-translations-current` to `complete`, although the committed catalog already enforces `complete`; and it said that all generated JSON and Markdown is checked in, although the `llms` endpoints, shared manifest, navigation/search indexes and validation catalogs are ignored outputs that `docs_prepare.py` rebuilds, with the public root endpoints under `Workspace/Documentation/`. Both language editions now state the actual model count and separate the versioned contract models, references, images and translations from those build outputs. `test_docs_description_translations.py` compares the model count stated in both READMEs with `MODEL_PATHS`, and the Russian README carries the translation hash of the new English text. The strict localization check, which rejects any stale hash, is unchanged.

### Migration

Base `c80e173595deea1853b93d70304e2c1c6d729162` (`2026.1.83-dev`) to `2026.1.84-dev`: documentation and documentation-test correction only. No source, settings, data or save conversion is required and no rebuild or redeployment is needed. Network protocol, runtime `0.0.82`, Managed ABI `9`, updater generation and resource schema are unchanged, so mixed deployments remain compatible and rollback restores the previous text.

## 2026.1.83-dev - 2026-10-29

### Added

- Add separate `CheckViewMapCritterVisibilityHook` and `CheckViewMapItemVisibilityHook` native hooks with opaque nullable Entity context and view center. Initial and live dynamic-subject admission share the hooks; critter visibility modes are retained and sent. Projects define null policy; generated fallbacks allow all subjects within Engine lifetime/radius bounds. Add `Player.RefreshViewMapVisibility(map)` for policy changes without map reload. See [bounded views](../explanation/runtime/server.md#bounded-map-views).

### Migration

- This step follows `629ea6f569f7af460a41fc1d582dd948fdcc6a97` (`2026.1.82-dev`) in `2026.1.83-dev`. Update every `ViewMapArea(map, hex, radius)` call to `ViewMapArea(map, hex, radius, context)` on Managed C# and AngelScript; use null only when the project's hooks intend an unrestricted view. `ViewMap(map, hex)` remains the detached full-map entry and supplies null internally. Remove the unpublished `ViewMapAreaFilteredItems` / `RefreshViewMapItemFilter` integration: context-aware hooks and `RefreshViewMapVisibility` replace its property selector and ID lists, with no aliases. Native `Player::SetViewMap` / `Map::SetSpectatorArea` take `nptr<Entity>` context after radius. Cover the live context for opening and explicit refresh. Hooks must synchronously read covered state without mutations, callbacks, yielding or lock acquisition; deferred native dispatch owns missing independent cover and validates subscription identity.
- Rebuild all affected native roles, regenerate both scripting backends and bake matching server/client metadata and assemblies. Hook presence and changed API shape change the automatic runtime digest; the current change's central migration marker is `0.0.83`, Managed ABI remains `9`. No network message or resource schema changes. Mixed preceding binaries/resources are unsupported; rollback restores a matching set together. Context and subscriptions are runtime-only, so no persisted-data conversion is needed. Full-map subjects now pass the same hooks; projects that override them must explicitly choose null behavior.

## 2026.1.82-dev - 2026-10-28

### Fixed

- Regenerate the MinimalMultiplayer distribution config with the declared native `Baking.FilterResources = False` default. The generated example stays current with the settings source and retains its full-output packaging policy.

- Explicitly select the client/server integration fixture's server factory in the two new UDP regressions, avoiding ambiguous helper lookup when Unity batches include other server fixtures. Test names, assertions and runtime behavior remain unchanged.

- Bound the UDP updater resume fixture's client silence timeout within its polling window, so losing the best-effort disconnect datagram does not outlast the test. Production timeouts, polling bounds and all partial-file/resume assertions remain unchanged.

### Migration

Base `59deea3d01c8ca7d306c83e7c65967bcc57d0270` (`2026.1.81-dev`) to `2026.1.82-dev`: no project source, settings or save conversion is required. The example now explicitly records the existing native default; embedding projects retain their chosen resource-filtering policy. Check the generated example with `python Examples/MinimalMultiplayer/generate_config.py --check` and run `python BuildTools/tests/test_minimal_multiplayer_package.py`. Rebuild the native test target and run the complete `RunUnitTests` target in ordinary and Unity configurations, including both UDP regressions. Reconfigure, rebuild and rebake the example with its matching Engine revision before packaging; generated metadata carries the Engine version. Runtime `0.0.82`, Managed ABI `9` and resource-usage manifest `1` remain unchanged. Deploy and roll back matching configuration, binaries and bakes together.

## 2026.1.81-dev - 2026-10-28

### Fixed

- End an established UDP session as a lost connection when the transport fails after the server answered the handshake. `ClientConnection` used to keep treating that session as still connecting, so a UDP send error in the middle of a download or of play opened a new TCP connection over it; the server saw a second session, the game client raised "Cur player is already set", and the updater was rejected with "Update file list was already received" and ended as `Failed`. The UDP-to-TCP fallback now covers only the connection phase, from the UDP connect until the handshake answer. A later transport failure takes the ordinary disconnect route: the updater reports `ConnectionFailed`, keeps the confirmed bytes of its temporary file and resumes from them on the next launch. The updater's own once-per-session file-list check is unchanged.

### Migration

Base `fcac7eb0824ea23a67fa4e2bd8804d4e03fdda98` (`2026.1.80-dev`) to `2026.1.81-dev`: client-side connection behavior fix. No source, settings, data or save conversion is required. Rebuild and redeploy client roles; a client without the fix keeps working against a fixed server and the other way round. Network protocol, runtime `0.0.82`, Managed ABI `9`, updater generation and resource schema are unchanged, so mixed deployments remain compatible and rollback restores the previous behavior.

## 2026.1.80-dev - 2026-10-28

### Fixed

- Give the AngelScript attribute validator distinct translation-unit-local names for its preprocessor user-data slot and diagnostic helpers, allowing it to share a Unity batch with the backend and remote-call implementation. The slot value, script declaration text and source-location mapping retain their meanings.

- Give translation-unit-local AngelScript test helpers distinct names and explicitly select shared fixture owners in Unity batches. Keep test names, assertions and embedded script sources unchanged; give the advanced-operation test macros distinct names as well.

- Preserve the Windows SDK socket-header memory macros and their transitive expansions across macro cleanup, so late Asio includes compile in Unity batches.

### Migration

Base `28c84c5d9d21f5a33b2122977314383842dfe414` (`2026.1.79-dev`) to `2026.1.80-dev`: rebuild affected AngelScript native targets in both ordinary and Unity configurations. Run the complete `RunUnitTests` target in ordinary and Unity builds so both the full test source list and its resource-usage dependency exercise the matching backend. Rebuild Windows targets and compile the real SDK socket headers after Windows macro cleanup, including Unity builds with late Asio includes. No project source, settings, save or resource-schema conversion is required; the changes affect private C++ names and Windows header macro availability. Runtime `0.0.82` and Managed ABI `9` remain unchanged; deploy and roll back the matching native revision and build configuration together.

## 2026.1.79-dev - 2026-10-28

### Changed

- `Baking.FilterResources` defaults to `False`: package all available current
  outputs without root catalogs. `True` retains typed-root/dependency filtering.
  Both retain manifest/required-output validation and target/pack-role exclusions.

### Fixed

- Normalize WinAPI generator header fixtures before explicit CRLF conversion so continued-comment tests exercise valid LF and CRLF headers on either checkout line ending.

### Migration

- Base `a015f258b6e4cfe1c35e53f5439d7d6bf438276d` (`2026.1.78-dev`). Reconfigure,
  rebuild/rebake. Set `Baking.FilterResources = True` for the previous selection;
  omit it or use `False` for all outputs, removing filtering-only catalogs.
  FixedType uses `.foinfo`. No save conversion; manifest `1`, runtime `0.0.82`
  and Managed ABI `9` unchanged. Roll back matching config/binaries/bakes.
- Native `ResourceUsage::CreateManifest` now takes `filter_resources` after
  `build_hash, config_hash`, before callbacks; `true` preserves old selection.

## 2026.1.78-dev - 2026-10-28

### Fixed

- Preserve the FOFRM grammar and script-owned critter animation fragment IDs in the Russian image guide, restoring links from the changelog and sprite root motion guide.
- Record the published movement-clock compatibility transition from runtime `0.0.81` to `0.0.82` in the aggregate contract ledger, including coordinated rebuild, deployment and rollback requirements.

- Isolate Unity fixtures from inherited CI overrides, supply the web/database option fixture with the required valid batch size, update the reviewed snippet-corpus counts for the new build example, normalize the new test comment punctuation, and qualify the added Map visibility test helpers for Unity compilation.

- Exclude managed build-tool bin/obj output from the rendered documentation site and reject it in the artifact audit while retaining authored tool sources.

- Discover SDK macro definitions through continued lines, comments and C/C++ literals without admitting directive-like documentation or losing genuine commented-prefix directives. Preserve raw-string line pairs and numeric separators, and run the registry/header regressions in the Engine update CI job. Macro selection, allowlists and output formatting retain their existing contracts.

### Migration

Base `248465a278cadec22004b9c461c2f3be41659a5e` (`2026.1.77-dev`) to `2026.1.78-dev`: SDK-header discovery, CI regression-fixture and documentation corrections. Rebuild the generator and run its registry/header tests; regenerate the documentation site and AI delivery, then rerun the focused Unity, temporary-compatibility and snippet checks. Refresh any SDK inventory only against pinned metadata and SDK inputs, preserving the existing allowlist. No source, settings, data or save conversion is required. Runtime `0.0.82` and Managed ABI `9` remain unchanged; matching deployment and rollback sets remain compatible.

## 2026.1.77-dev - 2026-10-28

### Added

- Add server `Map.GetMovableHexesInSight(origin, radius)`; see the [query contract](../explanation/maps-and-movement.md#line-tracing).

### Migration

- Base `9f07d5b17eb54b0f3b6adceffabbefddaeb603e5` (`2026.1.76-dev`) → `2026.1.77-dev`. Additive API; existing values and saves are unchanged. Regenerate bindings/metadata, rebuild native roles and rebake matching resources. The inherited runtime `0.0.82` and Managed ABI `9` remain; adopt/roll back binaries, assemblies and resources together.

## 2026.1.76-dev - 2026-10-28

### Added

- Add registry-backed generation of `Source/Essentials/WinApiUndef.inc` through `BuildTools/WinApiUndefGenerator/WinApiUndefGenerator.Cli.csproj`. The generator reads the official `Windows.Win32.winmd` and installed SDK headers, adds only actual macro aliases with PInvoke evidence or a generic A/W alias, preserves macro-only entries and the compile-proven allowlist, and removes allowlisted active `#undef` lines. Repeated generation is byte-identical. Pin the metadata package version and record its hash.
- Add a dedicated `unity` job to `validate.yml` for independent validation of CMake Unity compilation. The job sets `FO_UNITY_BUILD=ON` and `FO_UNITY_BUILD_BATCH_SIZE=32`, runs the Unity configure/build fixtures, and then runs the ordinary `unit-tests` validator. It runs for `all` and can be selected manually with `job: unity`. The existing `unit-tests` job retains independent translation units, and bundled third-party targets remain excluded from Unity compilation.
- Add opt-in CMake Unity builds for first-party core libraries and applications. `FO_UNITY_BUILD=ON` selects `BATCH` mode; `FO_UNITY_BUILD_BATCH_SIZE` defaults to `32` and accepts only positive decimal integers. Ordinary independent translation units remain the default, and bundled third-party targets are not combined. Resolve duplicate internal identifiers and cross-source macro leakage in their owning sources rather than excluding whole subsystems.

### Migration

- Base `6946ad2d1dc7b39487206d2015d1e24f63dea882` (`2026.1.75-dev`) to `2026.1.76-dev`: reconfigure affected build directories. Existing configurations retain `FO_UNITY_BUILD=OFF`; to opt in, configure with `-DFO_UNITY_BUILD=ON` and optionally a positive `-DFO_UNITY_BUILD_BATCH_SIZE=<N>`, then rebuild affected targets. Use the generator when maintaining the Win32 macro inventory, review the generated file and run both Unity and ordinary Windows builds. No callable API, persisted data, resource schema, runtime compatibility marker, Managed ABI or baking configuration hash changes are introduced; no source, saved-data or runtime migration is required. Rollback restores the preceding Engine revision, generated inventory inputs, CI and build configuration together.

## 2026.1.75-dev - 2026-10-27

### Fixed

- Derive runtime-owned settings from native `SettingNames` constants in all three example configuration generators. The native lexical masker excludes comments and literals, so generated defaults no longer assign values supplied by runtime initialization.
- Keep unloaded Mapper test maps alive through terminal inspector, undo and redo assertions, avoiding reads through destroyed map references.
- Add `ScriptExceptions.OpenCaptureScope()` for deliberate failure-injection tests. Captured reports retain their original text and every enclosing/global exception count while avoiding native error notification and unattended application shutdown. Capture follows the logical async flow and ends on disposal; unrelated flows and deferred Task faults keep ordinary native reporting.
- Check the shared service-start flag in registration/documentation regressions and normalize source-comment punctuation and regression-test layout without changing the affected executable code.

### Migration

Base `56287b1974adcedd3d0a3ec641e9a9eb49ff5247` (`2026.1.74-dev`) to `2026.1.75-dev`: regenerate each example with its `generate_config.py`, then run `--check`. Existing callers require no source or saved-data conversion; harnesses may explicitly capture deliberate reported failures with the new CoreScripts helper and must retain exact exception assertions and acknowledgements. Rebuild native roles and rebake managed scripts/resources as a matching deployment set. Runtime `0.0.82`, Managed ABI `9`, existing APIs and data formats remain unchanged from this base; roll back matching binaries and resources together.

## 2026.1.74-dev - 2026-10-27

### Fixed

- Stamp movement packets with monotonic send time instead of frame time, preventing false catch-up that made NPCs teleport to route endpoints.
- Remove the full-context AI documentation byte limit so complete changelogs and owning guides remain available without abbreviation.

### Migration

Base `497af3a8d718fd7cd9074ac278a0021411c63bb6` (`2026.1.73-dev`) to `2026.1.74-dev`: rebuild native roles/tests and regenerate documentation outputs; no source/data conversion. The generated documentation manifest no longer publishes `full_context.max_bytes`; consumers must not require it. Native/script APIs and data layouts are unchanged; runtime advances from `0.0.81` to `0.0.82`, while Managed ABI `9` stays unchanged. Deploy matching artifacts.

## 2026.1.73-dev - 2026-10-26

### Migration

Base `00c3c4cf5207ec7080179e4c9d455221ff1149d4` (`2026.1.72-dev`) to `2026.1.73-dev`: comment-only change; no migration is required.

## 2026.1.72-dev - 2026-10-26

### Fixed

- Fix full-range synctime getters; repair test bytecode/lifetime/service assertions.

### Migration

- Base `3cc3a490b8f5700a6370a4192f526bcaa1d04ab1` (`2026.1.71-dev`). Rebuild/rebake; no source/data conversion. Units, APIs, formats, runtime `0.0.81` and Managed ABI `9` unchanged. Roll back matching artifacts.

## 2026.1.71-dev - 2026-10-26

### Fixed

- Fix libc++ noexcept checks, local types, search focus/selection and backup links; refresh example defaults.

### Migration

- Base `4dc5c55f59240f45e0e2d9f9f2564261b3ffa471` (`2026.1.70-dev`). APIs/settings/values/formats, runtime `0.0.81` and Managed ABI `9` unchanged; no conversion. Rebuild/regenerate docs; rollback matching artifacts.

## 2026.1.70-dev - 2026-10-26

### Fixed

- Correct square camera shifts, typed `ScriptFunc` handle storage/cleanup and project Git build-hash dependencies, including packed refs/worktrees. Snapshot fixtures use runtime metadata; retain upstream isolation and shutdown checks.

### Migration

- Base `fa15b0b7c57535af600b4212e39e2c20fa2abe4d` (`2026.1.69-dev`) → `2026.1.70-dev`: reconfigure, rebuild native/extensions and rebake. No source/save conversion: borrowed results, cover, coordinates and compiled Baker identity retain meaning. Runtime `0.0.81`, Managed ABI `9`, persisted formats and RPC wire arguments are unchanged.

## 2026.1.69-dev - 2026-10-26

### Migration

Base `6cff188c9b644732ab4e330c47a6cbdf739fcbcc` (`2026.1.68-dev`) to `2026.1.69-dev`: integrate FOFRM/resources/time. Runtime compatibility becomes `0.0.81`; Managed ABI remains `9`. Rebuild/rebake all roles and deploy matching artifacts. Saved values/network units keep meaning.

- Image import frames replace Width/Height with `isize32 Size` and NextX/NextY with `ipos32 Motion`. Placement remains `Offset`: BAM signed centers and SPR bbox/center anchors, including shared frames, are placement; FRM/ART deltas remain motion. FOFRM Move/FrameMoves become Motion/FrameMotions; obsolete keys fail before dependency resolution. Checked narrowing and SpriteResource v3 layout remain.
- Native sprite renames: GetCurSpr → GetCurrentSprite, GetSpr → GetSprite, GetDir → GetDirection, GetDirCount → GetDirectionCount, GetStateAnim/GetActionAnim → GetStateAnimation/GetActionAnimation, GetSprOffset(frame) → GetSpriteOffset(frame), RefreshParams → RefreshParameters, Sprite::SetDir and overrides → SetDirection. Update callers; GetCurrentDirection and entity/model direction APIs keep their names. Motion uses GetSpriteMotion().
- `SpriteSheet.GetWholeTicks` → `GetDuration`; image DurationMs/GetDurationMs → Duration/GetDuration (`timespan`). Model/particle intervals, MovingContext intervals/look-ahead, FogLayer.TransitionDuration and UDP retry options are typed. Ozz/backend/GPU seconds and bake-report JSON milliseconds remain boundary conversions. Delay accepts timespan; float conversions retain fractions and AS constructors check overflow.
- Replace integer FogLayer.TransitionDuration and numeric MovingContext.EvaluateProjectedHex arguments: C# `new timespan(150, 2)` / `new timespan(100, 2)`, AS `timespan(150, 2)` / `timespan(100, 2)`. MovingContext.GetElapsedTime/GetWholeTime return timespan; use it directly or `nanoseconds / 1_000_000.0` (native `to_ms<float64_t>()`) for fractional milliseconds. `milliseconds` truncates fractions. Old numeric callers fail type checking; no saved-data conversion is needed.
- Preserve shared cropped anchors in logical canvas coordinates across reference chains. Explicit zero-duration native/script sequences retain manual frame selection; file timelines stay positive. Sub-ms moving-item updates and double-precision model-cycle wrapping preserve motion and frozen endpoint poses. Interval constants retain their values/units; dependency collectors precede baker entrypoints.
- Remove TextureAnimation and native texture playback; multi-frame model textures fail validation. Static Texture/Parent, FOFRM Size and full-canvas UVs remain. Force-rebake LFMODINF schema 5; LFMODMSH/LFOZZRIG stay unchanged.
- Full bake retains unused art; Resources.usage.json selects typed Resource roots, required outputs and runtime dependencies. Packaging rejects absent/mismatched manifests. Mark resource properties Resource; force-include script/GUI/config/opaque paths through FixedType resource arrays, not constructors. Bake before packaging.

### FOFRM and resource migration

- Use PascalCase keys and sections, `Key = Value`, and one-space continuations (no final slash). Ordering/spacing otherwise remain accepted. Move direction 0 into root, resolving field conflicts; use `[HexDir 1]`..`[HexDir 5]` or `[SquareDir 1]`..`[SquareDir 7]` for the active geometry. Map legacy degree order hex 30/90/150/210/270/330 or square 45/90/135/180/225/270/315/0 to indexes 0..N-1. Old Dir/named zero fail before source resolution; no fallback.
- Rename fps → Fps; Alias → Source, remove Effect. Replace offs_x/offs_y and OffsetX/OffsetY with `Offset = X Y`, preserving carry. Replace frm/Frm/frm_N/Frm_N with exclusive nonempty Frame/Frames; remove Count, retaining active references/repeats/order. Frame is one full path; quote spaces in Frames. Legacy refusals use FO_TEMPORARY_COMPAT(FofrmLegacyDescriptor, "2026-12-31"); Alias/Effect refusals also expire 2026-12-31.
- Replace NextX_N/NextY_N with FrameOffsets: one signed-int32 X Y pair per active reference before flattening, missing pairs zero. Empty, malformed, out-of-range, wrong-count or reference-free lists fail. Add Offset and child frame offsets once without accumulation or changing imported deltas; discard child sequence placement, retain Offset carry. Int32 placement overflow fails. Size/FrameSizes resamples W H in 1..65535 while offsets stay literal pixels.
- Source inherits full collections. Frame/Frames defaults to 10 fps. Duration/FrameDurations are positive ms; local timing overrides root, direction switches retain phase across unequal timelines. Named-direction Fps/Fps0 fail; legacy clocks normalize zero to 10 fps and positive sub-ms to 1 ms. Existing Color/Encoded/Bilinear bytes stay unchanged; [Composition/filter grammar](../how-to/content/image-format.md#fofrm-grammar).
- FOFRM roots suppress transitive inputs across filtered packs/overlays. Replace direct game/model/UI/script references to consumed images/intermediate FOFRM with root wrappers; mount inputs explicitly. Output filters retain dependencies; NewName loaders declare ResolveOutput. Missing/cyclic chains or >64 FOFRM nodes fail before conversion. Fingerprints refresh dependents/SpriteInfo after same-stat edits, including on-demand bake; removing the last reference restores standalone output. Private `.baker-cache/Image/` snapshots never ship.
- Full image rebake is required for Sprite v3/SpriteInfo2. Shared pixels retain independent timing/offsets/motion. Terminal ConfigFile continuation has identical EOF/final-newline behavior; consumers validate empty values.

## 2026.1.68-dev - 2026-10-26

### Fixed

- Windows service registration writes the same `server-service-start` option that the service entry point consumes. Existing registrations using the previously unrecognized `--server-service` suffix require an administrator to update their startup command or recreate the registration with the updated utility.

- Native named command-line consumers share `CommandLineArgs` parsing, including
  runtime-host paths, config/sub-config selection, writable roots, fork and
  Windows-service flags. `GetSettings()` preserves repeated entries in order;
  `GetSettingValue(name, std::nullopt)` selects the last explicit value. Early
  reads now trim option names consistently with ordinary settings application.
  Builtin names use `SettingNames` constants generated from `Settings.inc` in
  `Common.h`; command-line-only names remain in `CommandLineSettings`. Native
  callers must replace `CommandLineSettings::CommonNonInteractive`,
  `CommonUserWritablePath` and `ClientForceEmbeddedRuntime` with their
  `SettingNames` equivalents. Setting constant identifiers use `Group_Name`,
  for example `SettingNames::Common_NonInteractive`; update native references
  from the concatenated `GroupName` spelling. Dotted config keys and their
  values are unchanged.

- Headless applications always report non-interactive mode and log errors before
  requesting failed shutdown, including when `Common.NonInteractive` is false.
  `IsNonInteractiveMode()` is available through `Application.h`; error-message
  handling belongs to the graphical and headless application implementations.

- Early reads of `Common.NonInteractive` and `Client.ForceEmbeddedRuntime` use
  the shared `CommandLineArgs::GetSettingValue` lookup, preserving the last
  occurrence, implicit flag value and each caller's value interpretation.

- `Common.NonInteractive` prevents system error dialogs from blocking unattended
  runs. Errors retain their log and traceback and take the failed `Exit` path,
  including direct messages and failures before application creation.

### Documentation

- Retain the reviewed complete AI documentation bundle limit and whole-document membership from ADR-0003; regenerate delivery after integrating the CLI/error-policy guidance.

### Migration

- Automated launchers of graphical apps should pass `--Common.NonInteractive True`
  before starting the process. Headless apps need no flag. The setting default remains `False`; embedding
  projects may enable it in their startup hook for agent-controlled sessions.
  No network, save-data or script-call conversion is required.

- Base `5c32423c1f05f1c42aaa81b02497f4fec79afca7` (`2026.1.67-dev`) -> `2026.1.68-dev`. Rebuild native applications and regenerate API/metadata and baked resources together before deployment. Existing settings keep their values and defaults; `Common.NonInteractive` is a new readonly boolean with a `False` default. No stored-data conversion is needed; wire `0.0.80`, Managed ABI `9`, resource formats and the client-host ABI are unchanged. Rollback restores the matching preceding binaries and resources.
- Native startup code uses `CommandLineArgs::GetSettingValue(name, implicit_value)` and ordered `GetSettings(name)` with shared `CommandLineSettings` names. Views borrow argv storage; callers keep the owner alive. The scalar default is `"1"`; `std::nullopt` skips valueless occurrences. Explicit empty values and negative numbers remain values. Config/sub-config requests still require a value on every occurrence, append/sub-config order and the first valid writable root are preserved. No existing script call is removed or renamed; projects adopting the helpers rebuild against the current headers. Automated graphical launchers pass the non-interactive flag before process creation; a config/startup hook takes effect only after settings load. The log/error-trace/failed-quit path replaces system error dialogs in this mode. Ordinary graphical launches keep their modal error handling; headless applications always use the non-interactive path.

## 2026.1.67-dev - 2026-10-26

### Added

- Monitor unfinished inbound server RPCs and complete queued input frames with an independent watchdog. `ServerNetwork.RemoteCallWarningTimeMs` defaults to `1000`, `RemoteCallDisconnectTimeMs` to `30000`, `RemoteCallWarningIntervalMs` to `10000`, and `MaxPendingRemoteCalls` to `256`. Zero independently disables an age reaction or admission ceiling; negative settings fail startup. Diagnostics include call identity/counts and queue readiness without arguments.

### Changed

- RPCs share the script backend's completion ownership with awaited time events. Managed registration exposes direct `Task` delegates, including `Task<T>` normalized to a declared `Task`, while preserving void wire results and synchronous Action adapters. Detached RPC completion may finish without the script pump; timer completion retains its script context. Teardown closes background completion entry before releasing backend state. Cancellation releases accounting without becoming a script fault.

### Migration

- Base `f29635c8dce0c3c4b39c30fd6d31ab0059f568db` (`2026.1.66-dev`) → `2026.1.67-dev`. Advance runtime compatibility marker `0.0.79` → `0.0.80`; rebuild native applications/extensions and rebake all script roles with matching CoreScripts. Native `BaseEngine::RemoteCallHandler` receives a fourth `shared_ptr<ScriptCallCompletion>` argument: retain it through deferred native handlers and release it on completion/abandonment. Ordinary synchronous native handlers may ignore it. Backend integrations use `FuncCallData::Completion`; only detached callbacks may opt into `CompletionOnAnyThread`. Old three-argument handler assignments fail native compilation; no compatibility shim is supplied.
- Review the opt-out settings above for legitimate long-running handlers. Disconnect closes the transport with additive `DisconnectReason::RpcRuntimeLimit = 11`; it does not cancel arbitrary Tasks, preempt code or roll back game effects. Existing reason IDs `0..10`, RPC wire arguments, persisted values, Managed generator ABI `9` and resource formats retain meaning. No saved-data conversion is required. Deploy matching binaries/resources together; mixed artifacts are refused by compatibility identity. Rollback restores the preceding matching binaries/resources and configuration together.

## 2026.1.66-dev - 2026-10-26

### Fixed

- Accept double-quoted legacy source identifiers with whitespace in `MigrationRule` for `Rename`, `Transform`, and `Remove`. Bare multiword sources, empty arguments, unclosed quotes, and replacements containing whitespace are rejected. The shared tokenizer for other metadata tags is unchanged.

### Changed

- Reject whitespace in authored prototype IDs after `$Name`/file-stem resolution and before migration resolution, hashing, or duplicate detection. Slash and dollar remain reserved for nested-section addressing.

### Migration

- Rename any authored prototype ID containing whitespace and retain the retired name only as a double-quoted source, for example `///@ MigrationRule Proto Modifier Rename "Local knowledge" LocalKnowledge`. Update native and Python migration readers together, regenerate metadata, and rebake matching resources. Existing persisted IDs remain loadable through these rules; no runtime compatibility-marker or Managed ABI change is required.

## 2026.1.65-dev - 2026-10-26

### Added

- Add native simulation pause with independent manual, named and startup ownership. Gameplay timer/movement jobs and frame-driven script processing stop while connection/player/service jobs remain responsive. Full quiescence preserves an existing pause and rejects reentrant control before taking its mutex. Expose authoritative session lifecycle state in native queries and health output.
- Capture named time events and persistent-world movement in snapshot format `4`, including issued timer ids, concrete callback signatures, remaining delays, map identity, progress and movement leases. Restore their execution on the new process clock without replaying movement-start events. Reject unsupported owners, delegate callbacks and unfinished Managed work; allow native projects to report additional counted eligibility issues.
- Preserve typed worker deadlines for submission, wake and pending reruns during a hold; validate a complete hold request before changing scheduler state. Reserve issued timer ids before startup callbacks and refuse id exhaustion instead of wrapping to zero.

### Migration

- Upgrade from `2026.1.64-dev` by rebuilding native roles and regenerating/baking matching server/client resources and Managed assemblies. The compatibility marker advances from `78` to `79`; the Managed ABI remains `9`. Keep matching binaries, assemblies and resources together on upgrade and rollback.
- Native snapshot consumers must parse and populate format `4`, including `LastTimeEventId`, named `TimeEvents` and leased `CritterMovements`. Format `1` and donor formats `2`/`3` are rejected: explicitly convert their project containers with matching world data, or recapture using matching resources. The Engine provides state/bytes rather than a container parser. Failed restore sessions must be destroyed.
- Snapshot owners must be reachable by ordinary persistent-world restore; detached/transient owners and attached movement block capture. Projects must avoid recreating captured timers in initialization callbacks and register eligibility checks for their own runtime-only state. Pause is a native embedding facility and is not enabled as a gameplay policy. Startup time is frozen through init/restore/start callbacks; durable named holds must be reapplied explicitly by the embedding controller. Existing settings, script method/event ids and persisted property values retain their meaning.

## 2026.1.64-dev - 2026-10-26

### Fixed

- Keep persistent server-entity holder ID lists unchanged in storage when critter restoration fails. Runtime pruning of the partial graph still occurs, but retrying the load retains the original durable references and error; restoring a missing child document recovers the complete graph. Successful pre-load changes and explicit migrations continue to persist normally.

### Migration

- Base `17b4dab02495de2f2877e552d7811dd48951fc41` (`2026.1.63-dev`) → `2026.1.64-dev`. No project data migration is required: public APIs, persisted schemas, resource formats, runtime compatibility `0.0.78` and Managed ABI `9` are unchanged. Existing low-level runtime pruning semantics are preserved; only failed top-level restoration stops saving the partial lists. Rebuild affected server roles and native tests, and deploy server/client resources from one matching bake. Rollback restores the preceding matching binaries and resources together.

## 2026.1.63-dev - 2026-10-25

### Fixed

- Allow CMake projects to omit `FO_APP_ICON`. An empty value now produces no icon resource instead of failing configuration with `FO_APP_ICON not specified`; explicit icon paths retain their existing generated resource.

### Migration

- Base `4588149fa4e4493ed6dddfea0a2fdf65d17c1f3e` (`2026.1.62-dev`) to `2026.1.63-dev`. This is a configuration-only expansion, not a runtime, network, persisted-data or ABI change. Runtime compatibility remains `0.0.78`, Managed ABI `9`, and the sprite container version is unchanged. No saved-data conversion is required. Rollback restores the preceding CMake sources and generated references together.
- Projects that already set `FO_APP_ICON` need no source or content migration: reconfigure and rebuild normally, preserving the same absolute icon path and `101 ICON` resource. Icon-free example and validation projects now configure successfully and receive an empty `.rc` file rather than `101 ICON ""`. Search declarations with `rg -n "FO_APP_ICON" <project-cmake-and-interface-paths>`; the previous failure was the configure-time diagnostic `FO_APP_ICON not specified`. Do not substitute another project's icon or restore a deleted asset merely to satisfy the old requirement.
- Regenerate the CMake model and reference pages with `python BuildTools/docs_cmake.py --write`, then run the focused configuration and documentation tests and the aggregate contract diff. `test_actual_scaffold_configures_without_app_icon` exercises the real validation-project configure and checks that no icon resource is emitted. Existing nonempty icon configurations require the same build/package checks as before. No runtime compatibility marker, network protocol, persisted property, resource schema or updater identity changes.

## 2026.1.62-dev - 2026-10-24

### Fixed

- Keep an executing time event registered but paused across managed await and AngelScript Yield. Apply callback-context changes and calculate the repeat deadline only after final script completion; cancellation and owner cleanup prevent late resurrection. Preserve the existing failure policy: explicit context `Repeat` survives a failed callback, `Stop` wins, and failure without explicit rearming removes the event.

### Changed

- Add `bool excludeExecuting = false` to all `Game`/entity `CountTimeEvent` overloads (callback and ID) on Managed and AngelScript. Default counts include all matching registered records; `true` excludes callbacks executing or suspended in `await`/`Yield`, through finalization. Modification and cancellation still address the registered record.

### Migration

- Native custom dispatchers use `TimeEventManager::FireAndAdvance(entity, event_id)` instead of the removed `FiredTimeEvent` result and the separate public `FireTimeEvent` / `PostFireTimeEvent` pair. The manager owns suspended execution and finalization; callers retain the owner cover and resubmit the returned optional delay. Keep dispatcher schedule/cancel hooks installed until all continuation producers have stopped. Search custom native sources for `FiredTimeEvent`, `FireTimeEvent`, and `PostFireTimeEvent`; old direct calls fail C++ compilation.

- Timer callback signatures, IDs, units, default intervals and saved-data formats are unchanged. This corrects premature completion: review code that depended on overlapping repeats or early removal of one-shot callbacks. Rebuild all affected native roles, regenerate managed assemblies and rebake matching resources together. No saved-data conversion is required. Runtime compatibility advances from `0.0.77` to `0.0.78` for the native/managed completion bridge; Managed ABI remains `9`. Mixed old/new binaries or resources are unsupported. Base: `af0770a5ef98ef31fa57c448f27ed4ce3fa86ee4` (`2026.1.61-dev`); this step is `2026.1.62-dev`.

- Audit every `CountTimeEvent` use (`rg -n "CountTimeEvent" <script-and-native-source-dirs>`). Singleton guards, active status queries and completion waits retain the default inclusive count. A one-shot remains registered until terminal completion, so snapshot coalescing must explicitly exclude execution: Managed `owner.CountTimeEvent(Callback, excludeExecuting: true)` or `Game.CountTimeEvent(id, excludeExecuting: true)`; AngelScript `owner.CountTimeEvent(Callback, true)` or `Game.CountTimeEvent(id, true)`; native `manager.CountTimeEvent(entity, func_name, id, true)`. This allows one independently queued one-shot alongside an executing snapshot. The old scheduler retained recurring records but removed one-shots when the initial call returned; neither boolean alone reproduces that mixed lifetime policy. Existing arguments, IDs and units retain their meaning. Regenerate both backends and compile Server/Client/Mapper before baking.

## 2026.1.61-dev - 2026-10-24

### Fixed

- Preserve fractional milliseconds when advancing moving item sprites, avoiding cumulative motion loss on high-refresh clients.

### Changed

- Withdraw the client/mapper `Map.BlockHex(mpos hex, bool full)` and `Map.UnblockHex(mpos hex)` proposed in PR #227. Server manual blocks are not replicated to clients, so independent local flags cannot provide consistent pathfinding and lead to repeated authoritative movement corrections. Remove the local flags, native setter and their tests instead of exposing an incomplete mechanism.

### Migration

- Base `57424cb5d2ac132b1fa8ba83e353d07cb6ca75e0` (`2026.1.60-dev`) to `2026.1.61-dev`. The published master API is unchanged; the withdrawal affects only users of earlier PR #227 heads `9c8237b0520041e3de78d878829c25c59ed5e030` and `6f31a6404207310332a39703ef784f26b054e644`. Remove client/mapper calls to `Map.BlockHex` and `Map.UnblockHex` in AngelScript/managed sources, and native uses of `MapView::SetHexManualBlock` or its `Field::ManualBlock` / `ManualBlockFull` flags. No replacement client API is provided: a future server-driven mechanism must synchronize initial state and updates before it can be exposed. The existing server methods retain their behavior and are not substitutes for client calls.
- Detect affected sources with `rg -n 'BlockHex|UnblockHex|SetHexManualBlock|ManualBlockFull' <project-source-dirs>` and review each side: client/mapper script calls fail compilation against regenerated bindings; native uses fail compilation because the declarations are absent. Regenerate metadata, rebuild affected binaries and rebake matching client/mapper resources together. Ordinary item/map obstacles and their property synchronization are unchanged. No persisted-data or resource-format conversion is required; the runtime marker remains `0.0.77`, Managed ABI `9` and sprite container v2 are unchanged. Roll back binaries and baked resources together; earlier PR builds reintroduce the unsynchronized API.

## 2026.1.60-dev - 2026-10-23

### Added

- Add the `Game.LoadCritter(crId, forPlayer, map)` overload on both scripting backends. Restore a player-controllable critter or NPC directly onto its stored map/hex/direction, preserving preload/init/load ordering, inventory, duplicate rejection and recoverable records on a failed detached load. The existing two-argument overload keeps global-map behavior; both overloads now declare their existing return-cover guarantee with `FO_PROVIDES_COVER`. Preliminary stored-field lookup uses `Game.DbGetRecord`. Local restoration emits `OnMapCritterIn` before init; initial visibility follows init so its subscriptions receive the first appearances. A callback that relocates the restored critter makes the local restore throw while preserving its valid side effects. Item-visibility fan-out stops when its observer is destroyed or leaves the map.
- Add native `ServerEngine::OnPlayerPreLogin` admission before every registration/reconnect route, and `OnPlayerPreProcess` before each complete logged-in message. Pre-login refusal or an invalidated candidate stops login before mutation; per-message refusal, destruction, disconnection or connection replacement stops dispatch; no admission policy is installed without subscribers.
- Add opt-in `ClientNetwork.RequireInterthreadTransport` (default `false`): require an in-process listener and fail immediately if it is missing, preserving the existing transport path when disabled.
- Cover host/interthread and dedicated/TCP with two clients sharing one gameplay worker: all 64 world requests must reach their handlers without lost updates.

### Migration

- Upgrade from `2026.1.59-dev` to this version by rebuilding native roles and regenerating/baking both server and client script resources with the same Engine revision. The central compatibility marker advances from `76` to `77` for the changed player-message admission boundary and API/settings metadata; clients and servers must use matching rebuilt resources. Do not mix the preceding binaries or baked metadata. Rollback restores the previous matching binaries, assemblies and resources together.
- No existing script method, event, setting, persisted property, numeric id, timer unit, resource schema or Managed ABI `9` is removed or reinterpreted. `Game.LoadCritter(crId, forPlayer)` keeps its global-map path; no persisted-data conversion is required. Native `EntityManager::LoadCritter` now takes `(cr_id, for_player, nptr<ident_t> stored_map_id, bool& is_error)`: migrate native callers to pass an output borrow for the stored map id, or `nullptr` when it is not needed, before the final error flag. The loader writes the restored map id before clearing the detached critter's `MapId`; an earlier load failure leaves the output unchanged, and destination validation remains with the caller. Native `ServerEngine::LoadCritter(cr_id, for_player, nptr<Map> map = nullptr)` now handles both destinations; ordinary two-argument calls use its default null map and explicit map calls keep stored-map restoration. Both script overloads provide cover for the fresh critter; only the map overload requires the caller's existing target-map cover. Regenerate both backends' bindings so the Managed analyzer sees the return-cover guarantee on either overload. Recompile Managed callers: `FOSYNC015` may now reject a redundant `Sync.Widen` of an already covered result. If that call only checked lifetime, replace it with `IsDestroyed`; retain acquisitions needed for other entities or after cover has been released.
- Embedded clients may set `ClientNetwork.RequireInterthreadTransport = True`; ordinary clients retain the default false. Native extensions may subscribe to the two admission events directly; these are not `///@ EngineHook` entry points or exported `Game.On*` script events. A pre-login refusal precedes registration, database work, connection replacement and login-success delivery; per-message refusal stops queued input before dispatch. Application authentication, campaign eligibility and automatic roster restoration remain project-owned. Detect optional adoption with `rg -n "RequireInterthreadTransport|OnPlayerPreLogin|OnPlayerPreProcess|LoadCritter" <project-source-paths>`; unused hooks and restore APIs need no script changes. Projects that explicitly initialize every Engine setting must add `ClientNetwork.RequireInterthreadTransport = False` to preserve normal network clients; the config baker rejects an uninitialized setting.

## 2026.1.59-dev - 2026-10-23

### Fixed

- Keep a project-frozen idle/movement selection effective for the 3D locomotion layer while a queued action advances independently. Add a regression for the overlapping selections and retain the existing queued-frozen-action control.
- Use an explicit mutable observer-slot borrow in the reentrant sprite-cache fixture, preserving the observed copy lifetime without a class reference member.

### Documentation

- Refactor the agent entry guide into concise routing and mandatory cross-cutting rules. Keep detailed native, lifecycle, managed-code, configuration and documentation contracts in their owning guides.
- Clarify semantic grouping, exception safety, property/lifetime ownership, immutable data representations and verification boundaries in the English guides and their Russian translations.

### Migration

- Base `62102cfedbd165d9ce73c600f78cb4e5750afbdc` (`2026.1.58-dev`) → `2026.1.59-dev`. No new project API/configuration or saved-data conversion: existing numeric identifiers, units and formats are unchanged. A frozen idle/movement selection now continues to disable the visual locomotion layer while an advancing queued action retains its own playback controls; logical movement is unchanged. Rebuild affected clients/Mapper. Runtime `0.0.76`, Managed ABI `9` and sprite container v2 are unchanged. Projects upgrading from earlier versions must still apply the preceding migration below. Regenerate and validate documentation; rollback restores matching preceding binaries, documentation and version together.

## 2026.1.58-dev - 2026-10-23

### Changed

- Isolate sprite-cycle accumulation, projection, phase transfer, frame selection and visual compensation in AnimationMovement. CritterHexView retains movement/anchor state; arithmetic, lifecycle, script APIs and resource formats are unchanged.

- Store ordinary sprite offsets in SpriteSheet::_sprOffset and per-frame visual motion deltas in _sprMotion. SetFrame(offset, motion) assigns matching fields; native GetSprOffset(frame) reads an ordinary offset, while GetSprMotion() replaces the former delta span GetSprOffset(). CritterHexView derives cumulative displacement, compensation and cycle phase from motion deltas. Generic GetSpriteFrameOffset/GetSpriteFrameMotion and explicit offsets,motions arrays expose the two values to project scripts.

- Store absolute frame draw offsets in SpriteSheet and share original atlas sprites instead of wrapping each offset in another AtlasSprite. Keep frame movement, light position and logical roots independent.

- Move sprite loading, factories, template/missing caches and invalidation into ResourceManager. Keep SpriteManager focused on rendering; split CritterFramesCache and Mapper-owned preview models. Preserve independent playback, retries, cleanup and script APIs.

- Remove `View.GlobalDayColorTime` and `View.GlobalDayColor` from Engine settings; projects own their day curves in code/content and submit evaluated colors with `Map.SetDayColors`.

- Move playback, movement-animation selection, preview poses, path obstacles, flat critter rendering, historical game messages and themed resources/defaults to embedding projects. Keep native animation identifiers opaque and expose explicit context/playback parameters. Android packaging preserves its platform launcher unless the project supplies an icon.

- Move all Fallout filename, anchor, frame-selection and splice rules out of ResourceManager into project scripts. Replace the two specialized events with OnCritterAnimationSprite and generic 2D sprite inspection/construction. Keep loaded-source copies and atlas-specific handle reuse isolated.

### Fixed

- Keep precise_sleep's final short interval on the current thread instead of yielding its scheduling quantum to another ready thread. Preserve the existing sleep-test deadlines; OS preemption can still delay a wait.

- Wait for the winning disconnect call's callback in the WebSocket teardown regression before checking its count. Competing calls may return while the IO thread is still reporting the disconnect; the test still requires exactly one callback before and after endpoint shutdown. Production networking is unchanged.

- Keep the nested synchronization regression bounded by inactivity and an overall deadline, retaining its critters until both worker threads join even after timeout shutdown. Slow progress no longer counts as deadlock; the production synchronization implementation is unchanged.

- Consume a sprite handle before stopping its resource, so a failing Stop cannot leave the handle active. Direct callers retain the stop exception; resolver cleanup reports it while preserving the resolver result or original exception.

- Apply Mapper property edits through native setters and post-setters after validating every affected item. Keep dirty state and undo history with the edited map when a callback switches maps, unloads the map, or deletes another affected item.

- Use the complete model/state/action tuple as the critter frame-cache key, with the shared tuple hasher; keep the original request identity across animation substitutions. Reentrant resolution returns the entry already inserted into the cache, including a cached missing result.

- Keep AngelScript value-return ABI storage intact when a native call throws; only owned handle returns need explicit release.

### Migration

- The runtime marker advances from upstream `0.0.75` to `0.0.76` for the project-owned policy/API update. Rebuild and deploy matching clients, server, metadata and resources together; mixed artifacts must fail compatibility checks. Retain upstream 36–57 migration notes below, including dynamic-item placement validation and current filesystem/persistence contracts.

- Base `aafc7fe74bb8fa35e6395e04d8c6d2a66a91831a` (`2026.1.57-dev`); target `2026.1.58-dev`. Follow the exhaustive [script-owned animation migration](../how-to/migration/script-owned-sprite-animations.md) for both removed event signatures, the native resolver replacement, both script backends, ownership, arrays, offsets, duration units, detection, build/bake order and rollback. Runtime `0.0.76`; sprite container v2 and Managed ABI 9 remain unchanged. No saved-data conversion; enum meanings remain project-owned and unchanged.

## 2026.1.57-dev - 2026-10-20

### Documentation

- Normalize native comments and JSON/SQLite backup-doc checks; describe path grammar and consolidate ClassExtension notes.

### Migration

- Base `6c88391e77d519885d54f8894d0781a7d0a14ee6` (`2026.1.56-dev`) → `2026.1.57-dev`. Existing APIs, configuration, data/resource formats and values are unchanged; wire `0.0.75`, Managed ABI `9`. No conversion. Regenerate/validate docs, rebuild matching native metadata/applications and rebake resources. Rollback restores the matching preceding artifacts.

## 2026.1.56-dev - 2026-10-20

### Added

- Add `fs::write_file_durable_new` for exclusive new-file writes with descriptor flush, reusing the native path and stream primitives. Existing names are preserved; staged atomic replacement remains the existing `fs::write_file`/`fs::replace_file` contract.
- Add instance-local `DataBase::TryInsert` and typed `CompareExchange`, with pending-queue visibility and producer synchronization against ordinary mutations, snapshot restore and queue clear. Export `Game.DbTryInsertRecord` and `Game.DbCompareExchangeRecordString` for integer and string keys on both script backends.

### Removed

- Remove the unused `ClassExtensionAttribute` placeholder. It never bound a global function as a class method; C# uses language extension methods, and no corresponding AngelScript tag is planned.

### Fixed

- Reject embedded NUL at every filesystem path boundary and malformed UTF-8 before native conversion on every platform. Use shared UTF-8 scalar validation in a single pass with the NUL check, preserving its U+FFFD error-sentinel rejection and rejecting surrogate encodings; validate native-to-string output as well. Honor I/O conversion errors and preserve literal POSIX backslashes. Make result-based file operations consistently `noexcept`, handling exceptions locally at native conversion, owned stream construction/read and iterator operations. Convert unexpected C++ exceptions at internal STL boundaries to an operation failure. Keep path converters, standard-stream interop and caller streams/visitors potentially throwing; preserve partial directory listings and hash-to-EOF semantics.
- Give the standalone LibreSSL archive probe lean Windows headers so WinCrypt macros cannot collide with its X509 declarations; retain its AES, TLS, X509 and SRTP assertions with assembly enabled and disabled.
- Track generations of active database reads so a concurrent reader cannot hide a completed commit from an earlier read or let a conditional mutation accept a stale value.
- Preserve internal spaces in JSON/SQLite storage directories by parsing the complete trimmed remainder after the provider name, including connection strings with outer whitespace.

### Migration

- Base `8af9a71307196a1937c79389e83036d2face5ceb` (`2026.1.55-dev`); update `2026.1.56-dev`. Existing file helpers, ordinary DB methods and valid connection strings retain their meaning. New-file creation exposes its name during writing and flushes file content only; use a private stage plus atomic replacement when readers must see complete publication. Conditional DB success queues a mutation in one owning instance; it does not establish durable commit, a cross-process transaction or native backend CAS.
- Rebuild native consumers/Baker and rebake all script roles so generated API/metadata and assemblies agree. Callers may adopt the two new methods explicitly; no existing call must be renamed and no game feature is enabled automatically. JSON/SQLite path values need no escaping for internal spaces; literal quote stripping is not part of the connection grammar. Memory/Mongo tokens and disabled-provider diagnostics are unchanged.
- No entity/property, JSON/CBOR/BSON/oplog, snapshot, baked-resource or wire format conversion is introduced. The manual runtime marker advances from `0.0.74` to `0.0.75`; Managed ABI `9` stays unchanged; regenerate the source-derived API/compatibility metadata and deploy matching binaries/resources. Rollback uses the matching previous build/resources without data conversion. Validate native contention/pending/restore barriers, both script bindings, local-provider reopen with spaces, and filesystem success/refusal on each claimed platform.
- Filesystem callers must pass complete NUL-free UTF-8 paths on every platform. Non-UTF-8 POSIX file names are no longer supported by `fs`. Pure converters now reject invalid paths with `filesystem_error`; result primitives refuse them without acting on the prefix. Rebuild native consumers for the read/write/hash/comparison/listing exception specifications. Result-based operations now report standard interop errors through failure results; oversized whole-file reads are refused before buffer allocation. The Engine terminate-on-OOM policy is unchanged. Visitor and caller-stream exceptions still propagate; valid paths, empty-path conventions and file publication/durability guarantees are preserved.

- Remove `[ClassExtension]`; use standard C# extension methods and rebuild scripts with current CoreScripts. The compiler rejects the removed attribute. Unannotated helpers, entry-point attributes, bindings, data/resource formats, wire and ABI `9` are unchanged. No conversion or extra compatibility bump. Rollback restores matching previous CoreScripts/assemblies.

## 2026.1.55-dev - 2026-10-20

### Changed

- Reject map-local unsynchronized Common or Client configuration overrides on dynamic items in Mapper and MapBaker, including constant project properties without `Persistent`. Check both server and client property candidates, including hidden items. Preserve server-only authoring and placement context; configure permanent geometry on prototypes. Automatic mesh coalescing applies only to static items.
- Recache every registered client item footprint cell when `NoBlock`, `ShootThru`, or `LightThru` changes.
- Keep the standalone LibreSSL regression probe portable on Windows by selecting lean Windows headers before the OpenSSL headers; preserve its real OtherName, IP/mask and SRTP checks.

### Migration

- Base `d947827d42ab7a8a6c5f0c168cdea5680423ddf9` (`2026.1.54-dev`); update `2026.1.55-dev`. Network compatibility remains `0.0.74`; no new property flags or wire layout are introduced.
- Move differing unsynchronized Common or Client values from dynamic map placements into prototypes or inherited variants, or use an existing synchronization channel when runtime changes are required. Rebuild affected native targets and rebake resources. Explicit zero, false, and empty values count as overrides. Static placements, server-only fields, names, types, defaults and persistence flags retain their meanings. Existing saved worlds require the embedding project's normal content-update review; a map-source migration is not a database migration. Rollback restores matching baseline binaries and authored resources.

## 2026.1.54-dev - 2026-10-19

### Fixed

- Serialize WebSocket close-state mutations with the backend I/O loop. Disconnect and wrapper destruction enqueue weak-only close work, preventing direct engine-thread `close()` from racing websocketpp termination. Native coverage exercises peer abort, repeated disconnect, once-only notification and a wrapper retained after listener destruction.
- Restore complete AI documentation delivery after the maintained corpus outgrew its size budget. The manifest owns the budget; route documentation and repository tests no longer duplicate its current value. Document membership, deterministic UTF-8/LF output and the failure on overflow remain unchanged.
- Remove the current target's dedicated ZIP when packaging fails, including disk exhaustion during ZIP writing or a later installer failure. Cleanup reports removal errors without masking the original packaging exception; `SingleZip`-only aggregate handling is unchanged.
- Preserve const-qualified string-search results in the vendored LibreSSL X509 and SRTP parsers. The IP-constraint parser keeps a separate mutable cursor for its owned copy. This removes host-header compiler warnings without casts, warning suppression or crypto/API changes; native probes cover OtherName, IP/mask, SRTP, AES and TLS with assembly enabled and disabled.

### Migration

- Base `d74075954cbf3742f0f717ff2b23ff309aa735a4` (`2026.1.53-dev`); update `2026.1.54-dev`. Regenerate affected API models/references with `python BuildTools/docs_api.py --write`, `python BuildTools/docs_reference.py --write` and `python BuildTools/docs_public_api.py --write`, then run `python BuildTools/docs_prepare.py`, validate with `python BuildTools/docs_validate.py`, then build the site with `python BuildTools/docs_site_build.py`. Read the delivery budget from `ai_delivery.full_context.max_bytes` in `Docs/documentation-manifest.json`. `BuildTools/tests/test_docs_ai_delivery.py` retains independent overflow and byte-determinism checks; do not truncate documents or disable the size guard. Generated delivery files remain ignored build outputs and require no follow-up commit.
- The central network compatibility marker advances from `0.0.73` to `0.0.74` for the WebSocket lifecycle fix. Regenerate metadata, rebuild matching native client/server applications, Baker and tests, and rebake scripts/resources; deploy the matching set together. Mixed old/new artifacts must be rejected by the compatibility check. Native/script APIs, configuration, saved data, resource schema and Managed ABI `9` retain their meanings; no saved-data conversion is required. The Python packaging fix takes effect on its next invocation; retry after resolving the underlying storage or installer error. Rollback restores the entire matching previous artifact set, delivery policy and failed-ZIP retention without data conversion.

## 2026.1.53-dev - 2026-10-19

### Fixed

- Preserve persistent custom-entity trees during graceful server shutdown. Runtime teardown releases the singleton's and registered holders' inner references before dropping parent links and registry ownership; it does not run ordinary custom-entity deletion or change durable holder IDs.

### Documentation

- Clarify native property components for Critter, Location and other entity owners: bool markers, qualified fields, inherited disabling, managed Has accessors and persisted-name migrations.

### Migration

- Baseline `2860bb2755621976d199883e254d66808a659ec1` (`2026.1.52-dev`) to this `2026.1.53-dev` working change. The affected path is `ServerEngine::Shutdown` → `EntityManager::DestroyAllEntities`, shared by scripting backends and database providers. Ordinary gameplay `DestroyCustomEntity` still deletes the explicitly destroyed entity and its children.
- No callable, setting, property, identifier, storage format, network compatibility marker (`0.0.73`) or Managed ABI (`9`) changes; no project source or data conversion is required. Existing persistent holder IDs and child documents must survive stopping the process. Reconfigure and rebuild affected native server/test roles, regenerate metadata and rebake the matching resource set after the version/revision change.
- Previously deleted documents cannot be reconstructed from surviving secondary indexes. Restore a verified backup through the owning project's recovery procedure when affected data has already been lost; do not erase indexes to hide missing entities. Rollback uses matching binaries/resources and a verified backup; the preceding build retains the destructive shutdown defect.
- Acceptance owner: `ServerShutdownPreservesPersistentCustomEntityTreesAcrossRestarts` in `Source/Tests/Test_ServerEngine.cpp`. It must preserve exact IDs, holder shape and marker values through two graceful restarts using real JSON storage, including a custom child of a persistent NPC. Embedding projects must also verify their used backend and account-entry path on an isolated database.

## 2026.1.52-dev - 2026-10-18

### Added

- Expose server-only readonly `Critter.MapTransfersLocked` in both scripting backends. It reads the existing native nesting counter under critter cover, allowing a caller to defer a transfer before invoking its native guard. It creates no stored property or new lock; the native guard remains authoritative.

### Migration

- Base `219fbd7568f2388f4a3b47e5a22fb38b8e259a0d` (`2026.1.51-dev`); update `2026.1.52-dev`. Rebuild native consumers and rebake scripts/resources together to regenerate metadata and Managed method bindings. Existing script calls and input meanings remain valid; persisted data, resource formats, network migration version `0.0.73` and Managed ABI `9` are unchanged. No saved-data conversion is required. The new export changes generated client/server compatibility and Managed method-manifest hashes even though their schema versions are unchanged. Rebuild and deploy matching server/client binaries and rebaked scripts; do not mix baseline and updated artifacts. Rollback restores the matching baseline artifacts without data conversion.
- Read the property under live critter cover immediately before the transfer, with no yield or cover release between the check and call. A true value is transient: release cover before waiting and revalidate the operation after reacquiring it. The getter does not reserve a future transfer. Validate nested lock reads through `EntityManagerCppApi/MapTransfersLockedExportObservesNestedLocks` and the embedding project's transfer continuation path.
- Increase the reviewed full-context documentation capacity by 16 KiB to 2,342,912 bytes so the complete accumulated migration notes remain available. The generator still fails on overflow; no document is truncated or excluded by this capacity update. Runtime and saved data are unaffected.

## 2026.1.51-dev - 2026-10-18

### Fixed

- Retain persistent NPC and inventory database records during critter unload and failed restoration cleanup. Explicit NPC destruction still deletes its records; player-character ownership no longer decides whether unregistering deletes a database document.
- Cover persistent NPC unload/load, carried item ownership, permanent destruction and recovery after a missing inventory record with native regressions.

### Migration

- Base `1f2f8e4e55b51899ba07ad83f9e05287d365a78f` (`2026.1.50-dev`); update `2026.1.51-dev`. The internal native declaration in `Source/Server/EntityManager.h` changes from `UnregisterCritter(ptr<Critter> cr)` to `UnregisterCritter(ptr<Critter> cr, bool delete_from_db)`. Find custom native callers with `rg -n 'UnregisterCritter\(' Source <native-extension-directory>`: replace `UnregisterCritter(cr)` with `UnregisterCritter(cr, false)` for unload/failed-load cleanup, or `UnregisterCritter(cr, true)` only for permanent NPC destruction. The old one-argument call fails compilation; no default argument or compatibility overload is provided. Keep the NPC-only destruction precondition and inventory teardown ordering. Script APIs and unaffected native callers retain their meaning.
- Reconfigure and rebuild native server and tests; refresh revision metadata through the normal matching Baker/resource workflow. Run `ServerUnloadLoadKeepsPersistentNpcAndItemRecordsUntilDestroy` and `ServerFailedNpcLoadKeepsRecoverableRecords`, checking committed critter/item documents before unload, after unload, after reload and after final destruction. NPCs must already be explicitly persistent; following a player does not promote a temporary entity. No property, configuration, authored-content, database-format, resource-schema, Managed ABI `9` or runtime compatibility `0.0.73` change is introduced. Existing IDs, item ownership and temporary-entity semantics are preserved; no saved-data conversion is required, and previously deleted documents cannot be reconstructed by this fix.
- Deploy matching rebuilt artifacts. Rollback restores the preceding binaries/resources without data conversion and restores the old NPC-record deletion defect. Earlier runtime acceptance does not qualify a newer Engine base; this local history transfer does not claim a new build, gameplay qualification or publication.

## 2026.1.50-dev - 2026-10-18

### Fixed

- Reject ACM streams declaring zero samples before decoding or writing baked output. Both effect and music paths retain path-qualified failures, and the focused loader/baker regressions cover whole-pack and selected-file baking without creating an output for the rejected source.

### Migration

- Base `370b268aa01099e731a2d93a8ae65222eb06c816` (`2026.1.49-dev`); update `2026.1.50-dev`. Rebuild the ACM-enabled Baker and native tests and run `AudioBaker` and `AudioBakerAcm`; repair any source rejected with `ACM stream declares no samples` and rebake affected ACM input. Valid non-empty streams retain their sample, rate, channel-path and truncated-body padding meanings. No script, setting, prototype, persisted-data or resource-schema migration is required. Network compatibility `0.0.73`, Managed ABI `9` and updater boundaries are unchanged; no new mixed-version restriction or deployment order is introduced. Rollback restores the matching previous binaries/resources without data conversion; it also restores acceptance of the invalid empty stream. These instructions do not claim a completed native/runtime qualification.

## 2026.1.49-dev - 2026-10-17

### Fixed

- Route Windows console Ctrl+C and Ctrl+Break through normal application quit after frontend initialization. The handler only latches a process-wide atomic flag; console-close/logoff/shutdown events and forced termination retain their existing behavior.
- Enforce the existing read-only contract for startup `Common.UserWritablePath`: reject nonempty config assignments before substitution or append parsing, and keep empty generated assignments from clearing the resolved root.

### Migration

- Base `c7a19d2c833c3b16c741fb02cf170c14e5c251c5` (`2026.1.48-dev`); update `2026.1.49-dev`. Search authored inputs with `rg -n 'Common\.UserWritablePath\s*=' --glob '*.fomain*' --glob '*.cfg'`. Remove every nonempty assignment from main/sub-configs, local-config cache entries and packaged internal config sources; supply `--Common.UserWritablePath <path>` at process startup instead. Nonempty assignments now fail with `SettingsException: Writable root is resolved before settings` at runtime or baking. Inspect local-cache content through its owning configuration tool; an opaque cache file is not a text config. Empty generated assignments remain valid no-ops. CLI priority, `*`, installer-marker selection and portable empty-root behavior are unchanged.
- Rebuild native applications and Baker, then run the normal bake to refresh revision metadata and validate packaged configs. Verify CLI resolution, empty config values, main/sub/local rejection, and normal shutdown after both console events using a dedicated child process/console. Windows service control and POSIX signals are unchanged; a GUI application without a console still uses its ordinary quit action. No script API, persisted-data, map/resource-schema, network compatibility marker, runtime `0.0.73` or Managed ABI `9` change is required. Roll back matching binaries/resources without save conversion.
- Windows console Ctrl+C and Ctrl+Break handling is installed unconditionally after frontend initialization. The handler only latches a quit flag; each application chooses safe exit points by servicing `IsQuitRequested()`. Custom native loops that need cooperative early termination should poll `IsQuitRequested()`. Batch tools and tests that do not observe quit can finish their current work (no immediate cancellation guarantee). POSIX signal setup and Windows service control are unchanged. The subprocess matrix covers both Windows events for application-loop quit and deferred observation.

## 2026.1.48-dev - 2026-10-17

### Fixed

- Prepare a 3D model sprite's first alpha hit mask during sprite updates, before the first hover or click. Picking only reads the completed mask and requests refresh; render updates start later copies on demand, at most once per 100 ms, and poll pending pixels every frame. This prevents a background item from being selected while the first mask is cold and keeps hovered silhouettes current without per-frame copies.

### Migration

- Base `617a0d6f1af16a6bcf3da951e5299ddf31c26158` (`2026.1.47-dev`); update `2026.1.48-dev`. Rebuild native client/Mapper consumers and tests; run the embedding project's normal bake to refresh revision metadata. No script, configuration, prototype, baked-format or persisted-data migration is required: pixel-precise alpha picking and all existing input meanings are preserved. Network compatibility `0.0.73` and Managed ABI `9` are unchanged; no new mixed-version restriction or deployment ordering is introduced. Rollback restores baseline native binaries without data conversion.
- Validate `ModelSpritePreparesItsHitMaskDuringRenderUpdate`, `ModelSpriteHitMaskThrottlesRequestedCopiesButPollsPendingPixels`, the retry/redraw tests, and first clicks with and without prior hover in a visible client. Bound the embedding game's cursor-entity cache lifetime so a cached background item cannot hide a newly completed mask. Verify the interaction window separately from command submission. Picking adds no rectangle fallback or GPU wait; asynchronous readiness polling remains independent of the 100 ms copy interval.

## 2026.1.47-dev - 2026-10-17

### Fixed

- Move the `ConfigFile` `ParseLargeConfig` sampling benchmark into the opt-in `ConfigFilePerformance` case (`[!benchmark][config]`), matching the hidden-benchmark layout of `TextureAtlasLayoutPerformance` and `PropertiesPerformance`. Ordinary functional selection no longer repeats the measurement on each of the 29 `SECTION` paths; the explicit `ConfigFilePerformance` case retains the unchanged `ParseLargeConfig` measurement on the `128x12` input. No CI-wide speedup is measured or claimed.
- Acknowledge a pending `work_thread` clear request on the worker before queue inspection, dispatch or wait. Queued jobs are discarded and `clear()` returns for every queue shape, including empty and future-dated queues and across pause/resume; a request landing around an earlier acknowledgement notification no longer strands `clear()` on the worker's done signal.

### Migration

- Base `d498fcf07d1425cf31e71b060fe8aeae87aeb37d` (`2026.1.46-dev`); next update `2026.1.47-dev`. Rebuild the test executable; the existing functional `ConfigFile` filter still runs the same 136 assertions, and performance consumers select `ConfigFilePerformance` (or the explicit benchmark tag) instead of relying on `ConfigFile`'s incidental sampling. Parser, API, settings, scripts, content, save, network, updater and resource-schema contracts, Managed ABI `9` and runtime `0.0.73` remain unchanged; no game or data migration and no rebake is required solely for this test scheduling fix. Rollback restores the previous test layout without data conversion. No publication is implied by this draft.
- Rebuild Essentials and the native consumers and tests that link it, including the focused `WorkThread` suite with its new clear-acknowledgement liveness regression. API, settings, scripts, content, save, network, updater and resource-schema contracts, Managed ABI `9` and runtime `0.0.73` remain unchanged; no data conversion and no resource-format migration. Embedding projects keep their ordinary revision-metadata update and bake qualification for this Engine revision; nothing here changes authored content, so that qualification is the normal validation step rather than a format migration. Rollback restores the matching prior artifacts without data conversion and restores the clear-acknowledgement defect. No publication or release qualification is implied by this draft.

## 2026.1.46-dev - 2026-10-17

### Fixed

- Generate nested Managed and AngelScript setting access from shared canonical path parsing. Preserve full runtime keys; built-ins stay read-only, Managed properties stay get-only, and AngelScript custom settings retain their setters.
- Keep AngelScript group paths with underscores distinct and reject property/group collisions before script use. Reject empty segments in the shared parser; Managed also checks escaped C# name collisions.
- Normalize environment `FO_DOTNET_DIR` paths only on Windows, preserving POSIX path characters and the derived runtime, payload and stamp locations.
- Build full-file stages from the native filesystem parent, preserving literal leading spaces, POSIX backslashes and platform path interpretation. Resource-path trimming and separator normalization no longer affect disk filenames.
- Release cleanup ownership of a stage name after successful publication, so a later writer reclaiming that name cannot be unlinked by the completed writer.
- Cover literal-path replacement, readonly cache/bootstrap publication refusal, CRT readers without delete sharing and loaded-library safety. Qualify Windows in-use publication: a successful replacement is atomic, but an open stream or image can still make publication fail without changing the destination.

### Migration

- `a627da59d2b408e4b618b125bcd7766879c03d41` (`2026.1.45-dev`) → `2026.1.46-dev`: `Domain.Name` stays `Settings.Domain.Name`; `Android.GradleDependency.Sample` now generates nested Managed access; AngelScript keeps nested access with unambiguous group types. `SettingsPath.A_B.Value` and `SettingsPath.A.B.Value` are distinct. Empty segments raise `Setting path` (wrapped as `Managed setting` by the Managed baker); correct the authored key. Managed namespace/property collisions after C# escaping also raise `Managed setting`. Existing valid grouped paths keep their meaning; AngelScript still accepts valid ungrouped custom settings. Identical canonical Managed keys still deduplicate.
- AngelScript internal `GlobalSettingsGroup_*` types now frame segment lengths. Replace explicit generated types with direct access: `GlobalSettingsGroup_Android_GradleDependency group = Settings.Android.GradleDependency; string value = group.Sample;` becomes `string value = Settings.Android.GradleDependency.Sample;`. Old explicit type names fail compilation; there are no aliases. Search authored scripts for `GlobalSettingsGroup_` before rebuilding.
- Reconfigure; rebuild native components and Baker; regenerate/compile Server/Client/Mapper, including all AngelScript bytecode; run full then incremental baking. Deploy matching sources/assemblies/bytecode/resources; rollback restores the prior matching set. No configuration renaming or save conversion. Script leaf signatures, IDs, configuration value meaning, save/wire formats, Managed ABI `9` and runtime `0.0.73` stay unchanged. See [configuration and data sources](settings/configuration-and-data-sources.md).
- Native `fs::write_file` string/byte-span signatures and `fs::replace_file` remain current; no script-backend, role or project caller rename is required. Existing path spelling keeps its native meaning. A valid relative `" dir/data.bin"` now writes into that exact directory; POSIX `"/tmp/back\\slash/data.bin"` retains its literal backslash instead of treating it as a separator.
- Reconfigure/rebuild native roles and Baker, then regenerate and rebake all affected sides with the matching Engine revision. Check `DiskFileSystem`, `DiskFilePrimitives`, `CacheStorage`, `ClientRuntimeBootstrap*` and `NullRenderer`, plus the enabled scripting backend and embedding bake/runtime routes. Windows-only tests do not qualify POSIX execution.
- `false` still means no new file was published: retain the previous value/selector, close blocking readers when appropriate, or use `fs::disk_read_file` for delete-sharing reads. Native loaded DLL images and CRT streams are not promised replaceable on every Windows version/filesystem. Do not implement delete-then-rename or a fallible rollback around this helper.
- No setting, property, prototype, save, network, updater or resource-schema conversion; runtime `0.0.73`, Managed ABI `9`, serialized values and successful-bake ordering remain unchanged. Atomic visibility is not power-loss directory durability. Rollback restores matching 45-dev binaries/resources without save conversion and restores its literal-path rejection defect. See [Essentials](native/essentials.md#filesystem-compression-sockets-and-work-threads) and [baking](../explanation/content-pipeline/baking.md).

## 2026.1.45-dev - 2026-10-16

### Fixed

- Apply the declared C++ formatting profile to the Managed C# property-callback registrar generator. Emitted callback names and C# bytes remain unchanged.
- Accept scissor origins outside the render target in the Null renderer, matching GPU backend clipping for partially offscreen GUI panels. Negative scissor extents and out-of-bounds texture access remain invalid.

- Remove terminal periods from Windows file-replacement comments to follow the authored-comment policy; native behavior is unchanged.

### Migration

- Base `5cc571ef888291d132de3fdab30ac0914a10ef48` (`2026.1.44-dev`); next update `2026.1.45-dev`. No API, setting, script, authored content, persisted data, runtime `0.0.73`, or Managed ABI `9` conversion is required.
- Reconfigure/rebuild tools and headless applications to carry the new Engine version and Null scissor fix; check formatting, the existing callback-name regression, and `NullRenderer`. Rollback uses the matching 44-dev artifacts without save conversion and restores its stricter Null scissor-origin validation. No publication or platform qualification is implied by this draft.

## 2026.1.44-dev - 2026-10-16

### Fixed

- Make `fs::write_file` the sole atomic whole-file helper for strings and byte spans, including embedded NUL and empty input. Exclusive sibling staging, flush and atomic replacement preserve the previous destination on failure and retain open readers/mapped DLLs. `disk_write_mode::create_new` rejects existing paths; no `write_file_atomic` alias remains.
- Apply the shared helper to cache entries, managed staging, client session/bootstrap markers, Baker outputs/reports/fingerprints, particle dependency snapshots, JSON records and SQLite restore scratch files. Failed cache publication retains the existing entry; `RemoveEntry` is explicit invalidation. Windows rename names are NUL-terminated, and the standalone path probe remains independent of Engine linkage.
- Reconcile cumulative contract dispositions without removing earlier review records. Retain complete owning guides and migration history in the reviewed 2 MiB + 224 KiB AI bundle; align its manifest, EN/RU guides and policy tests. Required start routes, membership and oversize rejection remain unchanged.

### Migration

- Baseline: `1d88ee229d2d5208dd6c4c86814e032598a06e4c` (`2026.1.43-dev`). This single unpublished update consolidates the local atomic-write fixes and documentation reconciliation; apply the published migrations through 43 before adoption. The intermediate local versions are not release steps.
- Native `fs::write_file(path, string_view)` and byte-span signatures are retained; writes now replace complete files instead of truncating the destination. Audit parent-directory permissions, symlinks, hard links and destination metadata. Identity-dependent streaming/in-place writes use `fs::disk_write_file`; check write and flush results. The WinApi/Posix `open_new_write_file` wrappers add optional `exclusive=false`, preserving two-argument callers. Experimental local `write_file_atomic` calls must use `write_file`; no second whole-file policy or compatibility alias exists.
- Reconfigure/rebuild Essentials, Common, Client, Server, Tools and Managed consumers; regenerate bindings, references, EN/RU, site/routes and AI outputs, then rebake using the rebuilt Baker. Check filesystem/cache/database/selector/baking tests, publication with open assembly readers and old destination survival on failure. `SetDataChecked == false` means the new value was not committed; `SetString` logs failures. Preserve the previous complete package for rollback.
- No managed caller, setting, prototype, persisted property, save, network, updater or resource-schema conversion is introduced relative to published 43. JSON keys/content, selector validation, successful marker ordering and unchanged timestamps retain meaning. Runtime compatibility stays `0.0.73`, managed ABI identity `9`, and sprite container v2. Atomic visibility does not promise directory durability across power loss. See [Essentials](native/essentials.md#filesystem-compression-sockets-and-work-threads).

## 2026.1.43-dev - 2026-10-15

### Fixed

- Send authoritative `CritterDir` on direction rejection in active/finished stop reconciliation; positions unchanged.

### Migration

- `54f4e6393c60aad893dbd60b596a9b7c8088ba0c` (`2026.1.42-dev`) → `2026.1.43-dev`; compatibility `0.0.72` → `0.0.73`. Rebuild baker/server/clients/Mapper; regenerate metadata; rebake/deploy both resource sides together. Wire/API, Managed ABI 9, positions/directions and saves retain meaning; no conversion. Rollback restores matching baseline binaries/resources.

## 2026.1.42-dev - 2026-10-15

### Fixed

- Reject static map blockers in server gag-aware path queries, including when a dynamic gag occupies the same cell. Honor per-instance static removal and preserve permitted dynamic-gag routes.
- Correct the equal-screen-row test for hexagonal and square geometry.

### Changed

- Resize sparse two-dimensional grids by visiting stored cells instead of scanning the old and new map areas; preserve overlap values and discard out-of-bounds cells.

### Migration

- Base `eedcaa955ff4be79e43384766f7a47cbda0788d1` (`2026.1.41-dev`); update `2026.1.42-dev`. Rebuild native consumers and run the normal bake to refresh revision metadata. Map sources, baked formats, script signatures, configuration, persisted data, runtime `0.0.72` and Managed ABI `9` remain unchanged; no data conversion is required.
- Static blocking retains its existing meaning: gag predicates can permit dynamic gag items, but cannot bypass an intact static blocker. Remove workarounds that depend on false-positive routes through static walls; use instance static removal when the static item is actually removed. Verify blocked exact targets, batch reachability, dynamic gags and the removal transition. Rollback restores matching base binaries/resources without save conversion.

## 2026.1.41-dev - 2026-10-15

### Fixed

- Fix links/SPARK bounds, C# style/EOF, locals, DB sort/POSIX startup; document lock transfer.

### Migration

- `c727e6f549fe54095e21dad4c272b99761083e0f` (40-dev) → 41-dev. API/config/data, ABI 9, runtime 0.0.72 unchanged. Rebuild roles/runtime cache; rebake SPARK; regenerate docs. Validate these fixes and effect order. Rollback: matching base binaries/docs/packs.

## 2026.1.40-dev - 2026-10-14

### Changed

- Append matching text packs before one stable sort; grow capacity geometrically and bound binary sizes. Sort on success only; failures preserve their error and may leave dirty entries. Successful retries restore order.
- Accept `const_span<uint8_t>` in native `TextPack::LoadFromBinaryData` and its append helper; decoded strings own their storage.
- Sort text packs explicitly after successful loading; the single completion path needs no scope guard.
- Make `scope_success` destruction conditionally `noexcept`: callback failures propagate on success; unwind skips the callback.
- Correct docs/export comments: no-index `GetText` already chooses uniformly random variants; indexed selection retains load order.
- Normalize Windows separators in environment-supplied `FO_DOTNET_DIR` before CMake evaluation; retain cache precedence. Make directory checks compare paths and give codegen fixtures the real helper definitions.

### Migration

- Base `92ee4cb67d66e586c026e181e576b830deb7112a` (`2026.1.39-dev`); update `2026.1.40-dev`. Rebuild all native consumers/baker for the guard header, refresh metadata and bake. No script/config/content/save conversion; text layout, language filtering, collection substitution and duplicate order remain.
- Invalid sizes raise `DataReadingException` before allocation; failed loads do not sort/rollback, and dirty reads reject. Check guard throw/unwind/return, batch equivalence, retry and configured languages. Runtime `0.0.72`, Managed ABI 9 and schemas remain; rollback needs no save conversion.
- Recompile native callers of `TextPack::LoadFromBinaryData`; vector arguments convert implicitly. Update explicitly typed member-function pointers to the span signature. Encoded bytes and script APIs remain unchanged.

## 2026.1.39-dev - 2026-10-14

### Fixed

- Respect placement overrides of `Static` and `Hidden` when selecting client map items. Cover both directions with a native regression checking exact item IDs.
- Retain the complete documentation bundle with a reviewed 32 KiB budget increment; preserve document membership and oversize rejection.

### Migration

- Base: `48c437b01e85858e7c702c4be834dd647cd180cb` (`2026.1.38-dev`); next `2026.1.39-dev`. Rebuild Baker, rebake all maps and ship matched server/client pairs. Saved maps load the updated static layer. No API, configuration, binary/network schema, managed ABI or save conversion; existing placement properties retain their authored meaning. Rollback restores the previous Baker/maps without save conversion.

## 2026.1.38-dev - 2026-10-14

### Fixed

- Managed C# callbacks register canonical component names (`Weapon.UseMode`), preserving flat underscores across getter and setter overloads.

### Migration

- `4c594d1bef` (`2026.1.37-dev`) → `2026.1.38-dev`: rebuild Baker; rebake server/client/Mapper. Signatures, IDs, saves, wire layouts, ABI `9` and runtime `0.0.72` stay unchanged. Deploy matching generated sources/assemblies; rollback restores old Baker/assemblies. No source/save migration.

## 2026.1.37-dev - 2026-10-14

### Changed

- Register all test sources unconditionally and place backend guards inside their translation units. Keep native engine/entity/map/network/rendering checks available to both backends; split AngelScript binding checks into `Test_AngelScript*` suites with shared header fixtures.
- Add real ManagedScriptBaker/runtime bridge coverage for server, client and Mapper: initialization, events, call marshalling, exceptions and isolation of simultaneous servers.

### Fixed

- Register managed `Dictionary<K,V>` native-call entry points using the existing dictionary bridge instead of skipping their signatures as unsupported, and copy dictionary callback results through the caller's accessor with managed objects rooted during conversion.
- Await and capture the ASIO accept-callback test's detached exception report before restoring global test state, preventing its intentional diagnostic from contaminating later logging tests.
- Track packed-to-loose Git refs with file-only CMake dependencies.
- Filter EntityHolder sides before holder validation; retain shared-holder stubs.
- Honor Game-holder Persistent children and descendants; ordinary children stay temporary.

### Migration

- Base: `91d8bf21ac89e5342db17aab8e25332e049e900e` (`2026.1.36-dev`); next `2026.1.37-dev`. Reconfigure the test build after adopting the source split. Update path-based test tools to the `Test_AngelScript*` filenames and focused Catch2 filters to the prefixed names of split AngelScript cases. Managed runtime tests require the .NET SDK for the configured target framework and the managed runtime payload. Rebuild all enabled roles and test both backends; regenerate metadata, references and bake markers with matching binaries. No gameplay, script API, configuration, save or network conversion is required: existing dictionary signatures now use their existing bridge. Managed ABI `9`, runtime `0.0.72`, sprite v2, resource and network schemas retain their identity. Deploy matching binaries/runtime payloads together; rollback restores the preceding matching binaries without converting saved data.
- Rebuild server/baker and rebake metadata. Reconcile historical IDs of children that were never stored. Declarations, saved-document formats and protocol remain unchanged.

## 2026.1.36-dev - 2026-10-13

### Fixed

- Name `Test_AudioBaker`, `Test_AudioBakerAcm`, and `Test_AudioManager` in audio validation; ACM still requires `FO_AUDIO_ACM`.
- Align the bilingual AI delivery ADR with its dated measurement, preserving complete documents and the byte budget.
- Normalize six diagrams to LF without visual changes; retain four dated verification records as historical evidence.

### Migration

- `cd5c1168f8f4bdab63a2909ceacb049ba87e070a` (`2026.1.35-dev`) → `2026.1.36-dev`: documentation, generators and tests only. No API, script, configuration, resource, persisted-data or DB conversion. Audio semantics, ABI `9`, runtime `0.0.72`, sprite v2, updater and network schemas are unchanged.
- Run `docs_audio.py --write`, `docs_diagrams.py --write`, then `docs_prepare.py` from `BuildTools/`. Check audio documentation tests, diagrams, EN/RU hashes, version, site/routes and complete AI delivery. Use matching code/build/package metadata; no forced rebake. Native audio and audible platform checks remain separate. Rollback restores baseline documentation, generators and metadata; saved data is unchanged.

## 2026.1.35-dev - 2026-10-12

### Fixed

- Fix GCC's empty ImageBaker test return and managed nullable formatting; preserve runtime behavior.
- API checks retain source equality and explicit classification: 2573 symbols, 2572 experimental, one internal.
- Compact AI bundle URL labels; preserve complete documents, URLs, membership and the existing byte limit.

### Migration

- Base: `d5bef2f554019e4c6c45366a1f422c11e9229878` (`2026.1.34-dev`); next `2026.1.35-dev`. Keep prior ownership, ACM and Arcanum adoption. API, config, storage, sprite v2, ABI `9` and runtime `0.0.72` are unchanged.
- Rebuild and rebake all roles; run formatting/API/native tests and `python BuildTools/docs_prepare.py` for references, EN/RU, site and AI. Rollback uses matching baseline-34 code, tests and metadata; no game-state conversion.

## 2026.1.34-dev - 2026-10-12

### Fixed

- Keep the first loaded sprite sheet independent of its cached prototype. Trim both frame arrays; bound copying and initialize copy size/anchor at frame/direction zero.

### Migration

- Base `5170fa03ccdcc8efb6a592f9aba3baebfd544cb6` (`2026.1.33-dev`); update `2026.1.34-dev`. Rebuild native clients/Mapper and restart. No script/config/content or database conversion: first/last selection, directional deltas, state/action tags and atlas sharing retain meaning.
- Copies now follow the existing independent-playback contract from the first load. First/last extraction cannot shorten later loads; last-frame deltas still sum both axes. Check repeated loads, trimmed copies and visible animation/directions/stop-start.
- Runtime `0.0.72`, Managed ABI 9 and sprite container v2 stay unchanged. Reuse baked images; refresh normal generated metadata/bake markers and deploy matching binaries. Rollback restores the baseline binaries without converting saves.

## 2026.1.33-dev - 2026-10-12

### Added

- FOFRM `Alias` retains a binary sheet's directions, anchors, deltas and timing; ART `$r=0..7` selects one rotation.

### Fixed

- Correct DAT 2.1 names/case/slashes/flags and ART header, palettes, rotation-major tables, bounded raw/RLE streams and placement.
- Preserve DAT/ZIP/embedded/cached-directory/nested-image exception context; diagnose byte bounds, truncated records, decoded lengths and compression trailers.
- Exclude empty HTML anchors from search outside code; preserve visible text, IDs and literal examples within existing byte limits.

### Migration

- Base `6875e109534e94657c37fed55c559550901e9313` (`2026.1.32-dev`); update `2026.1.33-dev`. Enable `FO_DATA_SOURCE_DAT`/`FO_IMAGE_ART` only when needed (defaults OFF); disabled inputs name the option. `DataSource-Dat`/`ImageBaker-Art` own decoding; FOFRM delegates to `ImageImport::Context::Resolve`. Other formats, callbacks and options retain meaning.
- `$r3`/`$R3` remains palette 3: replace donor `Alias = Actor$r3.art` with `Alias = Actor$r=3.art`. Ordinary `frm` accepts the selector; `Alias` retains the whole sheet and rejects another FOFRM. Follow the [ART guide](../how-to/content/image-format.md#art) for selector validation, palette fallback, limits, timing and category-dependent placement; preserve its source-directory categories.
- Detect inputs with `rg --files -g '*.art' -g '*.dat' -g '*.fofrm'` and `rg -n 'Alias|\$[rR]=?[0-7]' <source-roots>`. Reconfigure/rebuild baker, runtime and metadata; force-rebake affected packs with `BakeResources`. Restart and visually check palettes, anchors, deltas, aliases and both map geometries.
- Handle cached short reads as `DataSourceException`; repair named archives and refresh directory indices. Missing lookups/log ownership remain unchanged. Sprite container v2, runtime `0.0.72`, ABI identity 9, updater/package schemas and persisted data stay unchanged from the base. Deploy resources/binaries together; rollback restores both. No save/database conversion or proprietary assets are required.

## 2026.1.32-dev - 2026-10-12

### Fixed

- Normalize native RefType lifetime/binding comments; runtime tokens and generated API stay unchanged.
- Bind FOFRM Count provenance to its loader and reading context; reject the ART loader.
- Enforce the published 2 MiB + 192 KiB governance budget, complete documents and oversize rejection.
- Match translation checks to 4,866 entries: 2,576 API, 106 audio and 79 CMake descriptions; reject missing/stale translations.
- Restore the optional-archive-provider heading and anchor.
- Match the executable CMake check to 58 options.
- Exclude managed `bin`/`obj` from documentation sites; rendered audits retain authored sources.
- Cap search summaries at 224 characters, retaining full-document postings and the byte budget.

### Migration

- Baseline: `2026.1.31-dev`, `b197060d30d01ac74d7a203039a6bdb379c17948`. Retain RefType ownership (29), required ACM adoption (30), and bounded observation (31): ABI `9`, runtime `0.0.72`. No new script, config, resource-schema or stored-data migration; runtime semantics stay unchanged.
- Run `python BuildTools/docs_prepare.py` for models, EN/RU, snippets, site/routes and AI outputs; validate governance, provenance, translations and versioning. Rebuild/package with `2026.1.32-dev`. Rollback restores baseline-31 docs/tests and matching builds without changing game state or ownership.

## 2026.1.31-dev - 2026-10-11

### Added

- `Player.ViewMapArea(map, hex, radius)` provides a live, fixed, bounded map view while retaining a controlled global-map critter. Dynamic subjects are filtered by inclusive hex distance; entering and leaving subjects are updated from movement and item events. Clients initially center the camera and mask the exterior independently of regular fog settings.
- `Player.ReturnFromViewMap()` restores the controlled critter's normal display. Existing detached `ViewMap` remains a full-map administrative view.

### Fixed

- Bounded map cameras accept normal scrolling without moving their visibility area. Resizing preserves the camera position within authored scroll boundaries. The exterior mask uses an overridable primitive fog effect with an inward smooth edge and full exterior opacity.
- Bounded map views respect authored camera scroll boundaries when centering, zooming and resizing. The visibility area remains centered on its focal hex even when the camera must stop at a map edge.

### Migration

The `ViewMap` network message now carries an `int32` radius after its focal hex (zero for the existing full-map view). Network compatibility advances from `0.0.71` to `0.0.72`; rebuild both endpoints and their script metadata together. No persisted map, item or critter data migration is required: view subscriptions and bounds are runtime-only. Bounded views send current positions at hex transitions and omit future movement paths. Returning requires the complete controlled-critter initial-info graph; global-map group information is sent by the project under its group cover.

Rebake resources to include `Effects/Primitive_ViewAreaFog.fofx` when adopting the smooth bounded-view edge. Embedding projects can override that effect and must keep the exterior opaque. Camera scrolling requires the project's normal input handlers on its bounded-view screen; the visibility center and radius remain server-owned.

Baseline: `e1a3815ff96c7d88f47314984e9d9242e37bc585` (`2026.1.30-dev`); this rebased bounded-view update is `2026.1.31-dev`. Apply the preceding Managed RefType ownership migration and rebuild/rebake all roles together.

## 2026.1.30-dev - 2026-10-11

### Added

- Add the optional built-in Interplay ACM audio importer as `FO_AUDIO_ACM`, OFF by default. `AudioBaker-Acm.*` owns the per-decoder unpacker state and Fallout channel convention; `AudioBaker` registers it only when enabled. Move the decoder regression fixtures into Engine and test automatic Vorbis baking plus disabled requests.

### Migration

- Base: `2026.1.29-dev`, `3a366761742204d15aa86726cc23168c9b7ec81d`; this update is `2026.1.30-dev`. WAV/Ogg defaults, exact paths, playback, volumes and existing source meanings stay unchanged. The new importer is Baker-only and backend/platform independent; no new third-party library is required.
- Projects using a local ACM loader must set `SetOptionValues(FO_AUDIO_ACM ON)` before `StartProjectGeneration`, remove their ACM source/test entries from `AddEngineSources`, and remove the loader include and `audio_baker->AddLoader(LoadAcmAudio, {"acm"})` registration from `SetupBakersHook`. Keep other project bakers/hooks. Direct decoder users include `AudioBaker-Acm.h` and use `AudioBakerAcm::Decoder`, `AudioBakerAcm::DecoderException` and `AudioBakerAcm::Load(string_view, FileReader)`; their declarations exist only when enabled. Search CMake, presets, environment and native extensions for `AcmDecoder`, `LoadAcmAudio`, `.acm` and `FO_AUDIO_ACM` before migration. Projects using only WAV/Ogg need no source migration and leave the option OFF.
- Preserve a case-insensitive `sound/music/` prefix for stereo ACM; all other ACM paths are mono even if the header says stereo. Keep positive source sample rates and complete non-empty PCM frames. The unpacker retains the original wrap/padding arithmetic; encoded output retains the authored path and uses the existing Vorbis payload. Add `acm` to project `Audio.SoundFileExtensions` only when the inspection catalog needs it; the Engine default remains `wav ogg`.
- Reconfigure, rebuild bakers/affected native targets, then bake all resource packs with `Audio`. `FO_AUDIO_ACM` participates in `FO_BAKING_CONFIG_HASH`, so missing/changed fingerprints force a full bake and are written only on success. Disabled collection and targeted ACM requests fail before incremental skipping with `Audio importer is disabled; enable FO_AUDIO_ACM` and the path. Confirm focused decoder tests, enabled/disabled bake tests, real ACM pack counters/paths/channel shapes and active-device client playback.
- No persisted entity/database conversion, migration rule, network marker (upstream `0.0.71`), sprite/resource schema or host/runtime ABI change. Ship the newly baked Vorbis resources at their existing paths. Rollback restores the previous baker and the project's local loader/build entries together, followed by a full bake; do not mix loader registrations from both owners.

## 2026.1.29-dev - 2026-10-11

### Fixed

- Factory-backed Managed C# constructors create usable native objects and share their factory lease. Native types without a factory have no public default constructor; dynamic DTOs keep ordinary construction.
- Refcounted wrappers automatically retain one native reference. Factories and `PassOwnership` transfer it; other results, callback/event arguments and collection elements acquire it. Forgotten leases queue engine-thread cleanup; shutdown cleans queued/live leases before entity collection/unbind. Native calls keep wrappers alive.

### Added

- Standard `IDisposable`/`using` ownership hides `__Factory`, `__AddRef` and `__Release` from the public managed API. Native zero-argument `Dispose` actions run before reference release: `FogLayer.Dispose()` removes its layer and closes the wrapper in one call.

### Migration

- Baseline: `6a1f03880a84e097cfedee6d331178aad89e390d` (`2026.1.28-dev`); apply versions 26–28 below first. The earlier audited `16f1608794` sources have the zero-pointer constructor defect. All managed roles change; native/AngelScript signatures, IDs, defaults and property/data schemas stay unchanged.
- Replace `__Factory()` with `new`, remove manual `__AddRef()`, and replace `__Release()` with `Dispose()`/`using`. Engine-returned wrappers retain their native targets automatically. C# aliases share disposal; independent wrappers have independent ownership. Dynamic DTOs and non-refcounted wrappers lack this interface.
- Find default construction of `SpritePattern`, `FogLayer`, `VideoPlayback`, `TimeEventContext` and `MovingContext` and use their creating APIs. Compile every role to catch aliases and target-typed `new()`.
- Keep `Map.DrawMapSprite` holders through the last rendered frame, then `StopDraw()` and `Dispose()`. A `using` scope must cover that frame; GC timing is unspecified. Direct `fog.Dispose()` and `using` perform both native and wrapper cleanup; remove former two-step cleanup. Repeated disposal and disposal after shutdown are harmless. Disposed pointer access and boxed/packed arguments reject use. Cleanup failures retain ownership for retry without repeating a completed native action.
- Rebuild matching native components and rebake every role with ABI generator identity `9`. Runtime compatibility advances from `0.0.70` to `0.0.71`; binaries/resources and client/server sides upgrade together. The preceding unpublished ABI `8`/runtime `0.0.70` bindings also require rebuilding. Follow [rebuild ordering](../how-to/build/generated-content.md). No persisted-data or backup conversion is needed.
- Rollback rebuilds/rebakes matching previous sources for all sides, restoring their prior manual ownership and constructor behavior. Earlier component, storage, baking-lock, document-migration and server-grid requirements below still apply.
- Generator tests verify the public surface; lifetime tests cover automatic acquisition, native cleanup, GC, retries, aliases, constructor leases, shutdown and backend isolation. Runtime acceptance covers properties, drawing, `using`/disposal and orderly shutdown. See [lifetime rules and validation](../how-to/scripting/managed-csharp.md).

## 2026.1.28-dev - 2026-10-11

### Fixed

- Normalize six display-query EOFs and make metadata `hstring` locals explicit; keep both read-only proxy const containers and analyzer reasons.
- Sync the snippet regression with the reviewed 470-example/311-normative corpus; condense config prose and normalize four CMake comments. Full normative coverage and rejection tests remain enabled.
- Reconcile image-import source ownership and native custom-loader migration guidance with the extracted modules.

### Migration

- Base: `2026.1.27-dev`, `5ef9334595f45522c8d580c25e22ed4556ab137b`; apply its locking/build-glue migration first. No runtime/API/options/ABI/resource/save change; compatibility stays `0.0.70`. For `2026.1.28-dev`, reconfigure/rebuild matching hosts and rebake role metadata/scripts; regenerate EN/RU, snippets, site/routes and AI delivery. Check formatting, native/process-lock tests and versioning.

## 2026.1.27-dev - 2026-10-11

### Added

- Add move-only `fs::exclusive_file_lock` and non-blocking `fs::try_lock_file`, with non-truncating acquisition, Unicode/long paths, explicit release, move transfer and non-inherited native descriptors. Web returns an unavailable lock.

### Fixed

- Own the canonical baking output with a sibling file lock before report/hash deletion and through final reporting. A refused run preserves the previous output, even when reusing a MasterBaker. Forced rebuilds leave the lock inode in place.
- Serialize AngelScript role and script-order pack compilation only under `AS_DEBUG`; acquire the working directory's diagnostic lock across Baker processes. Release keeps configured parallelism.
- Let the native baker alone write the compiled resource build hash inside the output lock. Remove the unlocked CMake write after the baker exits; native binary hash generation is unchanged.

### Migration

- Engine version is `2026.1.27-dev`, the next minor after published master `2026.1.26-dev`. Reconfigure and rebuild native bakers and version metadata, then run the normal bake. No script binding, network marker, sprite format, database or save conversion changes.
- Leave `<BakeOutput>.lock` beside the output directory and `AS_DEBUG.lock` in the working directory. Ignore these generated files in embedding repositories; their existence is harmless. Do not delete them to recover contention. Stop or wait for the owner, check permissions and retry. Lock failures occur before output/report/hash mutation; filesystem roots are rejected as BakeOutput.
- `fs::try_lock_file` does not create parents, truncate content or wait. A closed lock also represents unavailable paths and unsupported Web, not only another owner. On POSIX the exclusion is advisory and requires participants to use the same file inode. Keep the lock owner alive until protected work and reporting finish.
- Debug bakes with AngelScript need a writable diagnostic-lock location; separate working directories permit independent debug bakes. Ordinary Release compilation remains parallel. This guard applies to MasterBaker, not arbitrary external AngelScript processes.
- Custom CMake bake wrappers must not write Resources.build-hash after native Baker returns. The compiled baker writes it before lock release; retain WriteBuildHash only for native binary markers. The revision/hash contract stays compiled-source based. On rollback restore the old baker and build glue together, and complete a bake before consuming its outputs.

## 2026.1.26-dev - 2026-10-11

### Changed

- CMake `TemporaryCompat` dates restrictions, including inactive branches. Database selection has no Web veto.
- Projects select adjacent guarded archive/database/image modules with positive `SetOptionValues`; source/header registration is unconditional. Memory and PNG/TGA/FOFRM remain mandatory. ZAR/TIL share their guarded decoder with preserved channel order.
- JSON files use ordinary JSON, SQLite BLOBs use CBOR, BSON belongs only to Mongo. External ZIP/BOS is optional; Embedded/APK retain zlib/minizip. Declared baking-impact options invalidate resources independently of project revision; database and service options are excluded.

### Migration

- Include `Engine/BuildTools/cmake` and project CMake files in explicit `temporary_compat.py` inputs. Mark restrictions with `TemporaryCompat(Id "YYYY-MM-DD")`; CI owns expiry, keeping configuration reproducible.
- Baseline: `2026.1.25-dev`, `16f1608794eafeb6c05001b997071105dbc403b9`. [Component selection](../how-to/build/project-configuration.md#optional-native-components) lists all options, roles, dependencies and diagnostics; [persistence](../explanation/persistence/index.md#storage-formats-and-upgrade-boundary) defines the new schema/limits.
- Remove `FO_DISABLE_MONGO`/`FO_DISABLE_SQLITE` from CMake, presets, environment and cache (`cmake -UFO_DISABLE_MONGO -UFO_DISABLE_SQLITE ...`). Explicitly enable used `FO_DATABASE_JSON`, `FO_DATABASE_SQLITE`, `FO_DATABASE_MONGO`, `FO_DATA_SOURCE_DAT`, `FO_DATA_SOURCE_ZIP` and `FO_IMAGE_*` through `SetOptionValues`. All optional defaults are OFF; retired options and disabled requests fail, with no aliases/fallback.
- Search native callers for `ImageBaker::FrameShot`, `FrameSequence`, `FrameCollection`, `LoadFunc`, `MAX_DIRS_MINUS_ONE`: replace the prefix with `ImageImport::`. Loader argument four becomes `const ImageImport::Context&`; use `context.Files` and `context.Resolve(path)`. `AddLoader` argument three optionally maps output paths. Include adjacent `DataBase-{Memory,Json,SQLite,Mongo}.h`; factories become `DataBaseMemory::Create`, `DataBaseJson::Create`, `DataBaseSQLite::Create`, `DataBaseMongo::Create`, initialization becomes `DataBaseSQLite::InitializeRuntime`. BSON converters/allocator initialization are Mongo-private.
- Use new empty JSON/SQLite directories. Old Extended JSON/BSON BLOBs have no reader or migration; retain old binaries/storage together for rollback. Mongo representation remains unchanged. No entity/property conversion rule is introduced; codecs preserve current AnyData values as documented in persistence.
- Reconfigure, regenerate bindings/metadata, rebuild affected native roles together, fully rebake and package matching outputs. `Resources.baking-config-hash`/report `bakingConfigHash` are separate from `Resources.build-hash`; missing/changed baking configuration removes stale outputs. The [fingerprint contract](../how-to/build/project-configuration.md#baking-configuration-fingerprint) includes geometry, models/effects, scripting and particles as well as archive/image loaders. Compatibility advances `0.0.69` → `0.0.70`: no mixed binaries/snapshots; deploy matching client/server metadata and roll back complete binaries/resources/storage sets. Updater protocol, client-runtime ABI identifier and baked sprite version stay unchanged.
- Regenerate contracts/snippets, EN/RU, site/routes and AI delivery. Validate minimal/full database/archive/image/baker suites, provider reopen/recovery and disabled-use failures; report platform/runtime proof separately. No publication is implied.

## 2026.1.25-dev - 2026-10-10

### Fixed

- Detach critter links during destruction without publishing an attachment snapshot from either endpoint that is already being destroyed. Live endpoints still receive their normal notification, and entity-state guards remain enabled.
- Release cached attachment identifiers when a client critter view is finalized, preserving the live peers and the destructor's cleanup checks. Native regressions cover live detach, destruction of either endpoint, outgoing attachment notifications and exception reports.

### Migration

- Reconfigure and rebuild native clients, servers and unit tests, then rebake the embedding project's resources before validation. No project caller or data conversion is required. API, settings, network compatibility `0.0.69`, ABI, resource schemas and saves retain their current meanings; no migration rule is needed.
- Regenerate documentation snippets, translation state, site/search/routes, AI evaluation and AI delivery after integrating this update.

## 2026.1.24-dev - 2026-10-10

### Added

- Client scripts can query the desktop dimensions and display modes of the monitor containing the current window through `Game.GetDisplaySize` and `Game.GetDisplayModes`. SDL results exclude invalid and duplicate dimensions; unavailable display information returns zero dimensions or an empty list. Headless and stub windows provide the same unavailable result.

### Migration

- Upgrade from `2026.1.23-dev` at `e08ca424e4f24561d6610686b2b9f9548b9365db`. The preceding example configuration refresh is retained; no additional project settings conversion is introduced by these display queries.
- Existing script calls, settings and stored data keep their meaning; no caller or persisted-data conversion is required. Regenerate bindings and rebake scripts before using the two new queries. The caller owns its resolution bounds, standard presets and fallback when display information is unavailable.
- Rebuild Engine and embedding-project native binaries together for the additional `IAppWindow` virtual methods, and deploy matching baked metadata. Network compatibility remains `0.0.69`; network formats, resource schemas and saves do not change. Reconfigure native version/revision metadata for `2026.1.24-dev` and regenerate the API references, translation state, site/search/routes and AI delivery.

## 2026.1.23-dev - 2026-10-10

### Fixed

- Regenerate the complete MinimalMultiplayer, ContentShowcase and PackagingMatrix
  configurations after the server grid settings replacement. All three now use
  `Server.ProtoMapGridType = Dynamic` and `Server.MapInstanceGridType = Dynamic`,
  preserving their previous dynamic-grid defaults. Existing example freshness
  and package tests validate these generated inputs. See
  [generated content](../how-to/build/generated-content.md).

### Migration

- Upgrade from `2026.1.22-dev` at `bf673df1818c10aaf77c586077caf60cbd2e904f`.
  No additional project migration is required: this refreshes Engine-owned
  example configs for settings already introduced in that version. Follow its
  migration notes when upgrading from an older Engine. Native behavior, host/runtime
  ABI, network compatibility, resource schemas, map/save formats and database
  rules are unchanged; no data conversion is needed.

## 2026.1.22-dev - 2026-10-10

### Added

- Hidden `ServerMapGridMemoryDynamic` and `ServerMapGridMemoryChunked`
  measurements for empty/populated runtime maps, increasing field-write history,
  destruction and shutdown. Fresh-process comparisons report process-private
  bytes and check identical entity counts/field behavior without memory thresholds.
  See [testing](../contributing/testing/).
- Hidden `ServerMapGridOperationsCost` benchmark for production server path,
  reachability, trace, field-read and block-write operations across all nine
  dense/chunked/hash prototype and instance combinations. It checks identical
  results and reports five warmed wall/CPU samples without timing thresholds.
  See [testing](../contributing/testing/).
- Independent string selectors for shared map prototype and runtime instance
  grids: `Server.ProtoMapGridType` and `Server.MapInstanceGridType` default to
  `Dynamic` and accept exactly `Static`, `Chunked` or `Dynamic`. Unknown or empty
  values reject server startup. These select three sibling implementations;
  chunked grids do not inherit from static grids. Block side comes from
  `GameSettings::SERVER_MAP_CHUNK_SIDE` (16). See
  [server field storage](../explanation/runtime/server.md#server-map-field-storage).

### Fixed

- Replace the client's full-map field allocation with directly indexed 16x16
  dense blocks, created on first write. Large maps no longer need one contiguous
  allocation containing every field. Missing reads, scrolling, overlapping
  Mapper resize and unload preserve their behavior; light buffers remain dense.
  Add actual large-map memory regressions, block-boundary/ownership tests and
  a hidden comparison of native field-access costs. See
  [client field storage](../explanation/runtime/client.md#client-map-field-storage).
  Block side is a template parameter; `MapView` selects it through the
  compile-time `GameSettings::CLIENT_MAP_CHUNK_SIDE` constant (16).

### Migration

- Upgrade from `2026.1.21-dev` at `cfa468f17bd5dff82cebc6f05b568620fc34163c`.
  `ChunkedTwoDimensionalGrid` is a new native storage type;
  `StaticTwoDimensionalGrid` and `DynamicTwoDimensionalGrid` retain their existing
  contracts. Private `MapView::_hexField` uses the new type. Native clients,
  embedded clients and Mapper on all platforms/backends must rebuild every
  consumer of `MapView` headers because the private C++ layout changes. No
  existing hex-coordinate meaning, map format, save or database
  conversion is required. Do not mix old native objects with new headers.
- Follow the [generated-content order](../how-to/build/generated-content.md):
  configure/codegen, rebuild affected native applications and tests, bake
  matching metadata/resources, then repackage the matching host/runtime.
  Host/runtime ABI version, resource schemas, network compatibility `0.0.69`
  and database `MigrationRule` remain unchanged. Replace the published boolean
  settings `ProtoMapStaticGrid` and `MapInstanceStaticGrid` with the corresponding
  `ProtoMapGridType` and `MapInstanceGridType` strings. For each layer, the former
  static/chunk flag combination maps to `Dynamic` when static was false,
  `Static` when static was true and chunked false, and `Chunked` when both were
  true. Earlier unpublished `ProtoMapChunkedGrid`, `MapInstanceChunkedGrid`,
  `ProtoMapStaticGridChunked` and `MapInstanceStaticGridChunked` keys are removed;
  no aliases remain. Regenerate bindings and bake matching metadata. Native
  `StaticMap` callers now pass `(size, grid_type)`; `Map` construction is no longer
  `noexcept` and invalid selectors throw `SettingsException`. Rollback uses the previous complete native package;
  no database restore is needed.
- Run `ClientLargeMap*`, `TwoDimensionalGrid`, client-map/lifetime and
  `ServerMapGridSelectionPreservesFieldBehavior`, invalid-selector and
  constructor-unwind checks plus server-map/lifetime,
  sprite/atlas/roof regressions, compare repeated `ClientMapFieldAccessCost`
  runs and `ServerMapGridOperationsCost`, and qualify the embedding project's
  ordinary rendered map-entry route.
  Constructor-memory and access-cost fixtures do not establish long-session
  32-bit OOM freedom, whole-game FPS or server tick throughput. Regenerate snippets, translation state,
  site/search/routes, AI evaluation and AI delivery after integration.

## 2026.1.21-dev - 2026-10-10

### Fixed

- Write back mutable Managed event lists and dictionaries through the caller's collection accessor after converting their entries. Native collection proxies retain container-owned addresses after additions and vector growth, refresh dictionary order, and preserve duplicate-key insertion semantics and const write rejection.
- Add a reusable Engine-source native probe for boxed collection events, including GC, the outer script context, shutdown, and an identical negative control without writeback. It uses a configured GCC/Clang Ninja Managed unit build and prepared host runtime; unsupported payload/toolchain qualification remains separate.
- Store synchronous AngelScript and Managed database-document contexts as guaranteed non-null `ptr<const AnyData::Document>` borrows. Document reads, callback lifetime checks and migration behavior are unchanged.
- Explicitly discard document-migration change flags during entity and globals restore. Both callers still persist the updates output and propagate migration exceptions; remove the two Clang `nodiscard` warnings.
- Apply the owning clang-format 20 layout to AngelScript backend includes and Managed document-migration bindings; formatting CI no longer produces a diff for these files.
- Review the complete 112-document AI context after version 20 reached 2,228,855 bytes. Extend its hard limit by 32 KiB to 2,260,992 bytes; retain whole documents, migration history and the existing membership policy.

### Migration

- Rebuild native script backends and rebake affected script roles. Existing `ref List<T>` and `ref Dictionary<K, V>` event handlers now propagate their resulting collections to the caller and subsequent subscribers; no handler signature or scalar ABI changes are required.
- AI delivery consumers must honor the manifest's `full_context.max_bytes` increase from 2,228,224 to 2,260,992 bytes. Regenerate documentation outputs with `python BuildTools/docs_prepare.py` before source/freshness tests, then run the complete site/browser gates. Oversized bundles still fail instead of being truncated.
- No script/native API, runtime configuration, serialized data, network, ABI, resource schema or save conversion changes. Rebuild version metadata for this revision; documentation dependency pins and publication routes are unchanged.

## 2026.1.20-dev - 2026-10-09

### Fixed

- Wait for lazy architecture-diagram images before browser rendering checks and screenshots. Delayed SVG responses no longer cause false audit failures; missing images still fail in every profile.
- Run the real-browser delayed/missing-image regression in documentation CI.

### Migration

- No script/native API, configuration, serialized data, network, ABI, resource schema, or save conversion changes. Rebuild version metadata when adopting this revision. Browser dependency pins and the full route/profile scope are unchanged.
- After the existing pinned Chromium setup, run `npm --prefix BuildTools/docs-browser run test:diagram` and the complete browser audit. Regenerate documentation, translations, site/search/routes, and AI delivery for the new version.

## 2026.1.19-dev - 2026-10-09

### Fixed

- Normalize document migration comments.

### Migration

- Comments only; no API or save conversion. Rebuild version metadata and regenerate documentation outputs.

## 2026.1.18-dev - 2026-10-09

### Added

- Add `MigrationRule Property <Owner> Remove <Old>` as a permanent name tombstone. Skip its historical document/text value and reject a live declaration under that name, including RefType fields.
- Add AngelScript document Property/Proto Transform support with `[[PropertyMigrator]]`/`[[ProtoMigrator]]`, typed `&inout` values and `const DatabaseDocument&inout`, automatic source/bytecode validation and binding, and synchronous atomic staging. Namespace-qualified function names use `Namespace::Function`; rebake AngelScript scripts for the new registered type and callbacks. Release RefType arrays/dictionaries through their container cleanup paths.

- Add atomic Property Transform callbacks: native `PropertyMigratorCallback`, Managed C# `[PropertyMigrator]`, `PropertyMigrator<T>` and original `DatabaseDocument` contexts. Stage canonical fields before entity loading.

- Add `[ProtoMigrator]` document callbacks for Proto Transform. Resolve original-document chains before lookup, detect cycles and stage `_Proto`; ordinary lookup and baking apply only Rename/Remove.

### Changed

- Require the explicit `Rename` action for property-name rules and an existing destination. Validate that `Transform` targets an existing Persistent property; server-only dynamic owners and their rules follow metadata role filtering.

### Migration

- For a deleted property, retain `///@ MigrationRule Property Owner Remove Old` with no replacement. Rename and Transform keep their five-part forms; both Property and Proto Remove use four parts. Name reuse is forbidden regardless of the new property type.
- Replace every `///@ MigrationRule Property Owner Old New` declaration with `///@ MigrationRule Property Owner Rename Old New` in native/script source, generated consumers, tooling, and fixtures. Historical source names must point to existing live fields, including nested RefType fields. The old four-part property form is rejected; Proto rules also require an explicit action: use Rename Old New, Remove Old, or Transform Old QualifiedType.Function. The old __remove__ replacement is rejected; Enum, Entity, EntityHolder and Version retain their forms.
- For value migration, register `///@ MigrationRule Property Owner Transform Property QualifiedType.Function` and implement a static synchronous `[PropertyMigrator]` method returning `bool` with parameters `ref T` and `DatabaseDocument`, where `T` exactly matches the property's managed type. `false` keeps the original serialized value; `true` serializes the result. Do not retain the context, perform entity mutations, issue rewards, or infer the identity type from matching text. Projects must supply semantic conditions, collision policy, idempotency, and old-save/restart fixtures. Managed C# binds functions automatically; unbound callbacks refuse migration.
- Rebuild native binaries and rebake all metadata and managed roles together. Property and Proto Rename/Transform records now contain five parts; Remove contains four for either kind; the outer metadata file header is unchanged. The manual compatibility marker advances from 68 to 69, so mixed old/new executable and resource sets are unsupported. No database schema, field storage type, transport message, platform payload, or unrelated property behavior is changed; the added native callback API requires rebuilding embedding binaries.
- Database loading applies conversions to Game, Player, ordinary and custom entities, including batched loads. An exception during preparation leaves the document and update queue untouched; this guarantee covers one document, not a transaction over all world documents. Retain migration rules for the supported save horizon and verify a database copy before production adoption. Regenerate API/reference, snippet, translation, site/search, and AI delivery artifacts.

## 2026.1.17-dev - 2026-10-09

### Fixed

- Validate existing READY trees, downloaded workspace caches, prebuilt inputs and freshly published managed runtimes against the nonempty embedding headers, managed entry assemblies and target-specific link archives. Recover incomplete trees through the existing cache/republication route instead of reporting a runtime ready with missing linker inputs.

### Migration

- No script/native API, configuration-key, serialized-data, network, ABI, resource-schema or save migration is required: this change verifies build-preparation inputs and preserves the meaning of complete runtimes. Reconfigure and rebuild native version/revision metadata when adopting this Engine revision.
- Run the normal `SetupManagedRuntime` target (or BuildTools `setup-mono <os> <arch> <config>`) to recover an incomplete READY tree. Without a workspace cache, existing valid source/object markers permit republication without recompiling Mono; configured caches accept complete entries and rebuild incomplete hits. Complete trees retain their existing cache identity and marker names.
- `FO_MANAGED_RUNTIME_PREBUILT` must name a complete target tree containing the headers used by the managed backend, CoreLib and `System.Runtime.dll`, the platform's static archives, and browser JavaScript glue when applicable. Replace incomplete prebuilt input with a complete published target tree; it is rejected before copying or writing READY. Regenerate localization, site/search/routes, AI evaluation and AI delivery after updating the owning guide.

## 2026.1.16-dev - 2026-10-09

### Changed

- Move the authored Jekyll config to `Docs/Site/_config.yml`. Generate Ruby dependency/domain files and public root endpoints under ignored `Workspace/Documentation/`; render and export with `docs_site_build.py` into `Workspace/DocumentationSite/`. Public URLs are preserved.

- Generate documentation delivery indexes and validation catalogs at build time instead of committing them. This includes `docs-manifest.json`, both `llms` endpoints, site navigation/search, and six generated reports. `AGENTS.md` remains the source-checkout maintainer entry point; the website retains its public retrieval URLs.
- Prepare documentation outputs before CI validation and site rendering. Publish the validated Pages artifact only after the master-push version and documentation gates pass.

### Fixed

- Apply declared Engine defaults before ordinary application configuration is loaded. Settings omitted from a project or packaged config retain their `Settings.inc` defaults; explicit config, sub-config, cached local-config and command-line values keep their existing precedence, including explicit zeroes.

### Migration

- Replace bare Jekyll commands with `python BuildTools/docs_site_build.py`; install dependencies using `bundle install --gemfile Workspace/Documentation/Gemfile` after preparation. `Gemfile`, `.ruby-version` and `CNAME` are derived from the source manifest, with no versioned root copies.

- Run `python BuildTools/docs_prepare.py` before local documentation checks or Jekyll. Public contract models, Markdown, policies, translations and SVG/PNG remain versioned and must still pass their freshness checks. Do not stage the ignored delivery outputs.
- Before the first master push with this change, select GitHub Actions as the repository's Pages build source; the former branch build cannot generate ignored files. Verify the first deployed artifact and existing public endpoints. The worktree change does not switch remote settings or deploy a site.
- Reconfigure and rebuild affected native applications, then bake and validate the embedding project's startup profiles. Review settings previously omitted from configuration: they now receive their declared defaults instead of value-initialized zeroes. No setting name or declared default changes, and explicit values retain their meaning.
- Native/script API, network compatibility `0.0.68`, ABI, resource schemas and saved data are unchanged. No project-source or persisted-data conversion is required.

## 2026.1.15-dev - 2026-10-09

### Changed

- Consolidate route and translation reports in `docs-manifest.json`. Navigation and AI delivery reference `VERSION`; the Jekyll build reads its value rather than committing version copies. Search excludes technical HTML comments, and the AI full-context bundle leaves document hashes in the public index.

### Migration

- Documentation consumers must replace `Docs/generated/document-routes.json` with `docs-manifest.json#/routing` and `Docs/generated/translation-status.json` with `docs-manifest.json#/translation_status`. These are JSON sections of one file, not filesystem paths. AI delivery schema is `3`; site delivery schema is `4`; report field meanings and translation review hashes are preserved. The obsolete standalone reports are removed.
- Regenerate localization, site/search/routes, AI evaluation when affected, then AI delivery. The Jekyll layout includes `VERSION` directly; retain `includes_dir: .` in `_config.yml` for local and GitHub Pages builds. Publish root `VERSION` verbatim. No native/script API, configuration, serialized data, network, ABI, resource-schema or save migration is required.
- Reconfigure and rebuild native version/revision metadata when adopting this Engine revision.

## 2026.1.14-dev - 2026-10-08

### Fixed

- Recover model picking after an SDL_GPU readback submission or wait failure. Failed requests report an error without exposing unconfirmed pixels; model alpha masks discard the failed reader and retry while preserving the last completed mask.

### Migration

- No configuration, caller, serialized data, network or resource-format migration is required. Rebuild the client to adopt the readback recovery. Existing alpha thresholds and successful readback results retain their meanings; network compatibility, ABI, resource schemas and saves are unchanged. Reconfigure and rebuild native version/revision metadata when adopting this Engine revision, then regenerate translation state, site/search/routes, AI evaluation and AI delivery.

## 2026.1.13-dev - 2026-10-06

### Fixed

- Distinguish managed compilation staging from published assembly resources in the Managed C# guide and startup troubleshooting. The baker, packager and backend use the lowercase role directories documented here.

### Migration

- No project caller, configuration or data conversion is required: this update corrects documentation of existing resource locations. Keep published DLLs in `Assemblies/Assemblies-<target>/` (`server`, `client`, `mapper`); `Assemblies/<Target>Assemblies/` holds MSBuild intermediates. Existing packages remain valid. API, settings, network compatibility `0.0.68`, ABI, resource schemas and saves retain their current meanings. Reconfigure and rebuild native version/revision metadata when adopting `2026.1.13-dev`.
- Regenerate documentation snippets, translation state, site/search/routes, AI evaluation and AI delivery after integrating the corrected guide and this dated entry.

## 2026.1.12-dev - 2026-10-06

### Fixed

- Update the macro-only generated-configuration regression to check the Engine version and revision introduced by the versioning contract. Use fixed fixture identities so the test does not depend on the current checkout.
- Run the existing codegen/default-argument regressions in the `engine-update` CI job with an explicit pytest dependency.
- Shorten the private test-cache explanation to the Engine comment standard; cache ownership and cleanup are unchanged.

### Migration

- No project caller or data conversion is required. Generated macros retain their current names, values and ordering; API, settings, network compatibility `0.0.68`, ABI, resource schemas, saves and package behavior are unchanged. Reconfigure and rebuild native version/revision metadata for this Engine update.
- The Ubuntu `engine-update` job installs `python3-pytest` and executes `python3 -m pytest -q BuildTools/tests/test_codegen_default_args.py` before publication-range validation. Local source-only checks need pytest; native and embedding-project validation remain required for runtime changes. Regenerate documentation snippets, translation state, site/search/routes and AI delivery when integrating this revision.

## 2026.1.11-dev - 2026-10-06

### Changed

- Managed script projects, the managed host and Engine-owned C# tools compile with integer overflow
  checking enabled. Runtime fragments and live patches use the same default. Overflowing arithmetic
  and numeric narrowing now raise `OverflowException`; representable results retain their meaning.
- `ucolor` packs masked color components in unsigned arithmetic, preserving all existing low-byte
  values with overflow checking enabled.

### Migration

- The complete checked-arithmetic guide and migration notes fit within the existing reviewed
  full-context limit of 2,228,224 bytes. AI delivery consumers must honor the declared
  `full_context.max_bytes`; whole-document inclusion and fail-closed validation remain required.
- Rebuild the managed baker, regenerate the host and Server/Client/Mapper projects, compile every
  enabled managed role, rebake resources and package the rebuilt assemblies. Rebuild copied C# tool
  projects with `CheckForOverflowUnderflow=true`; the Engine projects already declare it. Runtime
  fragments and patches compiled after the update inherit checked arithmetic automatically.
- Review intentional integer wrapping and signed/unsigned bit reinterpretations. Search C# sources
  for hash multiplications and casts of packed RGBA values; use expression-local `unchecked` only
  where wrapping or bit truncation is the algorithm's contract. For example, change a wrapping hash
  assignment `hash *= prime` to `hash = unchecked(hash * prime)`, and a packed vertex-color conversion
  `(int)color.value` to `unchecked((int)color.value)`. Keep ordinary gameplay arithmetic checked.
- Verify that overflowing addition and narrowing throw `OverflowException`, explicit `unchecked`
  still wraps, and existing valid color/hash outputs remain unchanged. Floating-point NaN/infinity
  still require explicit finite-value checks; this compiler option does not reject them.
- No persisted-property, save, prototype, native ABI, wire protocol or resource-schema conversion is
  required. Numeric storage widths and runtime compatibility markers are unchanged by this update.
  Deliver the rebuilt managed assemblies with their matching native build; retain the previous
  package as the rollback boundary. No old API alias or data migration is introduced.

## 2026.1.10-dev - 2026-10-05

### Fixed

- Rebase unpublished TLA integration fixes onto published master `b1e3fa58021a171877177a19c3d26127abf486be`. Consolidate the prior merge-only changes into one local step; preserve the upstream Git-policy, version and bilingual release notes.
- Retain actual lowercase baked image resource names and frame-composition regression coverage, process-isolated test caches, the 2D/AngelScript fixture guard and ground-item visibility precondition. Client-updater fixtures probe for an unused local TCP port instead of assuming a candidate is free.
- Reconcile the owning image/baking/testing guides and generated documentation. Complete AI delivery retains the reviewed 2228224-byte bound needed by these local explanations.

### Migration

- Reconfigure and rebuild native clients, servers and version/revision metadata together. No TLA caller, setting, wire, ABI, resource schema or save conversion is introduced by this rebase; compatibility remains `0.0.68`. The natively tested source is unchanged. When upgrading from an earlier published engine, apply the preceding timestamp and movement migrations in order.
- Delivery consumers must honor the full-context `max_bytes` increase from 2195456 to 2228224 bytes against this published baseline. Whole-document membership and fail-closed budget checks remain required. Test processes use private caches; the user's local settings and mapper history remain intact.

## 2026.1.9-dev - 2026-10-05

### Fixed

- Version the published Git-policy update (`8697fcd9d9`); align governance tests and versioning guidance.

### Migration

- Fetch upstream; rebase only unpublished work, even with an upstream. Merge diverged published histories; preserve published ancestors. No source/data migration: API, settings, protocol `0.0.68`, ABI and resources stay unchanged. Reconfigure/rebuild version metadata.

## 2026.1.8-dev - 2026-10-05

### Fixed

- Add missing version/notes after README badge removal (`3904dc3e84`).

### Migration

- No source/data migration: documentation-only. Reconfigure/rebuild `2026.1.8-dev` metadata; API, settings, protocol `0.0.68`, ABI and resource schemas stay unchanged.

## 2026.1.7-dev - 2026-10-05

### Fixed

- Link-delay estimation rejects unrepresentable stamps before mutation and bounds nanosecond lateness.

### Migration

- Rebuild native clients and servers. Timestamp/settings semantics, wire layout, compatibility `0.0.68`, ABI, resources and saved data are unchanged. No caller/data migration is needed. Invalid stamps raise `Sender timestamp is outside the native clock range`; test signed-64-bit extremes and ordinary delays.

## 2026.1.6-dev - 2026-10-05

### Fixed

- Correct EN/RU movement-entry dates to 2026-10-05 UTC.

### Migration

- Rebuild version metadata; apply the movement migration below from `2026.1.4-dev`. No runtime/data changes.

## 2026.1.5-dev - 2026-10-05

### Changed

- Held-direction movement traces and extends plans, retargets on turns and can slide along obstacles. Step leases bound how far the server and observers continue when the controlling client's link stalls.
- Shared movement synchronization measures usual link transit, catches up late plans and joins plans at an already traversed step. These changes also apply to point-and-click movement; destination pathfinding remains in place. Observer catch-up can play smoothly instead of immediately jumping ahead. See [movement](../explanation/maps-and-movement.md) and [networking](../explanation/authority-and-networking/index.md).
- The build-hash regression fixture stages the real CMake helpers beside its temporary project, supporting Windows checkouts and temporary directories on different drives.

### Migration

- Upgrade the server, controlling clients and observers together. `SendCritterMoveLease` and `CritterMoveLease` extend the wire protocol; the compatibility marker advances from `0.0.66` to `0.0.68`. Reconfigure, rebuild native hosts/runtime libraries and rebake both sides from the same source revision. Do not bypass the compatibility check to run mixed revisions. No persistent property/prototype rename or save conversion is introduced by this movement change.
- Review new `Network.LinkDelayWindowMs`, `Network.LinkDelayRebaseMs`, `Network.MoveLateCatchUpMinMs`, `Network.MoveLateCatchUpMaxMs` and `Network.MovePlanJoinMaxSteps` in every affected configuration. Existing settings retain their meaning. Search configuration sources for these exact keys; absent keys use the documented defaults. A zero join bound disables joining.
- Review new `Client.DirectMoveTraceSteps`, `Client.DirectMoveExtendAheadSteps`, `Client.DirectMoveLeaseSteps`, `Client.DirectMoveLeaseRenewSteps`, `Client.DirectMoveRetargetMinMs`, `Client.DirectMoveRetargetImmediateAngle` and `Client.DirectMoveSlide`. Keep extension/renewal bounds below their trace/lease bounds. No authored movement destination or ordinary point-and-click call requires rewriting.
- Review new `Client.MoveCatchUpRate` and `Client.MoveCatchUpSmoothMaxMs` for remote playback. Regenerate script API/settings references and compile affected scripts; all fourteen additions are read-only settings, not mutable script state.
- Validate held straight movement, turns, stopping and blocked edges with controlling and observing clients, then ordinary point-and-click destinations and interruptions. Repeat with delay/jitter/stalls, checking lease expiry and late-plan reconciliation. Existing `Network.MoveSyncTrace` can collect diagnostic evidence; keep it disabled outside diagnostic runs. These checks qualify behavior separately from performance.
- When maintaining a copied build-hash test fixture, stage the three actual CMake helper files beside that fixture instead of deriving a cross-drive relative path. Production build-marker behavior is unchanged.
- Regenerate the MinimalMultiplayer, ContentShowcase and PackagingMatrix configurations with their `generate_config.py` owners so the fourteen movement settings are present. The maintained native test inventory includes `Test_LinkDelay.cpp`; bilingual documentation and snippet coverage fixtures now include the two version-policy pages.
- Documentation search consumers must honor the manifest's reviewed per-locale `max_bytes`, increased from 1,835,008 to 1,867,776 bytes for the complete movement/settings and migration corpus. Membership, token policy and fail-closed enforcement remain intact; the AI full-context limit is unchanged.

## 2026.1.4-dev - 2026-10-04

### Fixed

- POSIX crash-handler setup and default-signal re-raise compile when Darwin SDK signal-set operations are function-like macros. The five calls preserve their masks, flags and signal values; Linux retains its existing function behavior.

### Migration

- Rebuild affected macOS native targets after updating the Engine revision. No project API, setting, persisted data, ABI, protocol or resource format changes, so no caller or data migration is required.

## 2026.1.3-dev - 2026-10-04

### Fixed

- The configuration/tools documentation test counts all 194 required current translations, including the versioning and changelog pages. Exact inventory, zero missing translations and complete localization remain required.
- Both translation workflow guides report the same current page inventory as the generated localization model.

### Migration

- No project migration or data conversion is required: only documentation and its test expectations change. Game APIs, settings, persisted properties, native ABI, network compatibility and resource formats retain their existing contracts.

## 2026.1.2-dev - 2026-10-04

### Fixed

- Saved native stack-trace context storage on macOS now accommodates the SDK libunwind context. Its sixteen-byte alignment is preserved; other supported platforms keep their existing storage size.
- Native and managed source formatting and explanatory comments conform to the maintained style checks. The English and Russian debugging guides describe the platform context boundary.
- Documentation coverage tests include the new versioning and changelog pages and their normative examples while retaining exact inventory and completeness checks.

### Migration

- No game API, setting, persisted property, protocol, ABI or resource format is replaced. Existing valid inputs and runtime compatibility markers keep their meanings, so no project data migration is required.
- Reconfigure and rebuild native targets after updating the Engine revision. macOS compilation must use its platform SDK to check the saved-context size assertion; Linux tests do not qualify this macOS branch. Project versions and package/updater build hashes remain project-owned.

## 2026.1.1-dev - 2026-10-04

### Added

- Engine CalVer from `VERSION` is validated during CMake configuration, compiled into `FO_ENGINE_VERSION`, and recorded in native startup logs. `FO_ENGINE_REVISION` records the Engine SHA and tracked-file `-dirty` state separately from the embedding project's build hash.
- The documentation version link opens this changelog in the selected language. Navigation/route data and AI delivery expose the Engine version from the same source file.
- Bilingual change notes and release checks establish an owner for developer-visible changes and required migration instructions.

### Changed

- Current-only Engine API support preserves the original meaning of existing values. Replacements remove the old API and provide actionable compile/bake/validation failures plus exhaustive bilingual migration records; existing persisted-property `MigrationRule` conversion remains the narrow exception.
- Every published master step increments minor and records its UTC year/date; release lines freeze year/major/minor and advance patch, using `-rc` for stabilization. Documentation-only, CI, test and dependency updates are included.

- The historical `2022.1.0.wip` placeholder in `VERSION` is replaced by a CalVer development identifier. Existing historical API `Since` annotations retain their original values.

### Migration

- The bounded full-context delivery limit increases from 2,162,688 to 2,195,456 bytes to include the complete mandatory update/migration policy. Delivery consumers must honor the declared `full_context.max_bytes` rather than a fixed previous buffer; whole-document inclusion and fail-closed validation remain.

- The earlier draft `YYYY.M.PATCH` notation is superseded. Use `YEAR.MAJOR.MINOR-dev` on master and `YEAR.MAJOR.MINOR.PATCH[-rc]` on `release/YEAR.MAJOR`; major is the line ordinal, and the month is in the note date. Initial policy adoption sets `2026.1.1-dev`. Consumers parsing the earlier version syntax must accept these exact forms and reject obsolete suffixes/final three-field forms; `BuildTools/engine_version.py` is the shared parser. See the [complete update checklist](../how-to/release/versioning.md#every-master-update), release-cut sequence and migration record before preparing any update.

- Documentation-manifest versioning policy now uses schema version `3` and declares `engine: {scheme: calver, source: VERSION, master_format: YEAR.MAJOR.MINOR-dev, release_format: YEAR.MAJOR.MINOR.PATCH[-rc]}`. Custom consumers regenerating these artifacts must include that policy and provide the Engine `VERSION` file. Rolling documentation still follows `master`.
- Reconfigure and rebuild native binaries to obtain the Engine identifiers. Project game versions, package/updater build hashes, runtime compatibility digests, ABI versions, and resource-schema versions keep their own contracts; this change requires no data migration or resource-schema bump.

## Earlier history

This maintained log begins with the adoption of Engine versioning. Earlier work is available in the [repository history](https://github.com/cvet/fonline/commits/master/) and the [revision-bound contract-change ledger](https://github.com/cvet/fonline/blob/master/Docs/contract-change-dispositions.json). They are audit evidence, not a reconstructed series of published Engine releases.
