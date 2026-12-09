#pragma once

// Hand-written replacement for the SDK-aidl-generated android.os.ScopedFileDescriptor.
//
// SDK build-tools aidl (34/35/36) cannot generate the AOSP builtin
// ScopedFileDescriptor for the NDK backend ("FileDescriptor isn't supported by
// the ndk backend"), so aidl/ carries an empty stub definition purely so
// generation succeeds. standalone/build.sh overwrites the generated header/cpp
// with these files.
//
// Wire format matches the donor (vendor.oplus.hardware.handlefactory-V1-ndk.so):
// BpHandleFactory::getHandle reads the reply with AParcel_readParcelFileDescriptor
// directly after the status header — no parcelable size framing, no nullable
// marker. The member below therefore marshals as a raw parcel fd.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <android/binder_auto_utils.h>
#include <android/binder_interface_utils.h>
#include <android/binder_parcelable_utils.h>
#include <android/binder_to_string.h>
#ifdef BINDER_STABILITY_SUPPORT
#include <android/binder_stability.h>
#endif  // BINDER_STABILITY_SUPPORT

namespace aidl {
namespace android {
namespace os {
class ScopedFileDescriptor {
public:
  typedef std::false_type fixed_size;
  static const char* descriptor;

  ::ndk::ScopedFileDescriptor fd;

  binder_status_t readFromParcel(const AParcel* parcel);
  binder_status_t writeToParcel(AParcel* parcel) const;

  inline bool operator!=(const ScopedFileDescriptor& rhs) const {
    return fd != rhs.fd;
  }
  inline bool operator<(const ScopedFileDescriptor& rhs) const {
    return fd < rhs.fd;
  }
  inline bool operator<=(const ScopedFileDescriptor& rhs) const {
    return fd <= rhs.fd;
  }
  inline bool operator==(const ScopedFileDescriptor& rhs) const {
    return fd == rhs.fd;
  }
  inline bool operator>(const ScopedFileDescriptor& rhs) const {
    return fd > rhs.fd;
  }
  inline bool operator>=(const ScopedFileDescriptor& rhs) const {
    return fd >= rhs.fd;
  }

  static const ::ndk::parcelable_stability_t _aidl_stability = ::ndk::STABILITY_VINTF;
  inline std::string toString() const {
    std::ostringstream os;
    os << "ScopedFileDescriptor{";
    os << "fd: " << std::to_string(fd.get());
    os << "}";
    return os.str();
  }
};
}  // namespace os
}  // namespace android
}  // namespace aidl
