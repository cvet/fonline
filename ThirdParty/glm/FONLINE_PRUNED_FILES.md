FOnline ThirdParty pruning notes

This vendored copy is intentionally trimmed for the engine build. When updating
from upstream, remove these paths again after copying the new version.

Removed paths:
- .github/
- cmake/
- doc/
- test/
- .gitignore
- CMakeLists.txt
- manual.md
- util/autoexp.txt
- util/autoexp.vc2010.dat
- util/usertype.dat

Local patches:
- `glm/detail/type_half.inl`: `detail::overflow()` reads its volatile once per
  statement (marked `(FOnline Patch)`); `f = f * f` is an unsequenced volatile
  access that current Clang reports in every translation unit that includes the header.

