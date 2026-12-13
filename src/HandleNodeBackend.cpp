#include "HandleNodeBackend.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <utility>
#include <vector>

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

bool readWholeFile(const std::string& path, std::string* out, int* err) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    *err = errno;
    return false;
  }
  char buffer[4096];
  out->clear();
  for (;;) {
    const ssize_t n = ::read(fd, buffer, sizeof(buffer));
    if (n < 0) {
      if (errno == EINTR) continue;
      *err = errno;
      ::close(fd);
      return false;
    }
    if (n == 0) break;
    out->append(buffer, static_cast<size_t>(n));
    if (out->size() >= 65536) break;
  }
  ::close(fd);
  return true;
}

// /sys/block/<dev>/stat is one space-separated counter line: field 3 is
// sectors read, field 7 is sectors written (1-based), one sector = 512 B.
bool parseBlockStatSectors(const std::string& content, unsigned long long* sectorsRead,
                           unsigned long long* sectorsWritten) {
  std::istringstream iss(content);
  std::vector<unsigned long long> fields;
  unsigned long long value = 0;
  while (iss >> value) fields.push_back(value);
  if (fields.size() < 7) return false;
  *sectorsRead = fields[2];
  *sectorsWritten = fields[6];
  return true;
}

// devfreq trans_stat rows (A52s 1d84000.ufshc):
//   * 75000000: 0 48 158624
//     300000000: 48 0 9880
// The last column of each row is the accumulated time (ms) spent at that
// frequency. The donor bootdevice/ufs_transmission_status exposes the same
// accounting as active_time/sleep_time lines (key:value per line); the
// lowest gear is the UFS low-power gear and counts as sleep, every higher
// gear counts as active.
bool parseTransStat(const std::string& content, long long* activeMs, long long* sleepMs) {
  std::vector<std::pair<unsigned long long, unsigned long long>> rows;
  std::istringstream lines(content);
  std::string line;
  while (std::getline(lines, line)) {
    std::istringstream iss(line);
    std::vector<std::string> tokens;
    std::string token;
    while (iss >> token) tokens.push_back(token);
    if (tokens.empty()) continue;
    size_t head = 0;
    if (tokens[0] == "*") {
      head = 1;
    } else if (tokens[0][0] == '*') {
      tokens[0] = tokens[0].substr(1);
    }
    if (head >= tokens.size()) continue;
    std::string freqToken = tokens[head];
    if (freqToken.empty() || freqToken.back() != ':') continue;
    freqToken.pop_back();
    char* end = nullptr;
    const unsigned long long freq = std::strtoull(freqToken.c_str(), &end, 10);
    if (end == freqToken.c_str() || *end != '\0') continue;
    if (tokens.size() <= head + 1) continue;
    unsigned long long last = 0;
    bool ok = true;
    for (size_t j = head + 1; j < tokens.size() && ok; ++j) {
      char* tokenEnd = nullptr;
      last = std::strtoull(tokens[j].c_str(), &tokenEnd, 10);
      ok = tokenEnd != tokens[j].c_str() && *tokenEnd == '\0';
    }
    if (ok) rows.emplace_back(freq, last);
  }
  if (rows.empty()) return false;
  unsigned long long minFreq = rows[0].first;
  for (const auto& row : rows) {
    if (row.first < minFreq) minFreq = row.first;
  }
  unsigned long long active = 0;
  unsigned long long sleep = 0;
  for (const auto& row : rows) {
    if (row.first == minFreq && rows.size() > 1) {
      sleep += row.second;
    } else {
      active += row.second;
    }
  }
  *activeMs = static_cast<long long>(active);
  *sleepMs = static_cast<long long>(sleep);
  return true;
}

}  // namespace

HandleNodeBackend::HandleNodeBackend() : mMap(defaultMap()) {}

HandleNodeBackend::HandleNodeBackend(Map map, std::string blockStatPath, std::string transStatPath)
    : mMap(std::move(map)),
      mBlockStatPath(std::move(blockStatPath)),
      mTransStatPath(std::move(transStatPath)) {}

