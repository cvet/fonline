FOnline ThirdParty pruning notes

This vendored copy is based on the upstream meshoptimizer v1.3 release tag
(commit 9e1f07b159d3cb777f1c67ed31fc11fd117986f4) and is intentionally trimmed
for the engine build. When updating from upstream, remove these paths again
after copying the new version.

Removed paths:
- .github/
- demo/
- extern/
- gltf/
- js/
- tools/
- .clang-format
- .editorconfig
- .git-blame-ignore-revs
- .gitignore
- .prettierrc
- CMakeLists.txt
- CONTRIBUTING.md
- Makefile

The complete upstream core source directory is retained. The engine currently
builds only the allocator, vertex-cache optimizer, and vertex-fetch optimizer
translation units through BuildTools/cmake/stages/ThirdParty.cmake.
