#!/usr/bin/env bash
# Offline verification of the built HandleFactory V1 service binary.
# Checks: ELF/PIE, LL-NDK-only deps, VINTF stability import, interface
# descriptor/hash/instance strings, backend node strings, forbidden legacy
# strings, BpHandleFactory ABI parity vs the donor V1-ndk.so, manifest shape.
#
# Bp parity whitelist (documented, wire-identical): the donor Bp getHandle
# takes ::ndk::ScopedFileDescriptor*; ours takes the generated
# ::aidl::android::os::ScopedFileDescriptor* whose patched writeToParcel
# writes a raw parcel fd -- exactly what the donor Bp reads. Both mangled
# substrings are normalized to PFD before diffing. Everything else must match.
set -uo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
BIN="${1:-$HERE/dist/vendor/bin/hw/vendor.oplus.hardware.handlefactory-V1-service}"
GEN_OBJ_DIR="$HERE/build/obj"
DONOR_SO="$ROOT/../../Decompilation/oplus-handlefactory/oplus-handlefactory_V1/bin/vendor.oplus.hardware.handlefactory-V1-ndk.so"
MANIFEST="$HERE/dist/vendor/etc/vintf/manifest/manifest_handlefactory_aidl.xml"
OBJDUMP=""
for c in /home/spize/dev/Android/Sdk/ndk/27.0.12077973/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm \
         /home/spize/dev/Android/Sdk/ndk/28.2.13676358/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm; do
    [ -x "$c" ] && { OBJDUMP="$c"; break; }
done
[ -z "$OBJDUMP" ] && OBJDUMP="$(command -v llvm-nm || true)"

fail=0
check() { # check <description> <condition...>
    local desc="$1"; shift
    if "$@"; then echo "PASS  $desc"; else echo "FAIL  $desc"; fail=1; fi
}

echo "== artifact =="
ls -l "$BIN"
file "$BIN"
check "ELF64 AArch64 PIE" bash -c "file '$BIN' | grep -q 'ELF 64-bit LSB pie executable, ARM aarch64'"
check "Android linker64" bash -c "file '$BIN' | grep -q '/system/bin/linker64'"

echo "== dynamic dependencies (strict LL-NDK) =="
READELF="$(dirname "$OBJDUMP")/llvm-readelf"
[ -x "$READELF" ] || READELF="$(command -v llvm-readelf || true)"
NEEDED=""
if [ -n "$READELF" ] && [ -x "$READELF" ]; then
    NEEDED="$("$READELF" -d "$BIN" 2>/dev/null | awk '/NEEDED/ {gsub(/[\[\]]/,"",$NF); print $NF}')"
fi
echo "$NEEDED"
ALLOWED=" libc.so libdl.so libm.so liblog.so libbinder_ndk.so "
for lib in $NEEDED; do
    case "$ALLOWED" in
        *" $lib "*) check "$lib is LL-NDK / bionic core" true ;;
        *) check "$lib is LL-NDK / bionic core" false ;;
    esac
done
check "no libc++/.so surprises" bash -c "[ -n '$NEEDED' ] && ! echo '$NEEDED' | grep -qE 'libc\+\+|libguard|libbase'"

echo "== VINTF stability import =="
if [ -n "$OBJDUMP" ]; then
    check "AIBinder_markVintfStability imported" \
        bash -c "'$OBJDUMP' -D -u '$BIN' 2>/dev/null | grep -qE '^ *U AIBinder_markVintfStability(@.*)?\$'"
else
    echo "SKIP  llvm-nm not found"
fi

echo "== interface identity (ColorOS 17 V1) =="
check "AIDL descriptor matches IHandleFactory" \
    bash -c "strings '$BIN' | grep -qx 'vendor.oplus.hardware.handlefactory.IHandleFactory'"
check "ColorOS 17 V1 interface hash present" \
    bash -c "strings '$BIN' | grep -qx '5d3d9c5a4b59928ff8c1cc7ab4e36839ccf91929'"
