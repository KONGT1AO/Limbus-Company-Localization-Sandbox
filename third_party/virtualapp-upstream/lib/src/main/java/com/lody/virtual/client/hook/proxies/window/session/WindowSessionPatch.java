package com.lody.virtual.client.hook.proxies.window.session;

import android.os.IInterface;

import com.lody.virtual.client.core.VirtualCore;
import com.lody.virtual.client.hook.base.MethodInvocationProxy;
import com.lody.virtual.client.hook.base.MethodInvocationStub;

import java.lang.reflect.Method;

import mirror.android.view.WindowManagerGlobal;

/**
 * @author Lody
 */
public class WindowSessionPatch extends MethodInvocationProxy<MethodInvocationStub<IInterface>> {
    private static final int ADD_PERMISSION_DENIED = WindowManagerGlobal.ADD_PERMISSION_DENIED != null
            ? WindowManagerGlobal.ADD_PERMISSION_DENIED.get() : -8;

	public WindowSessionPatch(IInterface session) {
		super(new MethodInvocationStub<>(session));
	}

	@Override
    public void onBindMethods() {
        addMethodProxy(new BaseMethodProxy("add"));
        addMethodProxy(new AddToDisplayProxy("addToDisplay"));
        // Android 11+ (API 30+) ViewRootImpl 添加 Dialog（含 Unity 软键盘对话框）改走 *AsUser 接口。
        addMethodProxy(new AddToDisplayProxy("addToDisplayAsUser"));
        addMethodProxy(new BaseMethodProxy("addToDisplayWithoutInputChannel"));
        addMethodProxy(new BaseMethodProxy("addToDisplayWithoutInputChannelAsUser"));
        addMethodProxy(new BaseMethodProxy("addWithoutInputChannel"));
		addMethodProxy(new Relayout("relayout"));
        addMethodProxy(new Relayout("relayoutAsync"));
	}

    private static final class AddToDisplayProxy extends BaseMethodProxy {
        AddToDisplayProxy(String name) {
            super(name);
        }

        @Override
        public Object call(Object who, Method method, Object... args) throws Throwable {
            if (isDrawOverlays() && VirtualCore.getConfig().isDisableDrawOverlays(getAppPkg())) {
                return ADD_PERMISSION_DENIED;
            }
            return super.call(who, method, args);
        }
    }


	@Override
	public void inject() throws Throwable {
		// <EMPTY>
	}

	@Override
	public boolean isEnvBad() {
		return getInvocationStub().getProxyInterface() != null;
	}
}
