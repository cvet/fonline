FOnline ThirdParty pruning notes

This vendored copy is intentionally trimmed for the engine build. When updating
from upstream, remove these paths again after copying the new version.

Removed paths:
- .github/
- android-project/app/jni/
- android-project/app/src/main/res/
- android-project/gradle/
- build-scripts/
- cmake/test/
- docs/
- examples/
- test/
- src/test/
- src/hidapi/documentation/
- src/hidapi/doxygen/
- src/hidapi/hidtest/
- src/hidapi/testgui/
- src/hidapi/windows/test/
- src/hidapi/windows/pp_data_dump/CMakeLists.txt
- src/hidapi/windows/pp_data_dump/pp_data_dump.c
- VisualC/
- VisualC-GDK/
- Xcode/
- .clang-format
- .clang-tidy
- .editorconfig
- .gitignore
- .wikiheaders-options
- .git-hash
- REVISION.txt
- Android.mk
- AGENTS.md
- android-project/app/build.gradle
- android-project/app/src/main/AndroidManifest.xml
- android-project/build.gradle
- android-project/gradle.properties
- android-project/gradlew
- android-project/gradlew.bat
- android-project/settings.gradle
- BUGS.txt
- CLAUDE.md
- src/hidapi/BUILD.autotools.md
- src/hidapi/BUILD.cmake.md
- src/hidapi/BUILD.md
- src/hidapi/HACKING.txt
- src/hidapi/Makefile.am
- src/hidapi/bootstrap
- src/hidapi/configure.ac
- src/hidapi/libusb/Makefile-manual
- src/hidapi/libusb/Makefile.am
- src/hidapi/libusb/Makefile.freebsd
- src/hidapi/libusb/Makefile.haiku
- src/hidapi/libusb/Makefile.linux
- src/hidapi/linux/Makefile-manual
- src/hidapi/linux/Makefile.am
- src/hidapi/mac/Makefile-manual
- src/hidapi/mac/Makefile.am
- src/hidapi/meson.build
- src/hidapi/subprojects/hidapi_build_cmake/CMakeLists.txt
- src/hidapi/windows/Makefile-manual
- src/hidapi/windows/Makefile.am
- src/hidapi/windows/Makefile.mingw
- src/hidapi/windows/hidapi.sln
- src/hidapi/windows/hidapi.vcproj
- src/hidapi/windows/hidapi.vcxproj
- src/hidapi/windows/hidtest.vcproj
- src/hidapi/windows/hidtest.vcxproj
- include/SDL3/SDL_test*.h
- src/render/gpu/shaders/*.hlsl

Local patches:
- The Java glue copied to `BuildTools/android-project/` adds a class-level
  `@SuppressWarnings("deprecation")` to keep the Gradle build warning-free. The
  copy in this directory is unmodified.