check "service instance IHandleFactory/default present" \
    bash -c "strings '$BIN' | grep -qx 'vendor.oplus.hardware.handlefactory.IHandleFactory/default'"

echo "== Samsung backend strings =="
for s in \
    "/sys/class/power_supply/battery/capacity" \
    "/sys/class/power_supply/ac/online" \
    "/sys/class/power_supply/usb/online" \
    "_hidl_mNamePathMap not found key"; do
    check "present: $s" bash -c "strings '$BIN' | grep -qF '$s'"
done

echo "== forbidden legacy / proprietary backend strings =="
for s in \
    "/sys/class/oplus_chg" \
    "/proc/charger" \
    "/sys/class/sec/tsp" \
    "/proc/gesture" \
    "pc_port/online" \
    "oplus_chg_battery"; do
    check "absent: $s" bash -c "! strings '$BIN' | grep -qF '$s'"
done

echo "== BpHandleFactory ABI parity vs donor V1-ndk.so =="
if [ -n "$OBJDUMP" ] && [ -f "$DONOR_SO" ] && [ -d "$GEN_OBJ_DIR" ]; then
    WORK="$(mktemp -d)"
    # Donor: defined dynamic symbols of BpHandleFactory.
    "$OBJDUMP" -D --defined-only "$DONOR_SO" 2>/dev/null \
        | awk '$3 ~ /^_ZN4aidl.*15BpHandleFactory[0-9]/ {print $3}' \
        | sed -e 's/St6__ndk1\|St3__1/STD/g' \
              -e 's/PN3ndk20ScopedFileDescriptorE/PFD/g' \
        | sort -u > "$WORK/donor_bp.txt"
    # Ours: symbols from all generated objects (Bp TU is one of them).
    : > "$WORK/gen_bp.txt"
    for o in "$GEN_OBJ_DIR"/*.o; do
        [ -f "$o" ] || continue
        "$OBJDUMP" "$o" 2>/dev/null \
            | awk '$3 ~ /^_ZN4aidl.*15BpHandleFactory[0-9]/ {print $3}' \
            >> "$WORK/gen_bp.txt"
    done
    sed -i -e 's/St6__ndk1\|St3__1/STD/g' \
           -e 's/PN4aidl7android2os20ScopedFileDescriptorE/PFD/g' \
           -e 's/PNS_7android2os20ScopedFileDescriptorE/PFD/g' "$WORK/gen_bp.txt"
    sort -u -o "$WORK/gen_bp.txt" "$WORK/gen_bp.txt"
    CNT="$(wc -l < "$WORK/donor_bp.txt")"
    if [ "$CNT" -gt 0 ]; then
        if diff -u "$WORK/donor_bp.txt" "$WORK/gen_bp.txt" > "$WORK/bp_diff.txt"; then
            echo "PASS  BpHandleFactory method signatures identical to donor V1-ndk.so ($CNT/$CNT)"
        else
            echo "FAIL  BpHandleFactory symbol mismatch vs donor V1-ndk.so:"
            cat "$WORK/bp_diff.txt"
            fail=1
        fi
    else
        echo "SKIP  donor V1-ndk.so exports no BpHandleFactory symbols"
    fi
    rm -rf "$WORK"
else
    echo "SKIP  donor .so or generated objects unavailable"
fi

echo "== vintf manifest (donor shape: no <version>) =="
check "manifest declares handlefactory AIDL hal" \
    bash -c "grep -q '<name>vendor.oplus.hardware.handlefactory</name>' '$MANIFEST' && grep -q '<fqname>IHandleFactory/default</fqname>' '$MANIFEST'"
check "manifest has NO <version> element (donor-exact)" \
    bash -c "! grep -q '<version>' '$MANIFEST'"

echo
if [ "$fail" -eq 0 ]; then
    echo "ALL CHECKS PASSED"
else
    echo "SOME CHECKS FAILED"
fi
exit "$fail"
