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
class HandleNodeBackend {
 public:
  using Map = std::unordered_map<std::string, std::string>;

  struct Status {
    bool missing = false;  // unmapped key (or, for openHandle, unmapped/open failure)
    int error = 0;         // errno when !missing && error != 0
  };

  HandleNodeBackend();
  explicit HandleNodeBackend(Map map);

  static Map defaultMap();

  bool lookup(const std::string& name, std::string* path) const;

  Status readNode(const std::string& name, int32_t flags, int32_t* resultOut,
                  std::string* dataOut) const;
  Status openHandle(const std::string& name, int32_t flags, int* fdOut) const;
  Status ioctlNode(const std::string& name, int32_t flags, int32_t cmd, int32_t param,
                   int32_t* resultOut, int32_t* paramOut) const;
  Status writeNode(const std::string& name, int32_t flags, const std::string& data,
                   int32_t* writtenOut) const;

 private:
  Map mMap;
};
