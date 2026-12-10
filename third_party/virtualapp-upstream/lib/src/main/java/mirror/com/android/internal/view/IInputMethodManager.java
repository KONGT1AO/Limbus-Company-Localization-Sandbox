package mirror.com.android.internal.view;

import android.os.IBinder;
import android.os.IInterface;

import mirror.MethodParams;
import mirror.RefClass;
import mirror.RefStaticMethod;

public class IInputMethodManager {
    public static Class<?> TYPE = RefClass.load(IInputMethodManager.class, "com.android.internal.view.IInputMethodManager");

    public static class Stub {
        public static Class<?> TYPE = RefClass.load(Stub.class, "com.android.internal.view.IInputMethodManager$Stub");
        @MethodParams({IBinder.class})
        public static RefStaticMethod<IInterface> asInterface;
    }
}
