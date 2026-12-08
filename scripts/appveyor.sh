#!/usr/bin/env bash
# One job of appveyor.yml: installs JOB_TARGET's toolchain and builds it.
#
# A build longer than a job's 60 minutes runs as parts (WDX_CI_PART=k/n). Each
# part builds until minute WDX_CI_STOP_MIN of its job, then uploads its build
# folder as build-handoff.tar.gz, and part k+1 carries on from it. The part
# that finishes packages the build, and the parts after it have nothing to do.
# When the last part runs out of time the job fails, asking for another part.
set -euo pipefail

die() { echo "appveyor.sh: $*" >&2; exit 1; }

src="$APPVEYOR_BUILD_FOLDER"
api=https://ci.appveyor.com/api
part="${WDX_CI_PART:-1/1}"
k="${part%/*}"
n="${part#*/}"
# appveyor.yml's init writes the job's start; the 60 minutes count from there.
start="$(cat "$HOME/.wdx-ci-start" 2>/dev/null || date +%s)"
deadline=$(( start + WDX_CI_STOP_MIN * 60 ))

case "$JOB_TARGET" in
    linux) build_dir=build;     target=WhiteoutFlakesStandalone; package=WhiteoutFlakes-linux-x86_64.tar.gz ;;
    wasm)  build_dir=build-web; target=wf_web;                   package=WhiteoutFlakes-wasm.tar.gz ;;
    *)     die "unknown JOB_TARGET '$JOB_TARGET'" ;;
esac

# Prints "<jobId> <status>" of part $1/n of JOB_TARGET in this build.
find_part() {
    curl -fsS --retry 3 "$api/projects/$APPVEYOR_ACCOUNT_NAME/$APPVEYOR_PROJECT_SLUG/build/$APPVEYOR_BUILD_VERSION" |
    python3 -c '
import json, sys
for job in json.load(sys.stdin)["build"]["jobs"]:
    # "Environment: JOB_TARGET=linux, WDX_CI_PART=1/4"
    env = dict(kv.split("=", 1) for kv in job["name"].split(": ", 1)[-1].split(", ") if "=" in kv)
    if env.get("JOB_TARGET") == sys.argv[1] and env.get("WDX_CI_PART") == sys.argv[2]:
        print(job["jobId"], job["status"])
        break
' "$JOB_TARGET" "$1/$n"
}

# ---- Part k-1: finished, or its build folder to resume -----------------------
resume=0
if [ "$k" -gt 1 ]; then
    prev=$(( k - 1 ))
    while :; do
        prev_job='' prev_status=''
        read -r prev_job prev_status <<< "$(find_part "$prev")" || true
        case "$prev_status" in
            success) break ;;
            queued|starting|running) sleep 30 ;;
            *) die "part $prev/$n of $JOB_TARGET ended '${prev_status:-missing}': nothing to carry on from" ;;
        esac
    done
    files="$(curl -fsS --retry 3 "$api/buildjobs/$prev_job/artifacts" |
             python3 -c 'import json, sys; print("\n".join(a["fileName"] for a in json.load(sys.stdin)))')"
    if grep -qx "$package" <<< "$files"; then
        echo "part $prev/$n ($prev_job) finished the build: nothing left to do"
        exit 0
    fi
    grep -qx build-handoff.tar.gz <<< "$files" ||
        die "part $prev/$n ($prev_job) uploaded neither $package nor build-handoff.tar.gz"
    curl -fsSL --retry 3 "$api/buildjobs/$prev_job/artifacts/build-handoff.tar.gz" -o "$HOME/build-handoff.tar.gz"
    resume=1
fi

# ---- Toolchain -----------------------------------------------------------------
git -C "$src" submodule update --init --recursive
sudo apt-get update
case "$JOB_TARGET" in
linux)
    # GLFW needs the X11 + Wayland headers, cubeb ALSA + PulseAudio, and
    # nativefiledialog GTK3 (as in linux-appimage.yml).
    sudo apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config \
        libxkbcommon-dev libwayland-dev wayland-protocols \
        libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libxext-dev \
        libgl1-mesa-dev mesa-vulkan-drivers \
        libasound2-dev libpulse-dev \
        libgtk-3-dev \
        software-properties-common wget file
    # Ubuntu 22.04 ships GCC 11, which cannot build the tree.
    sudo add-apt-repository -y ppa:ubuntu-toolchain-r/test
    sudo apt-get update
    sudo apt-get install -y gcc-15 g++-15
    mkdir -p "$HOME/vulkan-sdk"
    wget -q -O - "https://sdk.lunarg.com/sdk/download/$VULKAN_SDK_VERSION/linux/vulkansdk-linux-x86_64-$VULKAN_SDK_VERSION.tar.xz" |
        tar -xJ -C "$HOME/vulkan-sdk"
    export VULKAN_SDK="$HOME/vulkan-sdk/$VULKAN_SDK_VERSION/x86_64"
    test -f "$VULKAN_SDK/include/vulkan/vulkan.hpp"
    test -f "$VULKAN_SDK/include/vma/vk_mem_alloc.h"
    export PATH="$VULKAN_SDK/bin:$PATH"
    export LD_LIBRARY_PATH="$VULKAN_SDK/lib:${LD_LIBRARY_PATH:-}"
    toolchains=("$HOME/vulkan-sdk")
    ;;
