package com.lody.virtual.client.stub;

import android.app.Notification;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.ServiceInfo;
import android.content.res.Configuration;
import android.os.Build;
import android.os.IBinder;
import android.os.Process;

import com.lody.virtual.client.VClient;
import com.lody.virtual.client.core.VirtualCore;
import com.lody.virtual.client.hook.delegate.LimbusGameSessionTracker;
import com.lody.virtual.client.service.ServiceManager;
import com.lody.virtual.helper.utils.VLog;

/**
 * 虚拟进程宿主守护服务，运行于具体的虚拟进程槽位 (:p0 ~ :p99)。
 *
 * <p>全新架构：
 * 1. 独占唯一的 2781 前台服务通知（仅在游戏活跃时由游戏主进程发起，无第二条通知，无多进程冲突）；
 * 2. 彻底拔除周期性后台 Binder 心跳，顺应现代 Android Freezer 冻结调度，杜绝后台唤醒造成的死锁；
 * 3. 通过 bindService(KeepAliveService, BIND_IMPORTANT) 将前台优先级传递给容器服务进程 (:x)；
 * 4. 游戏退出或任务划掉时，彻底清理通知并解除对引擎进程的绑定。</p>
 *
 * @author Lody
 */
public abstract class ShadowService extends Service {
    private static final ServiceManager sServiceManager = ServiceManager.get();
    public static final String ACTION_LIMBUS_GAME_GUARD_START =
            "com.lody.virtual.action.LIMBUS_GAME_GUARD_START";
    public static final String ACTION_LIMBUS_GAME_GUARD_STOP =
            "com.lody.virtual.action.LIMBUS_GAME_GUARD_STOP";

    private boolean limbusGameGuardForeground;
    private boolean mEngineBound = false;

