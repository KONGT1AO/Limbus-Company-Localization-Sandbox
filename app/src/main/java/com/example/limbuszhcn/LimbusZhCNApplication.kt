package com.example.limbuszhcn

import android.app.Notification
import android.app.Application
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.ComponentCallbacks2
import android.content.Intent
import android.content.pm.ShortcutManager
import android.os.Build
import android.os.FileObserver
import android.os.Process
import android.webkit.WebView
import com.lody.virtual.client.NativeEngine
import com.lody.virtual.client.VClient
import com.lody.virtual.client.core.SettingConfig
import com.lody.virtual.client.core.VirtualCore
import com.lody.virtual.client.stub.HiddenForeNotification
import com.lody.virtual.helper.compat.LimbusAuthenticationCompat
import com.lody.virtual.helper.compat.NotificationChannelCompat
import java.io.File
import java.util.concurrent.Executors

/**
 * 初始化汉化器宿主进程及 VirtualApp 容器运行时。
 *
 * 主进程、容器服务进程和虚拟应用进程都会创建该 Application，因此初始化逻辑必须可重复执行。
 */
class LimbusZhCNApplication : Application() {
    /**
     * 在各进程创建早期启动 VirtualApp，使后续组件能够安全访问虚拟包管理服务。
     *
     * @param base Android 为当前进程提供的基础上下文
     */
    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(base)
        // 在 VirtualApp 初始化前安装持久日志，才能保留 vivo 等系统在启动早期杀进程时的现场。
        PersistentDiagnosticLog.install(base)
        PersistentDiagnosticLog.info(
            TAG,
            "attachBaseContext pid=${Process.myPid()} process=${base.getProcessNameForLog()} package=$packageName"
        )
        configureProcessWebViewDataDirectory(base)
        invalidateStaleGmsChimeraConfig(base)
        runCatching {
            VirtualCore.get().startup(this, LimbusVirtualConfig(packageName))
            PersistentDiagnosticLog.info(TAG, "VirtualCore.startup success pid=${Process.myPid()}")
        }.onFailure { error ->
            PersistentDiagnosticLog.error(TAG, "VirtualApp startup failed", error)
        }
    }

    private fun configureProcessWebViewDataDirectory(context: Context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.P) {
            return
        }
        val processName = runCatching { Application.getProcessName() }.getOrNull()
        val suffix = LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(
            processName,
            context.packageName
        ) ?: return
        runCatching {
            WebView.setDataDirectorySuffix(suffix)
            PersistentDiagnosticLog.info(
                TAG,
                "Configured WebView data directory suffix=$suffix process=$processName"
            )
        }.onFailure { error ->
            PersistentDiagnosticLog.warn(
                TAG,
                "Unable to configure WebView data directory suffix=$suffix process=$processName",
                error
            )
        }
    }

    private fun invalidateStaleGmsChimeraConfig(context: Context) {
        runCatching {
            val hostApk = File(context.applicationInfo.sourceDir)
            val config = File(
                context.applicationInfo.dataDir,
                "virtual/data/user_de/0/com.google.android.gms/app_chimera/current_config.fb"
            )
            if (config.isFile && config.lastModified() < hostApk.lastModified()) {
                val deleted = config.delete()
                PersistentDiagnosticLog.info(
                    TAG,
                    "Invalidated stale virtual GMS Chimera config deleted=$deleted " +
                        "configMtime=${config.lastModified()} hostApkMtime=${hostApk.lastModified()}"
                )
            }
        }.onFailure { error ->
            PersistentDiagnosticLog.warn(TAG, "Unable to invalidate stale virtual GMS Chimera config", error)
        }
    }

    /**
     * 完成 VirtualApp 的进程级初始化，并记录当前进程便于真机诊断。
     */
    override fun onCreate() {
        super.onCreate()
        PersistentDiagnosticLog.info(
            TAG,
            "Application.onCreate pid=${Process.myPid()} process=${getProcessNameForLog()} package=$packageName"
        )
        runCatching {
            VirtualCore.get().initialize(object : VirtualCore.VirtualInitializer() {})
            PersistentDiagnosticLog.info(TAG, "VirtualCore.initialize success pid=${Process.myPid()}")
        }.onFailure { error ->
            PersistentDiagnosticLog.error(TAG, "VirtualApp initialize failed", error)
        }
        registerVirtualProcessThreadDumpObserver()
    }

    /**
     * 在虚拟应用子进程（:p*）通过内核 FileObserver 监听诊断触发文件。
     *
     * 相比系统广播，FileObserver 不经过 VirtualApp 的 AMS/广播改写，且运行在独立后台线程，
     * 即使游戏主线程或 UnityMain 发生卡死也能立刻抓取原生调用栈。
     */
    private fun registerVirtualProcessThreadDumpObserver() {
        val processName = getProcessNameForLog()
        if (!processName.contains(":p")) {
            return
        }
        runCatching {
            val diagDir = File(noBackupFilesDir, "diagnostics").apply { mkdirs() }
            val mask = FileObserver.CLOSE_WRITE or FileObserver.MOVED_TO
            val observer = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                object : FileObserver(diagDir, mask) {
                    override fun onEvent(event: Int, path: String?) {
                        if (path == THREAD_DUMP_TRIGGER_FILE_NAME) {
                            triggerLimbusThreadDumpAsync("diagnostics-export")
                        }
                    }
                }
            } else {
                @Suppress("DEPRECATION")
                object : FileObserver(diagDir.absolutePath, mask) {
                    override fun onEvent(event: Int, path: String?) {
                        if (path == THREAD_DUMP_TRIGGER_FILE_NAME) {
                            triggerLimbusThreadDumpAsync("diagnostics-export")
                        }
                    }
                }
            }
            observer.startWatching()
            activeThreadDumpObserver = observer
            PersistentDiagnosticLog.info(
                TAG,
                "Registered thread dump FileObserver dir=${diagDir.absolutePath} process=$processName"
            )
        }.onFailure { error ->
            PersistentDiagnosticLog.warn(
                TAG,
                "Unable to register thread dump FileObserver process=$processName",
                error
            )
        }
    }

    private fun triggerLimbusThreadDumpAsync(reason: String) {
        threadDumpExecutor.execute {
            runCatching {
                val client = VClient.get()
                if (client.isAppRunning && LIMBUS_PACKAGE_NAME == client.currentPackage) {
                    val sampled = NativeEngine.dumpLimbusThreadBacktraces(reason)
                    com.lody.virtual.client.hook.delegate.AppInstrumentation.dumpLimbusJavaThreadStacks(reason)
                    PersistentDiagnosticLog.info(
                        TAG,
                        "Dumped Limbus native thread backtraces reason=$reason sampled=$sampled pid=${Process.myPid()}"
                    )
                }
            }.onFailure { error ->
                PersistentDiagnosticLog.warn(
                    TAG,
                    "Unable to dump Limbus native thread backtraces reason=$reason",
                    error
                )
            }
        }
    }

    /**
     * 系统进入低内存或关键内存状态时释放宿主 Java 堆中的可回收对象。
     *
     * 游戏资源与运行态数据不会被清理；该处理只针对当前进程中已失去引用的临时对象。
     */
    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (
            level >= ComponentCallbacks2.TRIM_MEMORY_COMPLETE ||
            level == ComponentCallbacks2.TRIM_MEMORY_RUNNING_LOW ||
            level == ComponentCallbacks2.TRIM_MEMORY_RUNNING_CRITICAL
        ) {
            releaseTransientMemory("onTrimMemory:$level")
        }
    }

    /** 传统低内存回调到来时同样回收宿主临时对象。 */
    override fun onLowMemory() {
        releaseTransientMemory("onLowMemory")
        super.onLowMemory()
    }

    private fun releaseTransientMemory(source: String) {
        val runtime = Runtime.getRuntime()
        val before = runtime.totalMemory() - runtime.freeMemory()
        PersistentDiagnosticLog.warn(
            TAG,
            "Host memory trim source=$source heapUsedBefore=$before"
        )
        runtime.gc()
        val after = runtime.totalMemory() - runtime.freeMemory()
        PersistentDiagnosticLog.info(
            TAG,
            "Host memory trim completed source=$source heapUsedAfter=$after"
        )
    }

    private class LimbusVirtualConfig(
        private val hostPackageName: String
    ) : SettingConfig() {
        override fun getHostPackageName(): String = hostPackageName

        override fun getPluginEnginePackageName(): String? = null

        override fun isAllowCreateShortcut(): Boolean = false

        override fun isHideForegroundNotification(): Boolean = true

        /**
         * 构建可被 Android 识别的容器前台通知。
         *
         * Android 要求前台通知必须带有效的小图标；若沿用 VirtualApp 的空通知，
         * ColorOS 会把通知判定为损坏，容器服务也更容易在内存整理时被回收。
         *
         * @return 带小图标、说明文字和常驻标记的前台服务通知
         */
        override fun getForegroundNotification(): Notification {
            return buildForegroundNotification(VirtualCore.get().context)
        }
    }

    companion object {
        private const val TAG = "LimbusZhCNApp"
        private const val SHORTCUT_ID_PREFIX = "limbus_fg_icon_"

        /** 清理早期通知头像实验写入的动态/长期快捷方式，防止在系统层面产生残留。 */
        fun clearLegacyNotificationShortcuts(context: Context) {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N_MR1) {
                return
            }
            runCatching {
                val shortcutManager =
                    context.getSystemService(ShortcutManager::class.java) ?: return
                val legacyIds = AppIconPreset.entries.map { "$SHORTCUT_ID_PREFIX${it.id}" }
                shortcutManager.removeDynamicShortcuts(legacyIds)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    shortcutManager.removeLongLivedShortcuts(legacyIds)
                }
            }.onFailure { error ->
                PersistentDiagnosticLog.warn(
                    TAG,
                    "Unable to clear legacy notification shortcuts",
                    error
                )
            }
        }

        /** 构建当前选中角色图标驱动的容器前台通知（动态更新状态栏小图标）。 */
        fun buildForegroundNotification(
            context: Context,
            preset: AppIconPreset = AppIconManager.currentPreset(context)
        ): Notification {
            val openLauncherIntent = Intent(context, MainActivity::class.java).apply {
                flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            }
            val contentIntent = PendingIntent.getActivity(
                context,
                HiddenForeNotification.FOREGROUND_NOTIFICATION_ID,
                openLauncherIntent,
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
            )
            return NotificationChannelCompat.createBuilder(
                context,
                NotificationChannelCompat.DAEMON_ID
            ).apply {
                setSmallIcon(preset.iconRes)
                setContentTitle("边狱公司后台运行")
                setContentText("正在维护容器和游戏运行环境")
                setContentIntent(contentIntent)
                setOngoing(true)
                setCategory(Notification.CATEGORY_SERVICE)
                setSound(null)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
                    setVisibility(Notification.VISIBILITY_SECRET)
                }
            }.build()
        }

        /** 若容器前台通知当前正在展示，则立刻以新选中角色图标刷新，避免空闲时误弹通知。 */
        const val THREAD_DUMP_TRIGGER_FILE_NAME = ".limbus_thread_dump_trigger"
        private const val LIMBUS_PACKAGE_NAME = "com.ProjectMoon.LimbusCompany"
        @Volatile
        private var activeThreadDumpObserver: FileObserver? = null
        private val threadDumpExecutor = Executors.newSingleThreadExecutor { runnable ->
            Thread(runnable, "LimbusThreadDump").apply { isDaemon = true }
        }

        fun refreshForegroundNotificationIfActive(
            context: Context,
            preset: AppIconPreset = AppIconManager.currentPreset(context)
        ) {
            runCatching {
                val notificationManager =
                    context.getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager
                        ?: return
                val isActive = notificationManager.activeNotifications.any {
                    it.id == HiddenForeNotification.FOREGROUND_NOTIFICATION_ID
                }
                if (isActive) {
                    notificationManager.notify(
                        HiddenForeNotification.FOREGROUND_NOTIFICATION_ID,
                        buildForegroundNotification(context, preset)
                    )
                    PersistentDiagnosticLog.info(
                        TAG,
                        "Refreshed active foreground notification icon preset=${preset.id}"
                    )
                }
            }.onFailure { error ->
                PersistentDiagnosticLog.warn(
                    TAG,
                    "Unable to refresh active foreground notification",
                    error
                )
            }
        }
    }
}

private fun Context.getProcessNameForLog(): String =
    runCatching {
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.P) {
            Application.getProcessName()
        } else {
            val manager = getSystemService(Context.ACTIVITY_SERVICE) as android.app.ActivityManager
            val pid = Process.myPid()
            manager.runningAppProcesses?.firstOrNull { it.pid == pid }?.processName ?: "unknown"
        }
    }.getOrDefault("unknown")
