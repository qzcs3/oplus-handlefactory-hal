# OplusHandleFactory — named-node proxy HAL for `vendor.oplus.hardware.handlefactory.IHandleFactory`

ColorOS 17.0.1 (Android 17) HandleFactory HAL adapted for the Samsung Galaxy
A52s 5G (`a52sxq`, SM7325).

The framework half is unchanged: OPlus telemetry (`ostats_pullerd`, `stats`
domain) talks to `vendor.oplus.hardware.handlefactory.IHandleFactory/default`
version 1 (hash `5d3d9c5a4b59928ff8c1cc7ab4e36839ccf91929`, 4 RPCs). The donor
service was a generic symbolic-name → path proxy over OPlus-only nodes; this
implementation keeps the exact donor ABI and failure semantics but only maps
names that have a real A52s node behind them.

> Status: source implemented, built, host-tested, and **live on the A52s**
> as of `v16` (2026-12-09): `vendor.handlefactory-aidl-1` runs as
> `u:r:oplus_hal_handlefactory:s0` with `0` AVCs including the
> `ostats_pullerd` battery probe (`realLevel = 100` read from the real
> `/sys/class/power_supply/battery/capacity` node); the 6 unmapped donor
> keys fail per-atom by design. Details in
> `patches/Documentation/HALS-rdMap.md` (HAL-M8).

## Interface

| # | Method | Semantics (donor-proven) |
| --- | --- | --- |
| 1 | `getHandle(name, flags)` | fd of mapped node; missing key **or** open failure → exception `-3` |
| 2 | `ioctrl(name, flags, cmd, param)` | `HandleFactoryRet{result=ioctl ret, param}`; missing key → `-3` |
| 3 | `read(name, flags)` | `HandleFactoryRet{result=nread, data=content}`; missing key → `-3`, open/read failure → `errno` exception |
| 4 | `write(name, flags, data)` | returns bytes written; missing key → `-3`, open failure → `errno` exception |

`HandleFactoryRet` parcelable wire order: `int result`, `int param`, `String data`.

## Node mapping (A52s)

Plain mappings (14, `HandleNodeBackend::defaultMap()`); everything else
behaves exactly like a name absent from the donor map (per-atom telemetry
failure in `ostats_pullerd`, non-fatal):

| Name | A52s path |
| --- | --- |
| `battery_level`, `battery_ui_level` | `/sys/class/power_supply/battery/capacity` |
| `power_supply_ac_online` | `/sys/class/power_supply/ac/online` |
| `power_supply_usb_online`, `power_supply_pc_port_online` | `/sys/class/power_supply/usb/online` |
| `gauge_car_c`, `remaining_battery_power` | `/sys/class/power_supply/battery/charge_counter` (µAh on Samsung, mAh on donor — returned raw, as the donor does) |
| `battery_typical_capacity` | `/sys/class/power_supply/battery/charge_full_design` |
| `brightness`, `panel0_brightness_level_qcom` | `/sys/class/backlight/panel0-backlight/brightness` |
| `cpu_index_range` | `/sys/devices/system/cpu/present` |
| `gpu_freq_table_qual` | `/sys/class/kgsl/kgsl-3d0/freq_table_mhz` |
| `gpu_freq_time_qual` | `/sys/class/kgsl/kgsl-3d0/gpu_clock_stats` |
| `power_ddr_residency` | `/sys/power/ddr/residency` |

Names with no A52s equivalent (`panel1_brightness_level_qcom`,
`allocstall_ux`, `battery_dod`/`battery_soh`) stay missing. No values are
fabricated.

Derived (`v56`) nodes — no plain A52s file carries the donor shape, so
`read()` synthesizes the donor-shaped content from real kernel counters
(`getHandle`/`ioctrl`/`write` report missing, like the donor on an
unopenable node):

| Name | Derivation |
| --- | --- |
| `ufs_total_read_size` | `/sys/block/sda/stat` sectors-read ÷ 2048 (MiB, donor `*_size_mb` shape) |
| `ufs_total_write_size` | `/sys/block/sda/stat` sectors-written ÷ 2048 (MiB) |
| `ufs_freq_time` | `/sys/class/devfreq/1d84000.ufshc/trans_stat` accumulated ms per gear emitted as `active_time:<ms>\nsleep_time:<ms>` (lowest gear = sleep, higher gears = active) |

