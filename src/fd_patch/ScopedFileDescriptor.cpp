// Hand-written replacement ScopedFileDescriptor marshalling (see .h).
// Raw parcel-file-descriptor wire format, matching the donor Bp reader.

#include "aidl/android/os/ScopedFileDescriptor.h"

#include <android/binder_parcel.h>
#include <android/binder_parcel_utils.h>

namespace aidl {
namespace android {
namespace os {

const char* ScopedFileDescriptor::descriptor = "android.os.ScopedFileDescriptor";

binder_status_t ScopedFileDescriptor::readFromParcel(const AParcel* _aidl_parcel) {
  int _aidl_fd = -1;
  binder_status_t _aidl_ret_status = AParcel_readParcelFileDescriptor(_aidl_parcel, &_aidl_fd);
  if (_aidl_ret_status != STATUS_OK) return _aidl_ret_status;
  fd = ::ndk::ScopedFileDescriptor(_aidl_fd);
  return _aidl_ret_status;
}

binder_status_t ScopedFileDescriptor::writeToParcel(AParcel* _aidl_parcel) const {
  return AParcel_writeParcelFileDescriptor(_aidl_parcel, fd.get());
}

}  // namespace os
}  // namespace android
}  // namespace aidl
