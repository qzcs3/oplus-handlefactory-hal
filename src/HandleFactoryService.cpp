#include <aidl/vendor/oplus/hardware/handlefactory/BnHandleFactory.h>
#include <aidl/vendor/oplus/hardware/handlefactory/HandleFactoryRet.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/binder_stability.h>
#include <log/log.h>

#include <memory>
#include <string>

#include "HandleNodeBackend.h"

#define LOG_TAG "HandleFactoryService"

namespace {

using ::aidl::android::os::ScopedFileDescriptor;
using ::aidl::vendor::oplus::hardware::handlefactory::BnHandleFactory;
using ::aidl::vendor::oplus::hardware::handlefactory::HandleFactoryRet;

// Donor (android.hardware.power.stats-impl.oplus) behaviour, verified by
// disassembly: an unmapped symbolic name — and, for getHandle, an open
// failure — is reported with AStatus_fromExceptionCode(-3)
// (EX_ILLEGAL_ARGUMENT). Other failures carry errno as the exception code.
::ndk::ScopedAStatus missingStatus() {
  return ::ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_ILLEGAL_ARGUMENT));
}

::ndk::ScopedAStatus errnoStatus(int err) {
  return ::ndk::ScopedAStatus(AStatus_fromExceptionCode(err));
}

class HandleFactoryService : public BnHandleFactory {
 public:
  HandleFactoryService() = default;

  ::ndk::ScopedAStatus getHandle(const std::string& in_name, int32_t in_flags,
                                 ScopedFileDescriptor* _aidl_return) override {
    int fd = -1;
    const auto status = mBackend.openHandle(in_name, in_flags, &fd);
    if (status.missing) {
      ALOGD("HandleFactory::getHandle missing! _hidl_mNamePathMap not found key: %s",
            in_name.c_str());
      return missingStatus();
    }
    _aidl_return->fd = ::ndk::ScopedFileDescriptor(fd);
    return ::ndk::ScopedAStatus::ok();
  }

  ::ndk::ScopedAStatus ioctrl(const std::string& in_name, int32_t in_flags, int32_t in_cmd,
                              int32_t in_param, HandleFactoryRet* _aidl_return) override {
    int32_t result = 0;
    int32_t param = in_param;
    const auto status = mBackend.ioctlNode(in_name, in_flags, in_cmd, in_param, &result, &param);
    if (status.missing) {
      ALOGD("HandleFactory::ioctrl missing! _hidl_mNamePathMap not found key: %s",
            in_name.c_str());
      return missingStatus();
    }
    if (status.error != 0) {
      ALOGE("HandleFactory::ioctrl failed! open key: %s errno: %d", in_name.c_str(), status.error);
      return errnoStatus(status.error);
    }
    _aidl_return->result = result;
    _aidl_return->param = param;
    return ::ndk::ScopedAStatus::ok();
  }

  ::ndk::ScopedAStatus read(const std::string& in_name, int32_t in_flags,
                            HandleFactoryRet* _aidl_return) override {
    int32_t result = 0;
    std::string data;
    const auto status = mBackend.readNode(in_name, in_flags, &result, &data);
    if (status.missing) {
      ALOGD("HandleFactory::read missing! _hidl_mNamePathMap not found key: %s", in_name.c_str());
      return missingStatus();
    }
    if (status.error != 0) {
      ALOGE("HandleFactory::read failed! open/read key: %s errno: %d", in_name.c_str(),
            status.error);
      return errnoStatus(status.error);
    }
    _aidl_return->result = result;
    _aidl_return->data = data;
    return ::ndk::ScopedAStatus::ok();
  }

  ::ndk::ScopedAStatus write(const std::string& in_name, int32_t in_flags,
                             const std::string& in_data, int32_t* _aidl_return) override {
    int32_t written = 0;
    const auto status = mBackend.writeNode(in_name, in_flags, in_data, &written);
    if (status.missing) {
      ALOGD("HandleFactory::write missing! _hidl_mNamePathMap not found key: %s", in_name.c_str());
      return missingStatus();
    }
    if (status.error != 0) {
      ALOGE("HandleFactory::write failed! open/write key: %s errno: %d", in_name.c_str(),
            status.error);
      return errnoStatus(status.error);
    }
    *_aidl_return = written;
    return ::ndk::ScopedAStatus::ok();
  }

 private:
  HandleNodeBackend mBackend;
};

constexpr const char* kTag = LOG_TAG;
constexpr const char* kInstance = "vendor.oplus.hardware.handlefactory.IHandleFactory/default";

}  // namespace

int main() {
  std::shared_ptr<HandleFactoryService> service =
      ::ndk::SharedRefBase::make<HandleFactoryService>();

  AIBinder_markVintfStability(service->asBinder().get());

  const binder_status_t status = AServiceManager_addService(service->asBinder().get(), kInstance);
  if (status != STATUS_OK) {
    ALOGE("%s: failed to register %s (binder status %d)", kTag, kInstance, status);
    return 1;
  }

  ALOGI("%s: registered %s", kTag, kInstance);

  ABinderProcess_startThreadPool();
  ABinderProcess_joinThreadPool();
  return 0;
}
