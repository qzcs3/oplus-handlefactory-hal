// Host tests for HandleNodeBackend with injectable tmp-file nodes.
// No device access, no AIDL: verifies donor read/write/getHandle/ioctl
// semantics incl. missing-key vs open-failure and flag sanitization.

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/HandleNodeBackend.h"

namespace {

int gFailures = 0;

void check(bool cond, const char* what) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++gFailures;
  }
}

std::string makeTempFile(const std::string& content, mode_t mode = 0644) {
  char tmpl[] = "/tmp/opencode/hf_test_XXXXXX";
  const int fd = mkstemp(tmpl);
  if (fd < 0) return {};
  if (!content.empty()) {
    ssize_t ignored = ::write(fd, content.data(), content.size());
    (void)ignored;
  }
  ::close(fd);
  if (mode != 0644) chmod(tmpl, mode);
  return tmpl;
}

std::string readWholeFile(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return {};
  std::string out;
  char buf[256];
  ssize_t n;
  while ((n = ::read(fd, buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
  ::close(fd);
  return out;
}

}  // namespace

int main() {
  const std::string levelPath = makeTempFile("100\n");
  const std::string nulPath = makeTempFile(std::string("ab\0cd", 5));
  const std::string roPath = makeTempFile("x", 0444);
  const std::string missingPath = "/tmp/opencode/hf_test_does_not_exist";
  ::unlink(missingPath.c_str());

  HandleNodeBackend backend(HandleNodeBackend::Map{
      {"battery_level", levelPath},
      {"with_nul", nulPath},
      {"readonly_node", roPath},
      {"gone_node", missingPath},
  });

  // --- read: mapped node, result = bytes, data = raw content ---
  {
    int32_t result = -1;
    std::string data;
    const auto st = backend.readNode("battery_level", O_RDONLY, &result, &data);
    check(!st.missing && st.error == 0, "read mapped: status ok");
    check(result == 4, "read mapped: result == byte count");
    check(data == "100\n", "read mapped: data content incl newline");
  }

  // --- read: embedded NUL truncates data but not result (donor cstr assign) ---
  {
    int32_t result = -1;
    std::string data;
    const auto st = backend.readNode("with_nul", O_RDONLY, &result, &data);
    check(!st.missing && st.error == 0, "read nul: status ok");
    check(result == 5, "read nul: result counts all bytes");
    check(data == "ab", "read nul: data truncated at NUL");
  }

  // --- read: unmapped key -> missing ---
  {
    int32_t result = 0;
    std::string data;
    const auto st = backend.readNode("battery_dod", O_RDONLY, &result, &data);
    check(st.missing, "read unmapped: missing");
  }

  // --- read: mapped to nonexistent path -> errno, not missing ---
  {
    int32_t result = 0;
    std::string data;
    const auto st = backend.readNode("gone_node", O_RDONLY, &result, &data);
    check(!st.missing && st.error == ENOENT, "read open-fail: ENOENT");
  }

  // --- read: O_TRUNC in caller flags must be sanitized away ---
  {
    int32_t result = 0;
    std::string data;
    const auto st = backend.readNode("battery_level", O_RDONLY | O_TRUNC, &result, &data);
    check(!st.missing && st.error == 0, "read O_TRUNC: status ok");
    check(readWholeFile(levelPath) == "100\n", "read O_TRUNC: file intact");
  }

  // --- getHandle: mapped -> valid readable fd; unmapped/open-fail -> missing ---
  {
    int fd = -1;
    const auto st = backend.openHandle("battery_level", O_RDONLY, &fd);
    check(!st.missing && fd >= 0, "getHandle mapped: fd valid");
    char buf[16] = {};
    const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    check(n == 4 && std::string(buf) == "100\n", "getHandle mapped: fd readable");
    ::close(fd);

    fd = -1;
    check(backend.openHandle("battery_dod", O_RDONLY, &fd).missing,
          "getHandle unmapped: missing");
    check(backend.openHandle("gone_node", O_RDONLY, &fd).missing,
          "getHandle open-fail: missing (donor -3)");
  }

  // --- write: mapped writable node; readonly -> errno; unmapped -> missing ---
  {
    int32_t written = -1;
    const auto st = backend.writeNode("battery_level", O_WRONLY | O_TRUNC, "85\n", &written);
    check(!st.missing && st.error == 0, "write mapped: status ok");
    check(written == 3, "write mapped: written count");
    // O_TRUNC is masked out by flag sanitization (by design): the 3 bytes
    // overwrite the front of "100\n", leaving the trailing '\n' -- proving
    // the caller's O_TRUNC never reached the node.
    const std::string content = readWholeFile(levelPath);
    check(content.size() == 4 && content.compare(0, 3, "85\n") == 0,
          "write mapped: content updated, O_TRUNC masked");

    check(backend.writeNode("readonly_node", O_WRONLY, "y", &written).error == EACCES ||
              backend.writeNode("readonly_node", O_WRONLY, "y", &written).error == EPERM,
          "write readonly: errno");
    check(backend.writeNode("battery_dod", O_WRONLY, "y", &written).missing,
          "write unmapped: missing");
  }

  // --- ioctl on regular file: status ok, result -1 (ENOTTY in-band) ---
  {
    int32_t result = 0;
    int32_t param = 7;
    const auto st = backend.ioctlNode("battery_level", O_RDONLY, 0x1234, 7, &result, &param);
    check(!st.missing && st.error == 0, "ioctl regular file: status ok");
    check(result == -1, "ioctl regular file: result -1");
    check(backend.ioctlNode("battery_dod", O_RDONLY, 0, 0, &result, &param).missing,
          "ioctl unmapped: missing");
  }

  // --- default map: verified A52s-backed telemetry keys (v47) ---
  {
    const auto def = HandleNodeBackend::defaultMap();
    check(def.size() == 14, "default map: 14 entries");
    check(def.count("battery_level") && def.count("power_supply_ac_online") &&
              def.count("power_supply_usb_online") && def.count("battery_ui_level") &&
              def.count("gauge_car_c") && def.count("remaining_battery_power") &&
              def.count("battery_typical_capacity") && def.count("brightness") &&
              def.count("panel0_brightness_level_qcom") && def.count("cpu_index_range") &&
              def.count("power_supply_pc_port_online") && def.count("gpu_freq_table_qual") &&
              def.count("gpu_freq_time_qual") && def.count("power_ddr_residency"),
          "default map: expected keys");
    check(def.count("panel1_brightness_level_qcom") == 0 && def.count("ufs_freq_time") == 0 &&
              def.count("ufs_total_read_size") == 0 && def.count("ufs_total_write_size") == 0 &&
              def.count("allocstall_ux") == 0 && def.count("battery_dod") == 0 &&
              def.count("usb_input_voltage") == 0,
          "default map: unsupported keys absent from plain paths");
    const HandleNodeBackend defBackend;
    check(defBackend.isComputedNode("ufs_freq_time") &&
              defBackend.isComputedNode("ufs_total_read_size") &&
              defBackend.isComputedNode("ufs_total_write_size") &&
              !defBackend.isComputedNode("battery_level"),
          "computed nodes: ufs keys recognized separately from plain map");
    check(def.at("brightness") == "/sys/class/backlight/panel0-backlight/brightness" &&
              def.at("cpu_index_range") == "/sys/devices/system/cpu/present" &&
              def.at("gpu_freq_time_qual") == "/sys/class/kgsl/kgsl-3d0/gpu_clock_stats",
          "default map: v47 A52s paths");
  }

  // --- computed nodes: ufs sizes from block stat, freq time from trans_stat ---
  {
    const std::string statPath = makeTempFile(
        " 110988 8133 8590400 113422 20649 2817 1048576 46235 0 91212 78544 11257 0 "
        "5217880 21822\n");
    const std::string transPath = makeTempFile(
        "     From  :   To\n"
        "           :  75000000 300000000   time(ms)\n"
        "*  75000000:         0        48    158624\n"
        "  300000000:        48         0      9880\n"
        "Total transition : 96\n");
    HandleNodeBackend computed(HandleNodeBackend::Map{}, statPath, transPath);

    int32_t result = -1;
    std::string data;
    auto st = computed.readNode("ufs_total_read_size", O_RDONLY, &result, &data);
    check(!st.missing && st.error == 0, "computed read: ufs_total_read_size ok");
    check(data == "4194\n" && result == 5,
          "computed read: 8590400 sectors -> 4194 MiB");

    st = computed.readNode("ufs_total_write_size", O_RDONLY, &result, &data);
    check(!st.missing && st.error == 0, "computed read: ufs_total_write_size ok");
    check(data == "512\n" && result == 4, "computed read: 1048576 sectors -> 512 MiB");

    const std::string expectedFreq = "active_time:9880\nsleep_time:158624\n";
    st = computed.readNode("ufs_freq_time", O_RDONLY, &result, &data);
    check(!st.missing && st.error == 0, "computed read: ufs_freq_time ok");
    check(data == expectedFreq && result == static_cast<int32_t>(expectedFreq.size()),
          "computed read: trans_stat -> active/sleep lines");

    int fd = -1;
    check(computed.openHandle("ufs_total_read_size", O_RDONLY, &fd).missing,
          "computed getHandle: missing (no fd for derived value)");
    int32_t written = 0;
    check(computed.writeNode("ufs_freq_time", O_RDONLY, "1", &written).missing,
          "computed write: missing");
    int32_t ioresult = 0;
    int32_t ioparam = 0;
    check(computed.ioctlNode("ufs_freq_time", O_RDONLY, 0, 0, &ioresult, &ioparam).missing,
          "computed ioctl: missing");

    HandleNodeBackend broken(HandleNodeBackend::Map{}, missingPath, missingPath);
    st = broken.readNode("ufs_total_read_size", O_RDONLY, &result, &data);
    check(!st.missing && st.error == ENOENT, "computed read: missing source -> errno");

    ::unlink(statPath.c_str());
    ::unlink(transPath.c_str());
  }

  for (const std::string& p : {levelPath, nulPath, roPath}) ::unlink(p.c_str());

  if (gFailures == 0) {
    std::printf("ALL TESTS PASSED\n");
    return 0;
  }
  std::fprintf(stderr, "%d FAILURES\n", gFailures);
  return 1;
}
