package com.lody.virtual.client.hook.proxies.window;

import android.content.Context;
import android.os.Build;
import android.os.IInterface;

import com.lody.virtual.client.hook.base.BinderInvocationProxy;
import com.lody.virtual.client.hook.annotations.Inject;
import com.lody.virtual.client.hook.base.StaticMethodProxy;
import com.lody.virtual.client.hook.proxies.window.session.WindowSessionPatch;

import java.lang.reflect.Proxy;

import mirror.android.view.Display;
import mirror.android.view.IWindowManager;
import mirror.android.view.WindowManagerGlobal;
import mirror.com.android.internal.policy.PhoneWindow;

/**
 * @author Lody
 */
@Inject(MethodProxies.class)
public class WindowManagerStub extends BinderInvocationProxy {

    public WindowManagerStub() {
        super(IWindowManager.Stub.asInterface, Context.WINDOW_SERVICE);
    }

    @Override
    public void inject() throws Throwable {
        super.inject();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            if (WindowManagerGlobal.sWindowManagerService != null) {
                WindowManagerGlobal.sWindowManagerService.set(getInvocationStub().getProxyInterface());
            }
            if (WindowManagerGlobal.sWindowSession != null) {
                // 若注入前已缓存原始 IWindowSession，一并包装为 WindowSessionPatch，避免漏改弹窗包名。
                IInterface existingSession = WindowManagerGlobal.sWindowSession.get();
                if (existingSession != null && !Proxy.isProxyClass(existingSession.getClass())) {
                    WindowSessionPatch patch = new WindowSessionPatch(existingSession);
                    WindowManagerGlobal.sWindowSession.set(patch.getInvocationStub().getProxyInterface());
                }
            }
        } else {
            if (Display.sWindowManager != null) {
                Display.sWindowManager.set(getInvocationStub().getProxyInterface());
            }
        }
        if (PhoneWindow.TYPE != null) {
            PhoneWindow.sWindowManager.set(getInvocationStub().getProxyInterface());
        }
    }

    @Override
    protected void onBindMethods() {
        super.onBindMethods();
        addMethodProxy(new StaticMethodProxy("addAppToken"));
        addMethodProxy(new StaticMethodProxy("setScreenCaptureDisabled"));
    }
}