HandleNodeBackend::Map HandleNodeBackend::defaultMap() {
  // Keys observed from ostats_pullerd (donor: android.hardware.power.stats-impl.oplus,
  // handlefactory.cpp). Donor paths were recovered by RE, then mapped to the
  // closest verified A52s 5G node (root probe, v46):
  //   battery/{capacity,charge_counter,charge_full_design}, usb/online,
  //   panel0-backlight/brightness, cpu/present, kgsl-3d0/{freq_table_mhz,
  //   gpu_clock_stats}, /sys/power/ddr/residency.
  // Samsung reports charge_counter/charge_full_design in uAh (donor OPLUS nodes
  // report mAh); values are returned raw, exactly like the donor HAL does.
  // Keys without an A52s equivalent (panel1_backlight, allocstall_ux,
  // battery_dod/soh) stay unmapped and preserve the donor missing-key
  // exception (-3). Nothing is fabricated. The three ufs_* keys are derived
  // nodes instead (see readComputedNode), not plain paths, so they are
  // intentionally absent here.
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

bool HandleNodeBackend::isComputedNode(const std::string& name) const {
  return name == kUfsTotalReadSize || name == kUfsTotalWriteSize || name == kUfsFreqTime;
}

bool HandleNodeBackend::lookup(const std::string& name, std::string* path) const {
  if (isComputedNode(name)) {
    *path = (name == kUfsFreqTime) ? mTransStatPath : mBlockStatPath;
    return true;
  }
  const auto it = mMap.find(name);
  if (it == mMap.end()) return false;
  *path = it->second;
  return true;
}

HandleNodeBackend::Status HandleNodeBackend::readComputedNode(const std::string& name,
                                                              int32_t* resultOut,
                                                              std::string* dataOut) const {
  // Synthesized nodes are always read with O_RDONLY regardless of the
  // caller's flags; the caller only ever asks for a read of these keys.
  if (name == kUfsFreqTime) {
    std::string content;
    int err = 0;
    if (!readWholeFile(mTransStatPath, &content, &err)) return Status{false, err};
    long long activeMs = 0;
    long long sleepMs = 0;
    if (!parseTransStat(content, &activeMs, &sleepMs)) return Status{false, EIO};
    std::string out = "active_time:" + std::to_string(activeMs) +
                      "\nsleep_time:" + std::to_string(sleepMs) + "\n";
    *resultOut = static_cast<int32_t>(out.size());
    *dataOut = std::move(out);
    return Status{false, 0};
  }

  std::string content;
  int err = 0;
  if (!readWholeFile(mBlockStatPath, &content, &err)) return Status{false, err};
  unsigned long long sectorsRead = 0;
  unsigned long long sectorsWritten = 0;
  if (!parseBlockStatSectors(content, &sectorsRead, &sectorsWritten)) {
    return Status{false, EIO};
  }
  // Donor *_size_mb files hold megabytes; A52s counters are 512-byte
  // sectors, and 1 MiB = 2048 sectors.
  const unsigned long long mb =
      (name == kUfsTotalReadSize ? sectorsRead : sectorsWritten) / 2048;
  std::string out = std::to_string(mb) + "\n";
  *resultOut = static_cast<int32_t>(out.size());
  *dataOut = std::move(out);
  return Status{false, 0};
}

HandleNodeBackend::Status HandleNodeBackend::readNode(const std::string& name, int32_t flags,
                                                      int32_t* resultOut,
                                                      std::string* dataOut) const {
  if (isComputedNode(name)) return readComputedNode(name, resultOut, dataOut);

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
  // A derived value has no fd to hand out; missing matches the donor's
  // getHandle-on-unopenable-node exception (-3).
  if (isComputedNode(name)) return Status{true, 0};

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
  if (isComputedNode(name)) return Status{true, 0};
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
  if (isComputedNode(name)) return Status{true, 0};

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
