#include "HandleNodeBackend.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace {

// Donor behaviour: open(path, flags & (O_ACCMODE|O_NONBLOCK...)) — the flags
// come straight from the caller. We keep the access mode and O_NONBLOCK and
// always add O_CLOEXEC so fds handed out via getHandle/read cannot leak into
// children. Everything else (O_TRUNC, O_APPEND, ...) is dropped: a read must
// never truncate a sysfs node.
int sanitizeFlags(int32_t flags) {
  int out = flags & O_ACCMODE;
  if (flags & O_NONBLOCK) out |= O_NONBLOCK;
  out |= O_CLOEXEC;
  return out;
}

}  // namespace

HandleNodeBackend::HandleNodeBackend() : mMap(defaultMap()) {}

HandleNodeBackend::HandleNodeBackend(Map map) : mMap(std::move(map)) {}

HandleNodeBackend::Map HandleNodeBackend::defaultMap() {
  // Keys observed from ostats_pullerd (donor: android.hardware.power.stats-impl.oplus,
  // handlefactory.cpp). Donor paths were recovered by RE, then mapped to the
  // closest verified A52s 5G node (root probe, v46):
  //   battery/{capacity,charge_counter,charge_full_design}, usb/online,
  //   panel0-backlight/brightness, cpu/present, kgsl-3d0/{freq_table_mhz,
  //   gpu_clock_stats}, /sys/power/ddr/residency.
  // Samsung reports charge_counter/charge_full_design in uAh (donor OPLUS nodes
  // report mAh); values are returned raw, exactly like the donor HAL does.
  // Keys without an A52s equivalent (panel1_backlight, ufs_*, allocstall_ux,
  // battery_dod/soh) stay unmapped and preserve the donor missing-key
  // exception (-3). Nothing is fabricated.
  return {
      {"battery_level", "/sys/class/power_supply/battery/capacity"},
      {"battery_ui_level", "/sys/class/power_supply/battery/capacity"},
      {"power_supply_ac_online", "/sys/class/power_supply/ac/online"},
      {"power_supply_usb_online", "/sys/class/power_supply/usb/online"},
      {"power_supply_pc_port_online", "/sys/class/power_supply/usb/online"},
      {"gauge_car_c", "/sys/class/power_supply/battery/charge_counter"},
      {"remaining_battery_power", "/sys/class/power_supply/battery/charge_counter"},
      {"battery_typical_capacity", "/sys/class/power_supply/battery/charge_full_design"},
      {"brightness", "/sys/class/backlight/panel0-backlight/brightness"},
      {"panel0_brightness_level_qcom", "/sys/class/backlight/panel0-backlight/brightness"},
      {"cpu_index_range", "/sys/devices/system/cpu/present"},
      {"gpu_freq_table_qual", "/sys/class/kgsl/kgsl-3d0/freq_table_mhz"},
      {"gpu_freq_time_qual", "/sys/class/kgsl/kgsl-3d0/gpu_clock_stats"},
      {"power_ddr_residency", "/sys/power/ddr/residency"},
  };
}

bool HandleNodeBackend::lookup(const std::string& name, std::string* path) const {
  const auto it = mMap.find(name);
  if (it == mMap.end()) return false;
  *path = it->second;
  return true;
}

HandleNodeBackend::Status HandleNodeBackend::readNode(const std::string& name, int32_t flags,
                                                      int32_t* resultOut,
                                                      std::string* dataOut) const {
  std::string path;
  if (!lookup(name, &path)) return Status{true, 0};

  const int fd = ::open(path.c_str(), sanitizeFlags(flags));
  if (fd < 0) return Status{false, errno};

  char buffer[4096];
  ssize_t nread;
  do {
    nread = ::read(fd, buffer, sizeof(buffer));
  } while (nread < 0 && errno == EINTR);
  const int savedErrno = errno;
  ::close(fd);

  if (nread < 0) return Status{false, savedErrno};

  *resultOut = static_cast<int32_t>(nread);
  // Donor assigns the buffer as a C string: content past the first NUL is
  // dropped from `data` even though `result` counts every byte read.
  dataOut->assign(buffer, strnlen(buffer, static_cast<size_t>(nread)));
  return Status{false, 0};
}

HandleNodeBackend::Status HandleNodeBackend::openHandle(const std::string& name, int32_t flags,
                                                        int* fdOut) const {
  std::string path;
  if (!lookup(name, &path)) return Status{true, 0};

  const int fd = ::open(path.c_str(), sanitizeFlags(flags));
  if (fd < 0) {
    // Donor getHandle maps open failure to the same -3 as a missing key.
    return Status{true, errno};
  }
  *fdOut = fd;
  return Status{false, 0};
}

HandleNodeBackend::Status HandleNodeBackend::ioctlNode(const std::string& name, int32_t flags,
                                                       int32_t cmd, int32_t param,
                                                       int32_t* resultOut,
                                                       int32_t* paramOut) const {
  std::string path;
  if (!lookup(name, &path)) return Status{true, 0};

  const int fd = ::open(path.c_str(), sanitizeFlags(flags));
  if (fd < 0) return Status{false, errno};

  int32_t value = param;
  const int ret = ::ioctl(fd, static_cast<unsigned long>(cmd), &value);
  const int savedErrno = errno;
  ::close(fd);

  if (ret < 0) {
    // Donor stores the ioctl return in Ret.result either way; AStatus stays OK
    // for openable nodes. Keep result=-1 so callers see the failure in-band.
    *resultOut = -1;
    *paramOut = value;
    return Status{false, 0};
  }
  (void)savedErrno;
  *resultOut = ret;
  *paramOut = value;
  return Status{false, 0};
}

HandleNodeBackend::Status HandleNodeBackend::writeNode(const std::string& name, int32_t flags,
                                                       const std::string& data,
                                                       int32_t* writtenOut) const {
  std::string path;
  if (!lookup(name, &path)) return Status{true, 0};

  const int fd = ::open(path.c_str(), sanitizeFlags(flags));
  if (fd < 0) return Status{false, errno};

  size_t total = 0;
  while (total < data.size()) {
    const ssize_t n = ::write(fd, data.data() + total, data.size() - total);
    if (n < 0) {
      if (errno == EINTR) continue;
      const int savedErrno = errno;
      ::close(fd);
      return Status{false, savedErrno};
    }
    total += static_cast<size_t>(n);
  }
  ::close(fd);
  *writtenOut = static_cast<int32_t>(total);
  return Status{false, 0};
}
