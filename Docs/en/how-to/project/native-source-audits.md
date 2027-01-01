---
layout: default
title: Audit Native Source Rules in a Game Project
locale: en
document_id: project-native-source-audits
permalink: /Docs/en/how-to/project/native-source-audits.html
---

# Audit Native Source Rules in a Game Project

`BuildTools/native_source_audit.py` checks native C++ sources against the Engine coding contracts for allocation, smart pointers, local variables and the lifetime of server entities. The Engine runs it on its own `Source/` with an Engine-owned baseline; a game project runs the same command on its native extension directories with its own scopes and baseline, and keeps only a thin wrapper. This page shows the commands, the configuration and baseline formats, and how a project extends the audits without copying them.

## Source paths inspected

- `AGENTS.md`
- `BuildTools/native_source_audit.py`
- `BuildTools/native_source_audit/cli.py`
- `BuildTools/native_source_audit/common.py`
- `BuildTools/native_source_audit/allocator.py`
- `BuildTools/native_source_audit/smart_pointer.py`
- `BuildTools/native_source_audit/raw_pointer_ast.py`
- `BuildTools/native_source_audit/local_variables.py`
- `BuildTools/native_source_audit/explicit_local_types.py`
- `BuildTools/native_source_audit/entity_lifetime.py`
- `BuildTools/native_source_audit/entity_lifetime_ast.py`
- `BuildTools/native_source_audit/entity_lifetime_flow.py`
- `BuildTools/native_source_audit/entity_lifetime_locks.py`
- `BuildTools/native_source_audit/entity_lifetime_lock_findings.py`
- `BuildTools/native_source_audit/entity_lifetime_destruction.py`
- `BuildTools/native_source_audit/entity_lifetime_holders.py`
- `BuildTools/native_source_audit/entity_lifetime_bans.py`
- `BuildTools/native_source_audit/entity_lifetime_callbacks.py`
- `BuildTools/native_source_audit/entity_lifetime_memory.py`
- `BuildTools/native_source_audit/entity_lifetime_cover.py`
- `BuildTools/native_source_audit/entity_lifetime_views.py`
- `BuildTools/native_source_audit/entity_lifetime_promises.py`
- `BuildTools/native_source_audit/entity_lifetime_stirring.py`
- `BuildTools/native_source_audit/entity_lifetime_unfollowed.py`
- `BuildTools/native_source_audit/entity_lifetime_trust.py`
- `BuildTools/native_source_audit/entity_lifetime_self_check.py`
- `BuildTools/native_source_audit/clang_support.py`
- `BuildTools/native_source_audit/clang_audits.py`
- `BuildTools/native_source_audit/queries/redundant_local_const.query.in`
- `BuildTools/native_source_audit/queries/explicit_local_types.query.in`
- `BuildTools/audit_baselines/allocator.tsv`
- `BuildTools/audit_baselines/smart-pointer.tsv`
- `BuildTools/audit_baselines/entity-lifetime.tsv`
- `BuildTools/audit_baselines/entity-lifetime-self-check.tsv`
- `BuildTools/HelperCliInterface.json`
- `BuildTools/tests/test_native_source_audit.py`
- `BuildTools/tests/test_native_source_audit_smart_pointer.py`
- `BuildTools/tests/test_native_source_audit_clang.py`
- `BuildTools/tests/test_native_source_audit_entity_lifetime.py`
- `BuildTools/tests/test_native_source_audit_entity_locks.py`
- `BuildTools/tests/test_native_source_audit_entity_destruction.py`
- `BuildTools/tests/test_native_source_audit_entity_holders.py`
- `BuildTools/tests/test_native_source_audit_entity_bans.py`
- `BuildTools/tests/test_native_source_audit_entity_callbacks.py`
- `BuildTools/tests/test_native_source_audit_entity_memory.py`
- `BuildTools/tests/test_native_source_audit_entity_views.py`
- `BuildTools/tests/test_native_source_audit_entity_mutexes.py`
- `BuildTools/tests/test_native_source_audit_entity_shapes.py`
- `BuildTools/tests/test_native_source_audit_entity_trust.py`
- `BuildTools/tests/test_native_source_audit_entity_self_check.py`
- `Source/Common/Common.h`
- `Source/Essentials/Containers.h`
- `Source/Essentials/MemorySystem.h`
- `Source/Essentials/SmartPointers.h`
- `Docs/en/contributing/coding-contracts/smart-pointers.md`
- `Docs/en/contributing/coding-contracts/local-variables.md`
- `Docs/en/contributing/coding-contracts/entity-lifetime.md`
- `Docs/en/contributing/coding-contracts/exception-safety.md`
- `Docs/en/contributing/coding-contracts/nullability.md`
- `Docs/en/reference/native/essentials.md`
- `Docs/en/how-to/project/quality-gates.md`

