#!/usr/bin/env bash
# Builds the complete source package: the game's own code plus the exact
# sources of every library it uses (raylib 5.5, Lua 5.4.7, miniz 3.0.2,
# 7-Zip 25.01's C decoder, pl_mpeg, zstd 1.5.6, RapidJSON 297637b; the GHX library is in the repository), in third_party/,
# so it builds anywhere without internet.
#
#   tools/make_source_package.sh [out.zip]
#
# The libraries are cloned from GitHub, or copied from local checkouts given in
# GH_RAYLIB_DIR, GH_LUA_DIR, GH_MINIZ_DIR, GH_SEVENZIP_DIR, GH_PL_MPEG_DIR, GH_ZSTD_DIR and GH_RAPIDJSON_DIR.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
out="${1:-$root/build/GodsHand-complete-source.zip}"
case "$out" in /*) ;; *) out="$PWD/$out" ;; esac
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
stage="$tmp/GodsHand-source"
mkdir -p "$stage/third_party"

# The game: every tracked file of the current commit. The mod packs' songs
# and videos (modpacks/*/songs, in Git LFS) are left out: the archive would
# hold their LFS pointers only, and the packs are on the mods release.
git -C "$root" archive --format=tar HEAD | tar -x -C "$stage"
find "$stage/modpacks" \( -name '*.ogg' -o -name '*.mpg' \) -type f -delete 2>/dev/null || true

# name, local dir, repository, tag or commit
get() {
  local dest="$stage/third_party/$1"
  if [ -n "$2" ]; then
    cp -R "$2" "$dest"
  else
    git init -q "$dest"
    git -C "$dest" fetch -q --depth 1 "$3" "$4"
    git -C "$dest" checkout -q FETCH_HEAD
  fi
  rm -rf "$dest/.git"
}
get raylib "${GH_RAYLIB_DIR:-}" https://github.com/raysan5/raylib.git 5.5
get lua "${GH_LUA_DIR:-}" https://github.com/lua/lua.git v5.4.7
get miniz "${GH_MINIZ_DIR:-}" https://github.com/richgel999/miniz.git 3.0.2
get sevenzip "${GH_SEVENZIP_DIR:-}" https://github.com/ip7z/7zip.git 25.01
# 7-Zip: only its C decoder is built; the C++ program, assembly and docs stay out.
find "$stage/third_party/sevenzip" -mindepth 1 -maxdepth 1 ! -name C ! -name DOC -exec rm -rf {} +
get pl_mpeg "${GH_PL_MPEG_DIR:-}" https://github.com/phoboslab/pl_mpeg.git c871f2be022ece7ef4f64230b4fb8e1fb9eb6023
get zstd "${GH_ZSTD_DIR:-}" https://github.com/facebook/zstd.git v1.5.6
# zstd: only lib/ is built (its decompressor); its tests, programs and docs stay out.
rm -rf "$stage/third_party/zstd/"{tests,programs,contrib,doc,examples,zlibWrapper,build,.github}
# RapidJSON (header-only, GHX's JSON): only include/ is built.
get rapidjson "${GH_RAPIDJSON_DIR:-}" https://github.com/Tencent/rapidjson.git 297637bc0a0f00dc504dbc1a47ebdaa577f8ae19
find "$stage/third_party/rapidjson" -mindepth 1 -maxdepth 1 ! -name include ! -name license.txt ! -name readme.md -exec rm -rf {} +
# raylib's examples and IDE projects are not needed to build the game.
rm -rf "$stage/third_party/raylib/"{examples,projects,logo,parser}

cat > "$stage/third_party/README.txt" <<'EOF'
Libraries used by Pulseforge Rewrite, exactly as released by their authors.
CMakeLists.txt uses these folders automatically, so nothing is downloaded.

  raylib   5.5        window, input, audio, drawing      zlib license   https://www.raylib.com
  lua      5.4.7      mod scripts                        MIT license    https://www.lua.org
  miniz    3.0.2      installing mods from .zip          MIT license    https://github.com/richgel999/miniz
  sevenzip 25.01      installing mods from .7z           public domain  https://github.com/ip7z/7zip (its C/ folder: the LZMA SDK decoder)
  pl_mpeg  c871f2b    cutscene videos (MPEG-1)           MIT license    https://github.com/phoboslab/pl_mpeg
  zstd     1.5.6      reading .thr and .ghx charts       BSD license    https://github.com/facebook/zstd
  rapidjson 297637b   GHX's JSON (.ghx charts)           MIT license    https://github.com/Tencent/rapidjson

raylib's examples/, projects/, logo/ and parser/ folders, and zstd's tests/,
programs/, contrib/, doc/, examples/, zlibWrapper/ and build/, all of 7-Zip but its C/ and DOC/ folders, and all of RapidJSON but its include/ folder and license, were left out.

  ghx      11fc0bf    reading and writing .ghx charts    the engine owner's own GHX repository
                      (deatuamae67-crypto/ghx---gods-hand-extreme-chart): its
                      native reader and writer, with the changes and library stand-ins
                      listed in ghx/UPSTREAM.md. It is part of the game's
                      repository, not downloaded.
EOF

cat > "$stage/BUILDING.txt" <<'EOF'
Pulseforge Rewrite - complete source
====================================

Everything needed is in this folder: the game (src/, tests/, assets/) and the
libraries (third_party/). No internet connection is needed to build.

Windows, Linux, macOS
---------------------
Install CMake 3.20+ and a C++20 compiler (Visual Studio 2022, GCC 11+ or Clang 14+), then:

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

The game is build/godshand (Windows with Visual Studio: build\Release\godshand.exe),
with assets/, songs/ and mods/ next to it. build/gh_tests runs the test suite.

Linux also needs: libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev
libxi-dev libgl1-mesa-dev libasound2-dev

Android
-------
Install the Android SDK with platforms;android-34, build-tools;34.0.0 and
ndk;27.2.12479018, a JDK 17+, CMake, Ninja and zip, then:

    ANDROID_SDK=/path/to/android-sdk android/build_apk.sh

The APK is build/GodsHand-android.apk (arm64-v8a, armeabi-v7a and x86_64).
EOF

mkdir -p "$(dirname "$out")"
rm -f "$out"
(cd "$tmp" && zip -q -r -X "$out" GodsHand-source)
echo "Built $out ($(du -h "$out" | cut -f1))"
