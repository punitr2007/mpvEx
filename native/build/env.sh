# Shared settings for the native build scripts. Source, do not execute.
export REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
export WORK="${WORK:-$HOME/Local_Codebase/Projects/libmpv-build}"   # 2-3 GB of sources and build output, kept out of the repo
export COMMUNITY_URL="https://github.com/jarnedemeulemeester/libmpv-android"
export COMMUNITY_COMMIT="89ed62f"        # buildscripts.patch applies on top of this
export ANDROID_SDK_DIR="${ANDROID_SDK_DIR:-$HOME/Android/Sdk}"
export NDK_VERSION="28.2.13676358"
export JOBS="${JOBS:-6}"
export BS="$WORK/src/buildscripts"
abi_of() { case "$1" in arm64) echo arm64-v8a;; x86_64) echo x86_64;; *) echo "unsupported arch $1" >&2; return 1;; esac; }