Caller-supplied `flags` are masked to access mode + `O_NONBLOCK` (plus
`O_CLOEXEC` forced), so `O_TRUNC`/`O_APPEND` from a client can never reach
the node.

## ScopedFileDescriptor patch

SDK `aidl` 34 cannot generate the AOSP builtin `android.os.ScopedFileDescriptor`
(the NDK backend rejects `FileDescriptor`). The build therefore generates from
an empty stub definition and then overwrites the generated
`ScopedFileDescriptor.{h,cpp}` with `src/fd_patch/` versions that marshal a
**raw parcel fd** — byte-identical to what donor `BpHandleFactory::getHandle`
(`AParcel_readParcelFileDescriptor`) expects. The `--hash` flag is stamp-only
in SDK aidl; we stamp the donor hash and verify wire compatibility by
`BpHandleFactory` symbol parity (with the single documented namespace
whitelist) plus disassembly.

## Build

Requires Android NDK 27 and SDK build-tools 34 `aidl`:

```sh
./standalone/build.sh        # or ./build.sh (wrapper)
```

Outputs (under `standalone/dist/`):

```
vendor/bin/hw/vendor.oplus.hardware.handlefactory-V1-service
vendor/etc/init/vendor.oplus.hardware.handlefactory-V1-service.rc
vendor/etc/vintf/manifest/manifest_handlefactory_aidl.xml
```

The daemon runs as `user system`, `group system root` (donor rc parity) and
registers `IHandleFactory/default` as a VINTF-stable service. The manifest is
donor-exact: `<hal format="aidl">` with **no** `<version>` element.

`./standalone/verify.sh` checks the ELF, LL-NDK-only dependencies, the VINTF
stability import, descriptor/hash/instance strings, backend node strings,
forbidden legacy (OPlus-only) strings, the manifest shape, and
`BpHandleFactory` ABI parity against the donor `V1-ndk.so`.

## Host tests

`standalone/tests/handlefactory_test.cpp` runs against temporary files with an
injected name→path map: mapped/unmapped reads, `-errno` open failures, NUL
truncation, flag masking, getHandle fd validity, write counts, ioctl failure
shape, the exact 14-entry default map, and the derived `ufs_*` nodes
(block-stat MiB conversion, trans_stat active/sleep split, missing-source
errno). No test touches real sysfs.

## SELinux

`standalone/selinux/vendor_handlefactory_sepolicy.cil.fragment` contains the
reference CIL for the A52s `30.0` policy:

- domain `oplus_hal_handlefactory`, executable `oplus_hal_handlefactory_exec`,
  service type `oplus_hal_handlefactory_service`;
- clients `stats` and `debuglog` (per v13–v15 `IHandleFactory` AVCs);
- read-only access to `sysfs` traversal and `sysfs_battery` nodes (no write
  grant — the mapped A52s nodes are read-only);
- `dontaudit` spot for `untrusted_app_30_0` finds and `shell` exec reads.

Staging into `target/vendor/etc/selinux/` is intentionally not automated; do it
only with explicit approval for a vendor image integration.

## Repository layout

```
aidl/vendor/oplus/hardware/handlefactory/   IHandleFactory + HandleFactoryRet
aidl/android/os/ScopedFileDescriptor.aidl   generation stub (patched at build)
src/HandleFactoryService.cpp                V1 service, donor failure semantics
src/HandleNodeBackend.{h,cpp}               name→path map + node operations
src/fd_patch/ScopedFileDescriptor.{h,cpp}   raw-parcel-fd replacement types
src/compat_include/android/                 NDK 27 declarations (binder stability etc.)
standalone/build.sh                         reproducible NDK 27 + AIDL 34 build
standalone/verify.sh                        offline artifact and ABI verification
standalone/tests/handlefactory_test.cpp     host tests with temp-file nodes
standalone/selinux/                         reference CIL fragment
```

---

## Target device & community

Ported for **ColorOS 17.0.1 (Android 17) on the Samsung Galaxy A52s 5G
(`a52sxq`, SM7325)** — clean-room implementation bound to the real A52s
sysfs/hardware nodes; no donor-only nodes and no fabricated values.

**Telegram**
- Main channel: [@CoreXports](https://t.me/CoreXports)
- Discussion group: [@CoreXHubb](https://t.me/CoreXHubb)