wasm)
    sudo apt-get install -y --no-install-recommends build-essential cmake ninja-build pkg-config python3
    git clone --depth 1 https://github.com/emscripten-core/emsdk.git "$HOME/emsdk"
    "$HOME/emsdk/emsdk" install "$EMSCRIPTEN_VERSION"
    "$HOME/emsdk/emsdk" activate "$EMSCRIPTEN_VERSION"
    set +u
    source "$HOME/emsdk/emsdk_env.sh"
    set -u
    # The SDK's slangc is not installed here, so take Slang's own release: the
    # renderer's blit/line/capture shaders compile to SPIR-V + WGSL with it.
    mkdir -p "$HOME/slang"
    wget -q -O - "https://github.com/shader-slang/slang/releases/download/v$SLANG_VERSION/slang-$SLANG_VERSION-linux-x86_64-glibc-2.28.tar.gz" |
        tar -xz -C "$HOME/slang"
    test -x "$HOME/slang/bin/slangc"
    export PATH="$HOME/slang/bin:$PATH"
    toolchains=("$HOME/emsdk" "$HOME/slang")
    ;;
esac
cd "$src"

# ---- Configure, or lay part k-1's build folder over this checkout ---------------
if [ "$resume" = 1 ]; then
    if [ "$JOB_TARGET" = wasm ]; then
        # Every object depends on headers emcc writes into its cache on first
        # use (the sysroot, the emdawnwebgpu port); write them before dating
        # the emsdk back, or ninja finds them missing and rebuilds everything.
        printf 'int main() { return 0; }\n' > "$HOME/warm.cpp"
        em++ --use-port=emdawnwebgpu -c "$HOME/warm.cpp" -o "$HOME/warm.o"
    fi
    # ninja rebuilds whatever is newer than its outputs, and this checkout and
    # these toolchains are newer than part k-1's objects: date them back. The
    # tarball keeps part k-1's dates.
    find "$src" "${toolchains[@]}" -exec touch -h -t 202001010000 {} +
    tar -xzf "$HOME/build-handoff.tar.gz" -C "$src"
    rm "$HOME/build-handoff.tar.gz"
    echo "carrying on from part $prev/$n ($prev_job):" \
         "$(ninja -C "$build_dir" -n "$target" | grep -c '^\[' || true) steps left"
    # Why the first steps are dirty, should a resume rebuild far more than that.
    ninja -C "$build_dir" -d explain -n "$target" 2>&1 | grep -m 5 'ninja explain' || true
else
    flags=(-G Ninja -DCMAKE_BUILD_TYPE=Release
           -DWDX_BUILD_WC3_SHADERS=OFF -DWDX_USE_PREBUILT_SHADERS=ON
           -DWDX_BUILD_WC3_DEBUG_SHADERS=OFF -DWDX_ENABLE_TRACY=OFF
           -DWDX_BUILD_MAX_PLUGIN=OFF)
    case "$JOB_TARGET" in
        linux) CC=gcc-15 CXX=g++-15 cmake -S . -B "$build_dir" "${flags[@]}" ;;
        wasm)  emcmake cmake -S . -B "$build_dir" "${flags[@]}" ;;
    esac
fi

# ---- Build until the stop minute ---------------------------------------------
# ninja is run directly: on SIGINT it stops its compilers and drops their
# partial outputs, so the next part finds no half-written object.
ninja -C "$build_dir" "$target" &
pid=$!
while kill -0 "$pid" 2>/dev/null && [ "$(date +%s)" -lt "$deadline" ]; do
    sleep 10
done
stopped=0
if kill -0 "$pid" 2>/dev/null; then
    stopped=1
    kill -INT "$pid" 2>/dev/null || true
fi
status=0
wait "$pid" || status=$?
[ "$status" = 0 ] || [ "$stopped" = 1 ] || exit "$status"

if [ "$status" = 0 ]; then
    case "$JOB_TARGET" in
        linux) tar -C "$build_dir/standalone" -czf "$src/$package" . ;;
        # web/ is the served file set: wf-core.{js,wasm}, the wf-*.js modules,
        # hive_app.js, sw.js, index.html and shaders/.
        wasm)  tar -C "$build_dir" -czf "$src/$package" web ;;
    esac
    ls -l "$src/$package"
else
    left="$(ninja -C "$build_dir" -n "$target" | grep -c '^\[' || true)"
    [ "$k" -lt "$n" ] ||
        die "the last part ran out of time with $left steps left: give $JOB_TARGET another part in appveyor.yml"
    echo "minute $WDX_CI_STOP_MIN reached: $left steps left for part $(( k + 1 ))/$n"
    tar -C "$src" -cf - "$build_dir" | gzip -1 > "$src/build-handoff.tar.gz"
    ls -l "$src/build-handoff.tar.gz"
fi