## What each audit enforces

| Audit | Engine rule it enforces | Needs |
|---|---|---|
| `allocator` | Engine code allocates through the memory-system vocabulary: no `std::` containers, no `std::format`/`std::to_string` and no bare `malloc`/`free` family outside reviewed boundaries ([out-of-memory contract](../../contributing/coding-contracts/exception-safety.md#1-out-of-memory-is-not-a-recoverable-error), [allocation vocabulary](../../reference/native/essentials.md#allocation-vocabulary), "Memory/callables/platform" in `AGENTS.md`) | Python only |
| `smart-pointer` | `ptr`/`nptr` borrows, `unique_*`/`refcount_*` owners, no `std::` owners, no reference members, nullable checks before dereference, raw pointers only at recognized ABI shapes ([pointer contracts](../../contributing/coding-contracts/smart-pointers.md#contracts), [raw pointer allowlist](../../contributing/coding-contracts/smart-pointers.md#raw-pointer-allowlist), [script binding boundary](../../contributing/coding-contracts/smart-pointers.md#script-binding-boundary-fo_script_api), [nullability](../../contributing/coding-contracts/nullability.md)) | Python only |
| `smart-pointer-ast` | The same raw-pointer rule from the AST: raw pointer variables, fields, parameters and returns on newly added lines | Clang 20+ `clang-query`, `compile_commands.json` |
| `local-variables` | [Redundant local `const`](../../contributing/coding-contracts/local-variables.md#redundant-local-const) and [use after move](../../contributing/coding-contracts/local-variables.md#use-after-move) | Clang 20+ `clang-query` and `clang-tidy`, `compile_commands.json` |
| `explicit-local-types` | [Explicit simple local types](../../contributing/coding-contracts/local-variables.md#explicit-simple-local-types) instead of `auto` | Clang 20+ `clang-query`, `compile_commands.json` |
| `entity-lifetime` | Server code uses the data of an entity only under a lock that covers it, uses no entity that has ended, gives nothing new to one that is being destroyed, and follows no reference into entity data that may have changed. In every class of the server it also judges data with `FO_TSA_GUARDED_BY`, static variables, and callbacks that keep a bare `this` ([entity lifetime and cover](../../contributing/coding-contracts/entity-lifetime.md)) | libclang 20+ with the Python package `clang`, `compile_commands.json` or Visual Studio projects |

Class layout, `[[nodiscard]]` placement, braced initialization and blank-line grouping are not checked by these audits; they remain review rules. The text audits check stable syntax markers and do not replace compilation.

Run the two text audits before every commit that touches native code and in every CI run. Run the clang-based audits where a compilation database exists, at least in one CI lane.

## Run the audits

From a standalone Engine checkout the default scope is `Source`. Windows (PowerShell):

```powershell
py -3 BuildTools\native_source_audit.py allocator
py -3 BuildTools\native_source_audit.py smart-pointer
```

Linux:

```bash
python3 BuildTools/native_source_audit.py allocator
python3 BuildTools/native_source_audit.py smart-pointer
```

From a game project root with the Engine at `Engine/`, the default scope is still the Engine `Source`; pass the project directories explicitly or through a configuration file:

```powershell
py -3 Engine\BuildTools\native_source_audit.py allocator --scope Engine/Source --scope SourceExt
py -3 Engine\BuildTools\native_source_audit.py smart-pointer --config Tools/NativeAudits/native-audits.json
```

```bash
python3 Engine/BuildTools/native_source_audit.py allocator --scope Engine/Source --scope SourceExt
python3 Engine/BuildTools/native_source_audit.py smart-pointer --config Tools/NativeAudits/native-audits.json
```

The clang-based audits need a directory with `compile_commands.json`, for example a CMake build configured with `CMAKE_EXPORT_COMPILE_COMMANDS=ON` and a Clang compiler, after code generation has produced the generated headers:

```bash
python3 Engine/BuildTools/native_source_audit.py local-variables --scope SourceExt --compilation-database Build/ClangAnalysis
python3 Engine/BuildTools/native_source_audit.py explicit-local-types --scope SourceExt --compilation-database Build/ClangAnalysis
python3 Engine/BuildTools/native_source_audit.py smart-pointer-ast --scope SourceExt --compilation-database Build/ClangAnalysis --diff-base origin/main
```

Without `clang-query`/`clang-tidy` (found through `--clang-query`, `--clang-tidy`, `FO_CLANG_QUERY`, `FO_CLANG_TIDY` or `PATH`) or without the compilation database, these audits print `skipped: <reason>` and exit 0. Add `--require-tooling` in the CI lane that provisions Clang so a missing tool fails instead. `smart-pointer-ast --diff-base` compares one git repository; run it from the repository that owns the scopes, because Engine files in a submodule are not part of the project's diff. `smart-pointer-ast` reads both the GNU location form `file:line:column:` and the MSVC form `file(line,column):` that `clang-query` prints for a database built with the MSVC driver, and reports a declaration that several bindings of one match name only once.

### Entity lifetime audit

`entity-lifetime` proves that native server code keeps to the
[rules for entities](../../contributing/coding-contracts/entity-lifetime.md): entity methods themselves check nothing at run
time. A proof needs every caller, so the audit parses every native file that handles server entities: pass the Engine
sources together with the project extensions. It needs code generation and the managed runtime headers
(`CodeGeneration`, `SetupManagedRuntime`), but no built application.

```bash
python3 -m pip install "clang==21.1.7"
python3 Engine/BuildTools/native_source_audit.py entity-lifetime --scope Engine/Source --scope SourceExt --compilation-database Build/ClangAnalysis --self-check --jobs 8
```

- The analysis uses libclang through its Python bindings. libclang comes with the Clang package; `--libclang` or
  `FO_LIBCLANG` names another one. The bindings may be newer than the library.
- `--compilation-database` accepts a directory with `compile_commands.json` or the build directory of a Visual Studio
  generator, whose project files hold the same options.
- Configure that build with `FO_UNITY_BUILD=OFF`. A unity build lists the combined files instead of the real ones, and the
  audit fails because it cannot find the sources.
- `--mode apply` writes and removes `FO_LTA_RUNS_SCRIPTS`. Run it over the whole server, not over a part of it.
- `--self-check` also removes, one at a time, every call that takes or checks the lock of an entity and every check of the
  kind "if the entity has ended, leave" behind scripts or a wait. It reports each one whose removal no proof notices, neither
  in the function itself nor in whoever calls it (`UnnoticedLockRemoval`, `UnnoticedCheckRemoval`). Such a line either protects
  nothing or shows that the audit became blind. Remove it, or say in a row of `entity-lifetime-self-check.tsv` why it stays.
  A condition about several entities loses the questions about one of them at a time. Functions in the table `PROMISES` are
  left out. A run over some files (`--unit-pattern`) looks only at the questions and never calls a row out of date.
- A file that cannot be parsed fails the audit, and so does code that is too deep for the analysis. An unread file would
  look like a clean one.
- Parsing takes up to 700 MB per job, the proofs up to 2 GB in one process. The whole server takes about ten minutes on a
  workstation with eight jobs.

What its findings mean:

| Finding | Meaning |
|---|---|
| `UnprovenEntityLock` | Data of an entity are used, or an operation that needs its lock is called, and no lock is proved to be held. The same goes for data with `FO_TSA_GUARDED_BY` and their mutex. This is a possible data race |
| `UncheckedEntityAfterScripts` | An entity is used after scripts could have ended it |
| `EntityDuringDestruction` | An entity may get something new after its destruction has begun |
| `StaleEntityView` | The code goes on along a reference, an iterator or a loop into the data of an entity that may have changed since |
| `HolderListMismatch` | A list and the holder of an entity disagree at some moment, so a lock may not cover what the list names |
| `UnheldEntityReference` | A field names an entity, or a callback that runs later names its object, without a counted reference |
| `WorldChangeWithoutBanCheck` | A script can change the world in the middle of native work |
| `RedundantEntityAccessCheck` | The code asks at run time for a lock that is proved to be held, and the entity is known to live there |
| `MissingRequiresCoverMark`, `RedundantRequiresCoverMark`, `UnprovenProvidesCoverMark` | A cover mark says something else than the code of the function |
| `RedundantOwnershipTag` | A script export that returns a list has the tag `PassOwnership`, which does nothing there: a list holds counted handles |
| `MissingRunsScriptsMark`, `RedundantRunsScriptsMark` | `FO_LTA_RUNS_SCRIPTS` is missing or needless; `--mode apply` corrects it |
| `ScriptsInNoScriptsCallback` | A callback that promises to run no scripts runs one |
| `MisleadingDeferredMark` | A callback runs at once although `FO_DEFERRED` says later, or the other way round |
| `LambdaOutsideFunction` | A lambda belongs to no function, so nothing can be said about it |
| `UnfollowedEntityCode` | The audit cannot read this code, so it proves nothing here. [Write it in another form](../../contributing/coding-contracts/entity-lifetime.md#write-code-that-the-audit-can-follow) |
| `HandCountedEntity` | A reference of an entity is counted by hand. Use a counted handle, or read the place and add a row with the reason |
| `UnreviewedTrustedCode` | A function that the proofs rely on has changed since somebody read it, or it is gone |
| `InvalidLifetimeSuppression`, `UnusedLifetimeSuppression` | A suppression has no reason, is not allowed for its rule or suppresses nothing |

The finding names the place, the entity and the call that lost the state. Correct the code there: take the lock, ask the
entity after the scripts, read the data again, or change the order. A finding about a list, a holder or a missing lock may
stand in a caller, the first one that cannot settle the state; look for the mistake in what it calls, too. Only
`UncheckedEntityAfterScripts` and `ScriptsInNoScriptsCallback` accept a suppression, a comment `FO_LTA_SUPPRESS: <reason>`
on the line or right above it.

Two findings ask for a reader instead of a correction. The code of a row for `HandCountedEntity` in `entity-lifetime.tsv` and a
row of the table `PROMISES` in `entity_lifetime_trust.py` both hold a mark that is made from the text of the function. After a
change read the function again: does the reason, or the promise, still hold? If it does, write the new mark into the row: the
message of `UnreviewedTrustedCode` names it, and for `HandCountedEntity` it stands in the row that `--emit-baseline` writes.
If it does not, correct the code. Never copy the new mark without reading.

Useful options common to every audit:

| Option | Effect |
|---|---|
| `--root` | Directory that scopes, exclude patterns, reports, configuration and project baselines are relative to; default is the current directory |
| `--scope` | File or directory to audit; repeatable; replaces the configuration `scopes` |
| `--exclude` | fnmatch pattern on root-relative paths; `*` also crosses `/`; a pattern ending in `/` skips a subtree; repeatable and added to the configuration list |
| `--baseline` | Additional project baseline; repeatable |
| `--no-engine-baseline` | Shows every Engine finding, including reviewed ones |
| `--report` | Writes remaining findings and stale rows as TSV |
| `--emit-baseline` | Writes candidate baseline rows for the remaining findings, with an empty reason column |
| `--fail-on` | Text audits only: `error` (default), `warning` or `none` |
| `--mode` | Clang audits: `check` (default) fails on any active finding, `report` never fails, `apply` rewrites sources (`local-variables` needs `--checks redundant-local-const`; `entity-lifetime` writes only `FO_LTA_RUNS_SCRIPTS`) |

The exact option list is in the generated [helper CLI reference](../../reference/helper-cli/index.md).

## Exit codes

| Code | Meaning |
|---|---|
| 0 | No failing finding and no stale baseline row, or a clang-based audit skipped because tooling was missing |
| 1 | At least one finding at or above the failure threshold, or a stale baseline row |
| 2 | Invalid invocation, configuration or baseline, a scope outside `--root`, a missing scope, a Clang tool failure, or missing tooling with `--require-tooling` |

## Configure scopes and options

A configuration file keeps the project's choices out of command lines. All paths in it are relative to `--root`, and unknown keys fail:

```json
{
  "schema_version": 1,
  "scopes": ["Engine/Source", "SourceExt"],
  "exclude": ["SourceExt/vendor-*/"],
  "baselines": {
    "allocator": ["Tools/NativeAudits/allocator.tsv"],
    "smart-pointer": ["Tools/NativeAudits/smart-pointer.tsv"]
  },
  "compilation_database": "Build/ClangAnalysis",
  "smart_pointer": {
    "raw_return_guarded_files": ["SourceExt/JsonBridge.cpp"],
    "abi_line_patterns": ["\\bProjectSdkCallback\\b"],
    "nullable_factory_names": ["projectsdk_open_[A-Za-z0-9_]*"]
  }
}
```

- `scopes` and `exclude` select files; exclude vendored and third-party trees here rather than baselining them.
- `baselines` maps an audit name to project baseline files; every listed file must exist (a header-only file is valid).
- `compilation_database` is the directory with `compile_commands.json` for the clang-based audits.
- `smart_pointer.raw_return_guarded_files` adds project files in which a direct `return wrapper.get();` must go through a named `Return*`/`BorrowScript*` boundary, as the Engine script method files do.
- `smart_pointer.abi_line_patterns` adds regular expressions for project ABI shapes (callbacks, exported C entry points); matching raw-pointer lines are classified as ABI markers instead of ordinary raw pointers.
- `smart_pointer.nullable_factory_names` adds nullable C factory names of project libraries; adopting their result directly into a non-null `unique_del_ptr<T>` fails.

Rules that name Engine files (for example the allocator owners `Source/Essentials/Containers.h` and `MemorySystem.*`, or the reviewed `optional<refcount_ptr<T>>` load contracts) apply only to files under the Engine `Source` directory. Every other file is project code and follows the strict null-style rules and the split `FO_NAMESPACE` script implementation check.

## Write and review baselines

A baseline is a UTF-8 TSV file with a fixed header and four non-empty columns:

```text
path	rule	code	reason
SourceExt/JsonBridge.cpp	StdContainerType	return std::string {"name"};	nlohmann::json returns std::string; converted at this boundary only.
SourceExt/Json/	StdContainerType	*	Translation layer whose whole job is building nlohmann::json values.
```

- `path` is a file, or a directory ending in `/` that covers its subtree. Project baselines are relative to `--root`; the Engine baseline `BuildTools/audit_baselines/<audit>.tsv` is relative to the Engine root and is translated, so it also applies when the Engine is scanned as `Engine/Source`.
- `rule` is the rule name from the finding.
- `code` is the source line with whitespace collapsed, matched independently of the line number so unrelated edits do not invalidate the row; `*` accepts any line of that rule in the path.
- `reason` explains why the site is correct. A row without a reason is rejected.

A row inside the audited scopes that matches no finding is reported as `StaleBaselineEntry` and fails, so a fixed site removes its row in the same change. Rows outside the current scopes are not checked, which lets a project run only `SourceExt` without tripping on Engine rows.

To add a row, inspect the code behind the finding first, then generate a candidate and write the reason:

```bash
python3 Engine/BuildTools/native_source_audit.py allocator --config Tools/NativeAudits/native-audits.json --emit-baseline Workspace/allocator-candidates.tsv
```

Copy only the reviewed rows into the project baseline and fill in the reason column. Prefer exact `code` rows; use `*` and directory rows for a whole translation layer whose purpose is the boundary. Clang audits also accept the in-source markers `FO_REDUNDANT_CONST_SUPPRESS: <reason>` and `FO_USE_AFTER_MOVE_SUPPRESS: <reason>` described in [local variables](../../contributing/coding-contracts/local-variables.md#use-after-move), and `FO_LTA_SUPPRESS: <reason>` described in [entity lifetime](../../contributing/coding-contracts/entity-lifetime.md#keep-a-reviewed-exception-in-the-code).

## Wire it into a local task and CI

Call the same command, or the project wrapper below, from the local aggregate task and from CI, in the "analyze" stage described in [quality gates](quality-gates.md#order-the-aggregate-route). The text audits need no build, so they run early on any runner with Python 3.12+. Put the clang-based audits after configure and code generation in the lane that has Clang 20+, with `--require-tooling`. Keep `--report` output as a CI artifact when a run fails.

## Extend it in a project

Keep only project data and a thin wrapper in the project; do not copy the audit code.

1. Add `Tools/NativeAudits/native-audits.json` (the name is a project choice) with the scopes, exclude patterns, baselines and smart-pointer options shown above.
2. Add one baseline per audit next to it, each starting with the header line; every row carries its reason in the same line, so a reviewer sees both together.
3. Add a wrapper that calls the Engine tool for each audit and returns the worst exit code:

```python
"""Run the Engine native source audits with this project's scopes and baselines."""

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ENGINE_TOOL = ROOT / 'Engine' / 'BuildTools' / 'native_source_audit.py'
CONFIG = 'Tools/NativeAudits/native-audits.json'
AUDITS = ('allocator', 'smart-pointer', 'local-variables', 'explicit-local-types', 'entity-lifetime')


def main() -> int:
    worst = 0

    for audit in AUDITS:
        command = [sys.executable, str(ENGINE_TOOL), audit, '--root', str(ROOT), '--config', CONFIG, *sys.argv[1:]]
        worst = max(worst, subprocess.run(command, check=False).returncode)

    return worst


if __name__ == '__main__':
    sys.exit(main())
```

4. Put project-specific rules (for example a ban on a game-only API) in a separate project checker next to the wrapper with its own tests. Do not add them to the Engine audit, and do not hide an Engine rule finding in a project checker.
5. Scanning `Engine/Source` from the project is optional: the Engine CI already runs the text audits with the Engine baseline at every Engine revision. Keep it when the project wants a local proof after an Engine update.

A project that kept its own earlier copy of these audits migrates in one change: move the rows about project files from its old exception or allowlist files into the new four-column baselines (one row per rule, `*` for former whole-file exemptions, the old classification folded into the reason), drop rows about Engine files because the Engine baseline owns them, move vendored-directory prefixes into `exclude`, replace the old commands in tasks and CI with the wrapper, delete the copied tools and their self-tests, and run the wrapper until it exits 0 with no stale rows.

## Validation checklist

- `allocator` and `smart-pointer` exit 0 on the project scopes with the project baselines, and on the Engine `Source` with the Engine baseline.
- Every baseline row has a reason, and no `StaleBaselineEntry` is reported.
- Vendored and third-party directories are excluded in the configuration, not baselined.
- The clang-based audits run in at least one CI lane with `--require-tooling`, after code generation, against a `compile_commands.json` with one real parse per translation unit.
- `entity-lifetime --self-check` exits 0 over the Engine `Source` and the project extensions together, from a build without
  unity files.
- `smart-pointer-ast --diff-base` runs from the repository that owns the audited files.
- The wrapper returns a non-zero code when any audit fails, and the local task and CI call the same wrapper.
