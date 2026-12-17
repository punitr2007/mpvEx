#!/bin/bash -e
# Usage: build-libs.sh <arm64|x86_64> [--clean]
# Builds LGPL libmpv + FFmpeg (with the svpflow filter) with Vulkan for one ABI.
. "$(dirname "$0")/env.sh"
ARCH=${1:?arch (arm64|x86_64)}; CLEAN=${2:-}
ABI=$(abi_of "$ARCH")
mkdir -p "$WORK"
if [ ! -d "$WORK/src/.git" ]; then
  git clone "$COMMUNITY_URL" "$WORK/src"
  git -C "$WORK/src" checkout "$COMMUNITY_COMMIT"
fi
if ! grep -q "Dgpl=false" "$BS/scripts/mpv.sh"; then
  git -C "$WORK/src" apply "$REPO_ROOT/native/build/buildscripts.patch"
fi
mkdir -p "$BS/sdk/bin" "$BS/deps/shaderc"
ln -sfn "$ANDROID_SDK_DIR" "$BS/sdk/android-sdk-linux"
[ -e "$BS/sdk/bin/gas-preprocessor.pl" ] || { wget -q https://github.com/FFmpeg/gas-preprocessor/raw/master/gas-preprocessor.pl -O "$BS/sdk/bin/gas-preprocessor.pl"; chmod +x "$BS/sdk/bin/gas-preprocessor.pl"; }
[ -d "$BS/deps/mpv" ] || (cd "$BS" && ./include/download-deps.sh)
[ -x "$WORK/venv/bin/python" ] || { /usr/bin/python3 -m venv --system-site-packages "$WORK/venv"; "$WORK/venv/bin/pip" -q install jsonschema; }
"$REPO_ROOT/native/build/apply-filter.sh" "$BS/deps/ffmpeg"
cd "$BS"
export PATH="$WORK/venv/bin:$PATH" cores=$JOBS
if [ "$CLEAN" = "--clean" ]; then
  ./build.sh --arch "$ARCH" -n --clean ffmpeg
  ./build.sh --arch "$ARCH" -n --clean mpv
else
  ./build.sh --arch "$ARCH" mpv
fi
echo "libraries in $BS/prefix/$ABI/lib"
