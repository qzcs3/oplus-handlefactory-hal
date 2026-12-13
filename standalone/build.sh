#!/usr/bin/env bash
# Standalone build for the OPlus HandleFactory V1 HAL (A52s adaptation).
#
# Produces an arm64 vendor binary:
#   vendor.oplus.hardware.handlefactory-V1-service
# plus its init .rc and VINTF manifest fragment (donor-exact: no <version>).
#
# Toolchain: Android NDK 27 + SDK build-tools 34 aidl (the pair the ROM uses).
# Links only against LL-NDK libraries (libbinder_ndk.so from the vendor image,
# liblog/libdl/libc) with a static libc++.
#
# ScopedFileDescriptor note: SDK aidl cannot generate the AOSP builtin
# android.os.ScopedFileDescriptor (the NDK backend rejects FileDescriptor).
# We generate from an empty stub definition so SDK aidl accepts the interface,
# then OVERWRITE the generated ScopedFileDescriptor.{h,cpp} with the
# hand-written src/fd_patch versions, whose wire format is a raw parcel fd --
# byte-identical to what the donor BpHandleFactory::getHandle reads.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
ROM_TREE="$(cd "$ROOT/../../../target" && pwd)"
BUILD="$HERE/build"
DIST="$HERE/dist"
API=30
V1_VERSION=1
V1_HASH=5d3d9c5a4b59928ff8c1cc7ab4e36839ccf91929

find_ndk() {
    local c
    for c in "${NDK:-}" "${ANDROID_NDK_ROOT:-}" "${ANDROID_NDK_HOME:-}" \
             /home/spize/dev/Android/Sdk/ndk/27.0.12077973 \
             /home/spize/dev/Android/Sdk/ndk/28.2.13676358 \
             /opt/android-sdk/ndk/27.3.13750724; do
        [ -n "$c" ] || continue
        if [ -x "$c/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API}-clang++" ]; then
            echo "$c/toolchains/llvm/prebuilt/linux-x86_64"; return 0
        fi
        if [ -x "$c/bin/aarch64-linux-android${API}-clang++" ]; then
            echo "$c"; return 0
        fi
    done
    return 1
}

find_aidl() {
    local c
    for c in "${AIDL:-}" \
             /home/spize/dev/Android/Sdk/build-tools/34.0.0/aidl \
             /home/spize/dev/Android/Sdk/build-tools/35.0.0/aidl \
             /opt/android-sdk/build-tools/34.0.0/aidl; do
        [ -n "$c" ] || continue
        [ -x "$c" ] && { echo "$c"; return 0; }
    done
    return 1
}

find_libbinder_ndk() {
    local c
    for c in "${LIBBINDER_NDK:-}" "${BINDER_LIB:-}" \
             "$ROM_TREE/system/system/lib64/libbinder_ndk.so" \
             "$ROM_TREE/vendor/lib64/libbinder_ndk.so"; do
        [ -n "$c" ] || continue
        [ -f "$c" ] || continue
        if "$TOOLCHAIN/bin/llvm-nm" -D --defined-only "$c" 2>/dev/null | grep -q AServiceManager_addService; then
            echo "$c"; return 0
        fi
    done
    return 1
}

TOOLCHAIN="$(find_ndk)" || { echo "ERROR: NDK 27 toolchain not found (set NDK=...)"; exit 1; }
AIDL_BIN="$(find_aidl)" || { echo "ERROR: SDK aidl 34 not found (set AIDL=...)"; exit 1; }
LIBBINDER_NDK_PATH="$(find_libbinder_ndk)" || { echo "ERROR: LL-NDK libbinder_ndk.so not found"; exit 1; }

CXX="$TOOLCHAIN/bin/aarch64-linux-android${API}-clang++"
LLVM_STRIP="$TOOLCHAIN/bin/llvm-strip"
SYSROOT="$TOOLCHAIN/sysroot"
GEN="$BUILD/aidl_gen"
OBJ="$BUILD/obj"
OUTDIR="$DIST/vendor/bin/hw"
BINARY="vendor.oplus.hardware.handlefactory-V1-service"

echo "toolchain : $TOOLCHAIN"
echo "aidl      : $AIDL_BIN"
echo "binder lib: $LIBBINDER_NDK_PATH"
echo "api       : $API"
echo "interface : V1 ($V1_HASH)"

rm -rf "$BUILD" "$DIST"
mkdir -p "$GEN" "$OBJ" "$OUTDIR" "$DIST/vendor/etc/init" "$DIST/vendor/etc/vintf/manifest"

echo "== generating AIDL V1 stubs =="
"$AIDL_BIN" --lang=ndk --structured --stability=vintf \
    --version="$V1_VERSION" --hash="$V1_HASH" \
    -I "$ROOT/aidl" \
    --header_out="$GEN" \
    -o "$GEN" \
    "$ROOT/aidl/vendor/oplus/hardware/handlefactory/IHandleFactory.aidl" \
    "$ROOT/aidl/vendor/oplus/hardware/handlefactory/HandleFactoryRet.aidl" \
    "$ROOT/aidl/android/os/ScopedFileDescriptor.aidl"

