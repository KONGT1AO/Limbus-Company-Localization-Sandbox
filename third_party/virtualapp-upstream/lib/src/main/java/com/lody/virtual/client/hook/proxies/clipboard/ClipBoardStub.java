package com.lody.virtual.client.hook.proxies.clipboard;

import android.content.AttributionSource;
import android.content.ClipData;
import android.content.Context;
import android.os.Build;
import android.os.IInterface;
import android.os.Process;
import android.text.TextUtils;

import com.lody.virtual.client.core.VirtualCore;
import com.lody.virtual.client.hook.base.BinderInvocationProxy;
import com.lody.virtual.client.hook.base.MethodProxy;
import com.lody.virtual.client.hook.base.ReplaceLastPkgMethodProxy;
import com.lody.virtual.helper.compat.BuildCompat;
import com.lody.virtual.helper.utils.VLog;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;

import mirror.android.content.ClipboardManager;
import mirror.android.content.ClipboardManagerOreo;

import com.xdja.zs.IOnPrimaryClipChangedListener;
import com.xdja.zs.VAppPermissionManager;

/**
 * @author Lody
 * @see ClipboardManager
 */
public class ClipBoardStub extends BinderInvocationProxy {
    private static final String TAG = ClipBoardStub.class.getSimpleName();

    public ClipBoardStub() {
        super(getInterface(), Context.CLIPBOARD_SERVICE);
    }

    private static IInterface getInterface() {
        // android < 26
        if (ClipboardManager.getService != null) {
            return ClipboardManager.getService.call();
        } else if (ClipboardManagerOreo.mService != null) {
            android.content.ClipboardManager cm = (android.content.ClipboardManager)
                    VirtualCore.get().getContext().getSystemService(Context.CLIPBOARD_SERVICE);
            return ClipboardManagerOreo.mService.get(cm);
        } else if (ClipboardManagerOreo.sService != null) {
            //samsung
            return ClipboardManagerOreo.sService.get();
        } else {
            return null;
        }
    }

    @Override
    protected void onBindMethods() {
        super.onBindMethods();
        // 对所有未显式列举的 AOSP 新接口及各厂商私有 IClipboard 方法（如荣耀 hasHnPrimaryClip 等）
        // 统一修正调用方包名与 AttributionSource，防止 AppOpsManager.checkPackage 抛出 SecurityException。
        getInvocationStub().setDefaultMethodProxy(new DefaultClipboardMethodProxy());
        addMethodProxy(new ClipBoardMethodProxy("getPrimaryClip"));
        if (Build.VERSION.SDK_INT > Build.VERSION_CODES.JELLY_BEAN_MR1) {
            addMethodProxy(new ClipBoardMethodProxy("setPrimaryClip"));
            addMethodProxy(new ClipBoardMethodProxy("getPrimaryClipDescription"));
            addMethodProxy(new ClipBoardMethodProxy("hasPrimaryClip"));
            addMethodProxy(new ClipBoardMethodProxy("addPrimaryClipChangedListener"));
            addMethodProxy(new ClipBoardMethodProxy("removePrimaryClipChangedListener"));
            addMethodProxy(new ClipBoardMethodProxy("hasClipboardText"));
        }
    }

    @Override
    public void inject() throws Throwable {
        super.inject();
        if (ClipboardManagerOreo.mService != null) {
            android.content.ClipboardManager cm = (android.content.ClipboardManager)
                    VirtualCore.get().getContext().getSystemService(Context.CLIPBOARD_SERVICE);
            ClipboardManagerOreo.mService.set(cm, getInvocationStub().getProxyInterface());
        } else if (ClipboardManagerOreo.sService != null) {
            //samsung 8.0
            ClipboardManagerOreo.sService.set(getInvocationStub().getProxyInterface());
        }
    }

    private class ClipBoardMethodProxy extends ReplaceLastPkgMethodProxy {
        public ClipBoardMethodProxy(String name) {
            super(name);
        }

