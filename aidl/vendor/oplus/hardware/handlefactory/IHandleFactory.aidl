package vendor.oplus.hardware.handlefactory;

import android.os.ScopedFileDescriptor;
import vendor.oplus.hardware.handlefactory.HandleFactoryRet;

@VintfStability
interface IHandleFactory {
    ScopedFileDescriptor getHandle(String name, int flags);
    HandleFactoryRet ioctrl(String name, int flags, int cmd, int param);
    HandleFactoryRet read(String name, int flags);
    int write(String name, int flags, String data);
}
