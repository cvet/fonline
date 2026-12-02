FOnline ThirdParty pruning notes

This vendored copy is intentionally trimmed for the engine build. When updating
from upstream, remove these paths again after copying the new version.

Removed paths:
- .github/
- .omp/
- .vscode/
- capture/
- csvexport/
- doc/
- dtl/
- examples/
- extra/
- getopt/
- import/
- icon/
- manual/
- merge/
- monitor/
- profiler/
- python/
- server/
- test/
- tests/
- update/
- util/

Local patches:
- `CMakeLists.txt`: the public `WINVER=0x0A00` and `_WIN32_WINNT=0x0A00` definitions of the
  GNU/Clang branch are limited to MinGW builds (marked `(FOnline Patch)`). Upstream also
  applies them to clang-cl, where they override the Windows target version of the embedding
  engine for every consumer of the client.