        @Override
        public Object call(Object who, Method method, Object... args) throws Throwable {
            String appPkg = getAppPkg();
            VLog.e(TAG, getMethodName() + " appPkg: " + appPkg);
            VAppPermissionManager vAppPermissionManager = VAppPermissionManager.get();
            switch (getMethodName()) {
                case "getPrimaryClip":
                    ClipData data = vAppPermissionManager.getClipData();
                    VLog.e(TAG, getMethodName() + " ClipData: " + (data == null ? "cache ClipData is null" : data.toString()));
                    return data;
                case "setPrimaryClip":
                    for (Object arg : args) {
                        if (arg == null) {
                            continue;
                        }
                        if (arg instanceof ClipData) {
                            ClipData clipData = (ClipData) arg;
                            if (clipData.getItemCount() == 0) {
                                continue;
                            }
                            CharSequence text = clipData.getItemAt(0).toString();
                            if (TextUtils.isEmpty(text)) {
                                VLog.e(TAG, getMethodName() + " clip data is null do not cache");
                                continue;
                            }
                            VLog.e(TAG, getMethodName() + " cache ClipData: " + clipData.toString());
                            vAppPermissionManager.cacheClipData(clipData);
                        }
                    }
                    VLog.e(TAG, getMethodName() + " call Primary Clip Changed Listener");
                    vAppPermissionManager.callPrimaryClipChangedListener();
                    return null;
                case "hasPrimaryClip":
                case "hasClipboardText":
                    ClipData clipData = vAppPermissionManager.getClipData();
                    VLog.e(TAG, getMethodName() + " clipData: " + (clipData != null));
                    return clipData != null;
                case "getPrimaryClipDescription":
                    ClipData cd = vAppPermissionManager.getClipData();
                    VLog.e(TAG, getMethodName() + " clipData: " + (cd != null));
                    return cd == null ? null : cd.getDescription();
                case "addPrimaryClipChangedListener":
                    for (Object arg : args) {
                        if (arg == null) {
                            continue;
                        }
                        if (arg instanceof IOnPrimaryClipChangedListener.Stub) {
                            IOnPrimaryClipChangedListener listener = (IOnPrimaryClipChangedListener) arg;
                            VLog.e(TAG, getMethodName() + " addPrimaryClipChangedListener ok");
                            vAppPermissionManager.cachePrimaryClipChangedListener(listener);
                        }
                    }
                    return invokeSanitizedClipboardMethod(who, method, args, appPkg, getHostPkg());
                case "removePrimaryClipChangedListener":
                    VLog.e(TAG, getMethodName() + " removePrimaryClipChangedListener ok");
                    vAppPermissionManager.removePrimaryClipChangedListener();
                    return invokeSanitizedClipboardMethod(who, method, args, appPkg, getHostPkg());
                default:
                    return invokeSanitizedClipboardMethod(who, method, args, appPkg, getHostPkg());
            }
        }
    }

    /**
     * 兜底拦截所有未硬编码的 IClipboard 方法（包括荣耀 MagicOS 的 hasHnPrimaryClip / getHnPrimaryClip
     * 以及其他厂商或高版本 Android 新增接口），避免虚拟包名透传至系统剪贴板服务触发 SecurityException。
     */
    private class DefaultClipboardMethodProxy extends MethodProxy {
        @Override
        public String getMethodName() {
            return "*";
        }

        @Override
        public Object call(Object who, Method method, Object... args) throws Throwable {
            return invokeSanitizedClipboardMethod(who, method, args, getAppPkg(), getHostPkg());
        }
    }

    private static Object invokeSanitizedClipboardMethod(
            Object who, Method method, Object[] args, String appPkg, String hostPkg
    ) throws Throwable {
        sanitizeClipboardArgs(args, appPkg, hostPkg, Process.myUid());
        try {
            return method.invoke(who, args);
        } catch (Throwable error) {
            Throwable cause = error instanceof InvocationTargetException
                    && ((InvocationTargetException) error).getTargetException() != null
                    ? ((InvocationTargetException) error).getTargetException()
                    : error;
            if (cause instanceof SecurityException) {
                VLog.w(TAG, "Suppressed clipboard SecurityException on %s: %s",
                        method.getName(), cause.getMessage());
                return fallbackValueForReturnType(method.getReturnType());
            }
            throw cause;
        }
    }

    /**
     * 将 IClipboard 参数列表中携带的虚拟包名与 AttributionSource 精确替换为宿主身份，
     * 保留非包名字符串参数（例如 Android 12+ 的 attributionTag）不被误改。
     */
    public static boolean sanitizeClipboardArgs(
            Object[] args, String appPkg, String hostPkg, int hostUid
    ) {
        if (args == null || hostPkg == null || hostPkg.isEmpty()) {
            return false;
        }
        boolean modified = false;
        for (int i = 0; i < args.length; i++) {
            Object arg = args[i];
            if (arg instanceof String) {
                if (appPkg != null && appPkg.equals(arg)) {
                    args[i] = hostPkg;
                    modified = true;
                }
            } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
                    && arg instanceof AttributionSource) {
                AttributionSource original = (AttributionSource) arg;
                if ((appPkg != null && appPkg.equals(original.getPackageName()))
                        || (hostUid > 0 && original.getUid() != hostUid)) {
                    AttributionSource.Builder builder = new AttributionSource.Builder(
                            hostUid > 0 ? hostUid : original.getUid())
                            .setPackageName(hostPkg);
                    if (original.getAttributionTag() != null) {
                        builder.setAttributionTag(original.getAttributionTag());
                    }
                    args[i] = builder.build();
                    modified = true;
                }
            }
        }
        return modified;
    }

    /**
     * 当厂商剪贴板服务仍因权限策略抛出 SecurityException 时，按返回类型提供安全默认值，
     * 避免剪贴板查询（如 TextView.canPaste）导致游戏主线程崩溃。
     */
    public static Object fallbackValueForReturnType(Class<?> returnType) {
        if (returnType == null || returnType == void.class || returnType == Void.class) {
            return null;
        }
        if (returnType == boolean.class || returnType == Boolean.class) {
            return Boolean.FALSE;
        }
        if (returnType == int.class || returnType == Integer.class) {
            return 0;
        }
        if (returnType == long.class || returnType == Long.class) {
            return 0L;
        }
        if (returnType == float.class || returnType == Float.class) {
            return 0f;
        }
        if (returnType == double.class || returnType == Double.class) {
            return 0d;
        }
        if (returnType == short.class || returnType == Short.class) {
            return (short) 0;
        }
        if (returnType == byte.class || returnType == Byte.class) {
            return (byte) 0;
        }
        if (returnType == char.class || returnType == Character.class) {
            return '\0';
        }
        return null;
    }
}