echo "== patching generated ScopedFileDescriptor (raw parcel fd wire format) =="
cp "$ROOT/src/fd_patch/ScopedFileDescriptor.h" "$GEN/aidl/android/os/ScopedFileDescriptor.h"
cp "$ROOT/src/fd_patch/ScopedFileDescriptor.cpp" "$GEN/android/os/ScopedFileDescriptor.cpp"

COMMON_FLAGS=(
    --target=aarch64-linux-android${API}
    -std=c++20 -fno-exceptions -fno-rtti -fPIC -fvisibility=hidden
    -ffunction-sections -fdata-sections -DBINDER_STABILITY_SUPPORT -O2
    -I"$ROOT/include" -I"$ROOT/src" -I"$ROOT/src/compat_include" -I"$GEN"
    --sysroot="$SYSROOT"
)
STRICT_FLAGS=(-Wall -Wextra -Werror -Wno-unused-parameter -Wno-deprecated-declarations)

echo "== compiling =="
OWN_SOURCES=(
    "$ROOT/src/HandleNodeBackend.cpp"
    "$ROOT/src/HandleFactoryService.cpp"
)
i=0
OBJS=()
for src in "${OWN_SOURCES[@]}"; do
    obj="$OBJ/own_$i.o"; i=$((i+1))
    "$CXX" "${COMMON_FLAGS[@]}" "${STRICT_FLAGS[@]}" -c "$src" -o "$obj"
    OBJS+=("$obj")
done

i=0
while IFS= read -r src; do
    obj="$OBJ/gen_$i.o"; i=$((i+1))
    "$CXX" "${COMMON_FLAGS[@]}" -Wno-deprecated-declarations -c "$src" -o "$obj"
    OBJS+=("$obj")
done < <(find "$GEN" -name '*.cpp' | sort)

echo "== linking =="
BINDER_DIR="$(dirname "$LIBBINDER_NDK_PATH")"
"$CXX" "${COMMON_FLAGS[@]}" -fPIC -pie \
    -Wl,-z,relro,-z,now -Wl,--gc-sections -Wl,--as-needed -Wl,--no-undefined \
    "${OBJS[@]}" \
    "$SYSROOT/usr/lib/aarch64-linux-android/libc++_static.a" \
    "$SYSROOT/usr/lib/aarch64-linux-android/libc++abi.a" \
    -L"$BINDER_DIR" -Wl,--no-as-needed -lbinder_ndk -llog -Wl,--as-needed -ldl \
    -o "$OUTDIR/$BINARY"
"$LLVM_STRIP" --strip-unneeded "$OUTDIR/$BINARY"

echo "== emitting init rc + vintf manifest =="
cat > "$DIST/vendor/etc/init/vendor.oplus.hardware.handlefactory-V1-service.rc" <<'EOF'
service vendor.handlefactory-aidl-1 /vendor/bin/hw/vendor.oplus.hardware.handlefactory-V1-service
    class hal
    user system
    group system root
    interface aidl vendor.oplus.hardware.handlefactory.IHandleFactory/default
EOF
# Donor-exact manifest: no <version> element.
cat > "$DIST/vendor/etc/vintf/manifest/manifest_handlefactory_aidl.xml" <<'EOF'
<manifest version="1.0" type="device">
    <hal format="aidl">
        <name>vendor.oplus.hardware.handlefactory</name>
        <fqname>IHandleFactory/default</fqname>
    </hal>
</manifest>
EOF

echo "== host unit tests (mock nodes only) =="
HOST_CC=""
for c in g++ clang++ "$TOOLCHAIN/bin/clang++"; do
    if [ -x "$c" ] || command -v "$c" >/dev/null 2>&1; then HOST_CC="$c"; break; fi
done
HOST_BIN="$BUILD/handlefactory_test_host"
if [ -n "$HOST_CC" ]; then
    if "$HOST_CC" -std=c++20 -Wall -Wextra -Werror -pthread -O2 \
            -I"$ROOT/src" \
            "$ROOT/src/HandleNodeBackend.cpp" \
            "$ROOT/standalone/tests/handlefactory_test.cpp" \
            -o "$HOST_BIN" 2>/dev/null; then
        "$HOST_BIN"
    else
        "$HOST_CC" -std=c++20 -Wall -Wextra -Werror -pthread -O2 \
            -I"$ROOT/src" \
            "$ROOT/src/HandleNodeBackend.cpp" \
            "$ROOT/standalone/tests/handlefactory_test.cpp" \
            -o "$HOST_BIN"
        "$HOST_BIN"
    fi
else
    echo "SKIP  no host compiler found"
fi

echo "== verifying artifact =="
"$HERE/verify.sh" "$OUTDIR/$BINARY"

echo "OK: $OUTDIR/$BINARY"