    private final ServiceConnection mEngineConnection = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {
            VLog.i("LimbusVA", "Connected to engine KeepAliveService from game guard pid=" + Process.myPid());
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            VLog.i("LimbusVA", "Disconnected from engine KeepAliveService pid=" + Process.myPid());
        }
    };

    /**
     * Starts the foreground guard in the virtual process slot that hosts the game.
     */
    public static boolean startLimbusGameGuard(Context context, int vpid) {
        if (context == null || vpid < 0 || vpid >= StubManifest.STUB_COUNT) {
            VLog.w("LimbusVA", "Rejected Limbus game guard request vpid=" + vpid);
            return false;
        }
        Intent intent = new Intent(ACTION_LIMBUS_GAME_GUARD_START);
        intent.setComponent(new ComponentName(
                StubManifest.PACKAGE_NAME,
                StubManifest.getStubServiceName(vpid)
        ));
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                context.startForegroundService(intent);
            } else {
                context.startService(intent);
            }
            return true;
        } catch (Throwable error) {
            VLog.w("LimbusVA", "Unable to start Limbus game guard vpid=" + vpid + ": " + error);
            return false;
        }
    }

    public static boolean stopLimbusGameGuard(Context context, int vpid) {
        if (context == null || vpid < 0 || vpid >= StubManifest.STUB_COUNT) {
            return false;
        }
        Intent intent = new Intent(ACTION_LIMBUS_GAME_GUARD_STOP);
        intent.setComponent(new ComponentName(
                StubManifest.PACKAGE_NAME,
                StubManifest.getStubServiceName(vpid)
        ));
        try {
            context.startService(intent);
            return true;
        } catch (Throwable error) {
            VLog.w("LimbusVA", "Unable to stop Limbus game guard vpid=" + vpid + ": " + error);
            return false;
        }
    }

    public static boolean isLimbusGameGuardAction(Intent intent) {
        return intent != null && ACTION_LIMBUS_GAME_GUARD_START.equals(intent.getAction());
    }

    public static boolean isLimbusGameGuardStopAction(Intent intent) {
        return intent != null && ACTION_LIMBUS_GAME_GUARD_STOP.equals(intent.getAction());
    }

    public static boolean usesSpecialUseForegroundType(int sdkInt) {
        return sdkInt >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE;
    }

    private void bindKeepAliveEngine() {
        if (mEngineBound) {
            return;
        }
        try {
            Intent intent = new Intent(this, KeepAliveService.class);
            mEngineBound = bindService(intent, mEngineConnection, Context.BIND_AUTO_CREATE | Context.BIND_IMPORTANT);
            VLog.i("LimbusVA", "Bound to engine KeepAliveService bound=" + mEngineBound);
        } catch (Throwable error) {
            VLog.w("LimbusVA", "Failed to bind KeepAliveService: " + error);
        }
    }

    private void unbindKeepAliveEngine() {
        if (!mEngineBound) {
            return;
        }
        try {
            unbindService(mEngineConnection);
            VLog.i("LimbusVA", "Unbound from engine KeepAliveService");
        } catch (Throwable error) {
            VLog.w("LimbusVA", "Failed to unbind KeepAliveService: " + error);
        } finally {
            mEngineBound = false;
        }
    }

    private void promoteLimbusGameGuard() {
        if (limbusGameGuardForeground) {
            return;
        }
        try {
            Notification notification = VirtualCore.getConfig().getForegroundNotification();
            if (usesSpecialUseForegroundType(Build.VERSION.SDK_INT)) {
                startForeground(
                        HiddenForeNotification.FOREGROUND_NOTIFICATION_ID,
                        notification,
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
                );
            } else {
                startForeground(HiddenForeNotification.FOREGROUND_NOTIFICATION_ID, notification);
            }
            limbusGameGuardForeground = true;
            bindKeepAliveEngine();
            VLog.i("LimbusVA", "Limbus game guard foreground active pid=" + Process.myPid());
        } catch (Throwable error) {
            VLog.w("LimbusVA", "Unable to promote Limbus game guard: " + error);
        }
    }

    private void stopLimbusGameGuard(boolean removeNotification) {
        if (!limbusGameGuardForeground && !mEngineBound) {
            return;
        }
        try {
            unbindKeepAliveEngine();
            if (removeNotification) {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                    stopForeground(STOP_FOREGROUND_REMOVE);
                } else {
                    stopForeground(true);
                }
            } else {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                    stopForeground(STOP_FOREGROUND_DETACH);
                } else {
                    stopForeground(false);
                }
            }
            limbusGameGuardForeground = false;
            VLog.i("LimbusVA", "Limbus game guard foreground stopped pid="
                    + Process.myPid() + " removeNotification=" + removeNotification);
        } catch (Throwable error) {
            VLog.w("LimbusVA", "Unable to demote Limbus game guard removeNotification="
                    + removeNotification + ": " + error);
        }
    }

    private boolean checkProcessStatus() {
        if (VClient.get().getClientConfig() == null) {
            stopSelf();
            VLog.w("ServiceManager", "checkProcessStatus:false, clientConfig=null");
            return false;
        }
        return true;
    }

    @Override
    public IBinder onBind(Intent intent) {
        if (!checkProcessStatus()) {
            return null;
        }
        return sServiceManager.onBind(intent);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (!checkProcessStatus()) {
            return START_NOT_STICKY;
        }
        if (isLimbusGameGuardStopAction(intent)) {
            // A replacement activity may already own this slot by the time STOP arrives.
            if (!LimbusGameSessionTracker.get().canStopGameGuard()) {
                return START_NOT_STICKY;
            }
            stopLimbusGameGuard(true);
            stopSelfResult(startId);
            return START_NOT_STICKY;
        }
        if (isLimbusGameGuardAction(intent)) {
            promoteLimbusGameGuard();
            return START_NOT_STICKY;
        }
        if (intent == null) {
            return START_NOT_STICKY;
        }
        try {
            sServiceManager.onStartCommand(intent, flags);
        } catch (Exception e) {
            e.printStackTrace();
        }
        return START_NOT_STICKY;
    }

    @Override
    public boolean onUnbind(Intent intent) {
        if (!checkProcessStatus()) {
            return false;
        }
        sServiceManager.onUnbind(intent);
        return false;
    }

    @Override
    public void onLowMemory() {
        sServiceManager.onLowMemory();
    }

    @Override
    public void onTrimMemory(int level) {
        sServiceManager.onTrimMemory(level);
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        sServiceManager.onConfigurationChanged(newConfig);
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        if (VClient.get().isAppRunning()
                && "com.ProjectMoon.LimbusCompany".equals(VClient.get().getCurrentPackage())) {
            VLog.i("LimbusVA", "Limbus game guard task removed");
            LimbusGameSessionTracker.get().onGameTaskRemoved(this);
            stopLimbusGameGuard(true);
            stopSelf();
        }
        super.onTaskRemoved(rootIntent);
    }

    @Override
    public void onDestroy() {
        stopLimbusGameGuard(true);
        sServiceManager.onDestroy();
    }

    public static class P0 extends ShadowService {
    }

    public static class P1 extends ShadowService {
    }

    public static class P2 extends ShadowService {
    }

    public static class P3 extends ShadowService {
    }

    public static class P4 extends ShadowService {
    }

    public static class P5 extends ShadowService {
    }

    public static class P6 extends ShadowService {
    }

    public static class P7 extends ShadowService {
    }

    public static class P8 extends ShadowService {
    }

    public static class P9 extends ShadowService {
    }

    public static class P10 extends ShadowService {
    }

    public static class P11 extends ShadowService {
    }

    public static class P12 extends ShadowService {
    }

    public static class P13 extends ShadowService {
    }

    public static class P14 extends ShadowService {
    }

    public static class P15 extends ShadowService {
    }

    public static class P16 extends ShadowService {
    }

    public static class P17 extends ShadowService {
    }

    public static class P18 extends ShadowService {
    }

    public static class P19 extends ShadowService {
    }

    public static class P20 extends ShadowService {
    }

    public static class P21 extends ShadowService {
    }

    public static class P22 extends ShadowService {
    }

    public static class P23 extends ShadowService {
    }

    public static class P24 extends ShadowService {
    }

    public static class P25 extends ShadowService {
    }

    public static class P26 extends ShadowService {
    }

    public static class P27 extends ShadowService {
    }

    public static class P28 extends ShadowService {
    }

    public static class P29 extends ShadowService {
    }

    public static class P30 extends ShadowService {
    }

    public static class P31 extends ShadowService {
    }

    public static class P32 extends ShadowService {
    }

    public static class P33 extends ShadowService {
    }

    public static class P34 extends ShadowService {
    }

    public static class P35 extends ShadowService {
    }

    public static class P36 extends ShadowService {
    }

    public static class P37 extends ShadowService {
    }

    public static class P38 extends ShadowService {
    }

    public static class P39 extends ShadowService {
    }

    public static class P40 extends ShadowService {
    }

    public static class P41 extends ShadowService {
    }

    public static class P42 extends ShadowService {
    }

    public static class P43 extends ShadowService {
    }

    public static class P44 extends ShadowService {
    }

    public static class P45 extends ShadowService {
    }

    public static class P46 extends ShadowService {
    }

    public static class P47 extends ShadowService {
    }

    public static class P48 extends ShadowService {
    }

    public static class P49 extends ShadowService {
    }

    public static class P50 extends ShadowService {
    }

    public static class P51 extends ShadowService {
    }

    public static class P52 extends ShadowService {
    }

    public static class P53 extends ShadowService {
    }

    public static class P54 extends ShadowService {
    }

    public static class P55 extends ShadowService {
    }

    public static class P56 extends ShadowService {
    }

    public static class P57 extends ShadowService {
    }

    public static class P58 extends ShadowService {
    }

    public static class P59 extends ShadowService {
    }

    public static class P60 extends ShadowService {
    }

    public static class P61 extends ShadowService {
    }

    public static class P62 extends ShadowService {
    }

    public static class P63 extends ShadowService {
    }

    public static class P64 extends ShadowService {
    }

    public static class P65 extends ShadowService {
    }

    public static class P66 extends ShadowService {
    }

    public static class P67 extends ShadowService {
    }

    public static class P68 extends ShadowService {
    }

    public static class P69 extends ShadowService {
    }

    public static class P70 extends ShadowService {
    }

    public static class P71 extends ShadowService {
    }

    public static class P72 extends ShadowService {
    }

    public static class P73 extends ShadowService {
    }

    public static class P74 extends ShadowService {
    }

    public static class P75 extends ShadowService {
    }

    public static class P76 extends ShadowService {
    }

    public static class P77 extends ShadowService {
    }

    public static class P78 extends ShadowService {
    }

    public static class P79 extends ShadowService {
    }

    public static class P80 extends ShadowService {
    }

    public static class P81 extends ShadowService {
    }

    public static class P82 extends ShadowService {
    }

    public static class P83 extends ShadowService {
    }

    public static class P84 extends ShadowService {
    }

    public static class P85 extends ShadowService {
    }

    public static class P86 extends ShadowService {
    }

    public static class P87 extends ShadowService {
    }

    public static class P88 extends ShadowService {
    }

    public static class P89 extends ShadowService {
    }

    public static class P90 extends ShadowService {
    }

    public static class P91 extends ShadowService {
    }

    public static class P92 extends ShadowService {
    }

    public static class P93 extends ShadowService {
    }

    public static class P94 extends ShadowService {
    }

    public static class P95 extends ShadowService {
    }

    public static class P96 extends ShadowService {
    }

    public static class P97 extends ShadowService {
    }

    public static class P98 extends ShadowService {
    }

    public static class P99 extends ShadowService {
    }

}
