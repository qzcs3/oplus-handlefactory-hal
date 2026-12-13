#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

// Generic named-node proxy backend for IHandleFactory, following the donor
// (android.hardware.power.stats-impl.oplus) semantics:
//
//   - symbolic names resolve through a fixed name->path map;
//   - read:    single read() of up to 4096 bytes; result = byte count,
//              data = content truncated at the first NUL (donor assigns the
//              buffer as a C string);
//   - unknown name or (for getHandle) open failure: reported as "missing",
//              which the service maps to exception code -3 exactly like the
//              donor;
//   - other open/read/write failures report errno.
//
// Only names with a real A52s node are in the default map. Every other donor
// key (oplus_chg, pc_port, ...) stays unmapped and therefore missing, which is
// precisely what the donor daemon returns for keys it does not know; callers
// (ostats_pullerd) treat a per-key failure as a skipped telemetry atom.
//
// Three donor keys have no plain A52s file in the donor's shape, so they are
// derived ("computed") nodes: readNode() synthesizes the donor-shaped content
// from real kernel counters (see HandleNodeBackend.cpp). getHandle/ioctl/
// write treat computed keys as missing, like the donor does for an
// unopenable node, because a synthesized value has no fd to hand out.
class HandleNodeBackend {
 public:
  using Map = std::unordered_map<std::string, std::string>;

  // Derived-node keys (donor paths: /proc/oplus_storage/io_metrics/forever/
  // ufs_total_{read,write}_size_mb and bootdevice/ufs_transmission_status).
  static constexpr const char* kUfsTotalReadSize = "ufs_total_read_size";
  static constexpr const char* kUfsTotalWriteSize = "ufs_total_write_size";
  static constexpr const char* kUfsFreqTime = "ufs_freq_time";

  struct Status {
    bool missing = false;  // unmapped key (or, for openHandle, unmapped/open failure)
    int error = 0;         // errno when !missing && error != 0
  };

  HandleNodeBackend();
  explicit HandleNodeBackend(Map map,
                             std::string blockStatPath = "/sys/block/sda/stat",
                             std::string transStatPath =
                                 "/sys/class/devfreq/1d84000.ufshc/trans_stat");

  static Map defaultMap();

  bool isComputedNode(const std::string& name) const;
  bool lookup(const std::string& name, std::string* path) const;

  Status readNode(const std::string& name, int32_t flags, int32_t* resultOut,
                  std::string* dataOut) const;
  Status openHandle(const std::string& name, int32_t flags, int* fdOut) const;
  Status ioctlNode(const std::string& name, int32_t flags, int32_t cmd, int32_t param,
                   int32_t* resultOut, int32_t* paramOut) const;
  Status writeNode(const std::string& name, int32_t flags, const std::string& data,
                   int32_t* writtenOut) const;

 private:
  Status readComputedNode(const std::string& name, int32_t* resultOut,
                          std::string* dataOut) const;

  Map mMap;
  std::string mBlockStatPath = "/sys/block/sda/stat";
  std::string mTransStatPath = "/sys/class/devfreq/1d84000.ufshc/trans_stat";
};
