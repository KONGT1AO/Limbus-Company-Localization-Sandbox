package com.example.limbuszhcn.container

import android.app.ActivityManager
import android.content.Context
import android.content.Intent
import android.os.Process
import android.os.Build
import android.os.SystemClock
import android.util.Log
import java.io.File
import java.util.zip.ZipFile
import com.example.limbuszhcn.gamefs.GameResourceTransfer
import com.lody.virtual.client.hook.delegate.LimbusGameSessionTracker
import com.lody.virtual.client.ipc.VAccountManager
import com.lody.virtual.client.ipc.VActivityManager

internal enum class VirtualGameLaunchAction {
    RESUME_EXISTING,
    START_FRESH
}

internal data class LiveStubProcess(
    val pid: Int,
    val processName: String
)

internal fun isSessionStubProcessAlive(
    hostPackageName: String,
    sessionPid: Int,
    sessionVpid: Int,
    liveStubProcesses: List<LiveStubProcess>
): Boolean {
    if (sessionPid <= 0 || sessionVpid < 0) {
        return false
    }
    val expectedHost = "$hostPackageName:p$sessionVpid"
    val expectedDefault = "io.limbuspe.box:p$sessionVpid"
    return liveStubProcesses.any { process ->
        process.pid == sessionPid &&
            (process.processName == expectedHost || process.processName == expectedDefault)
    }
}

/**
 * 综合会话追踪记录与 VirtualApp 服务端状态判断目标游戏是否正在运行。
 *
 * 不能把任意 `:p{n}` 进程存活与残存任务卡片等价为游戏存活，因为内置 microG
 * 同样运行在 `:p{n}` 进程槽位中；必须精确校验游戏会话 PID/槽位，或由服务端按游戏包名确认。
 */
internal fun evaluateVirtualGameRunning(
    liveStubProcesses: List<LiveStubProcess>,
    hostPackageName: String,
    sessionPid: Int?,
    sessionVpid: Int?,
    serverReportsRunning: () -> Boolean
): Boolean {
    if (liveStubProcesses.isEmpty()) {
        return false
    }
    if (sessionPid != null && sessionVpid != null &&
        isSessionStubProcessAlive(hostPackageName, sessionPid, sessionVpid, liveStubProcesses)
    ) {
        return true
    }
    return runCatching(serverReportsRunning).getOrDefault(false)
}

/** 已有任务必须先尝试恢复，避免服务端重启后误判并创建第二个游戏进程。 */
internal fun selectVirtualGameLaunchAction(
    gameRunning: Boolean,
    taskPresent: Boolean
): VirtualGameLaunchAction = when {
    taskPresent -> VirtualGameLaunchAction.RESUME_EXISTING
    else -> VirtualGameLaunchAction.START_FRESH
}

/**
 * 使用 VirtualApp 承载官方 Limbus Company，并将容器能力接入汉化器业务层。
 *
 * @param context 宿主应用上下文。
 * @param fallback 保存导入元数据和本地工作区的基础实现。
 */
class VirtualAppContainerRuntime(
    private val context: Context,
    private val fallback: LocalContainerRuntime
) : ContainerRuntime {
    private val bridge = VirtualAppReflectionBridge(context)

    /**
     * 读取容器、游戏导入记录以及当前 APK 来源的综合状态。
     *
     * @return 供启动页决定是否需要重新同步的容器状态。
     */
    override fun status(): ContainerStatus {
        val local = fallback.status()
        return if (bridge.available) {
            runCatching {
                // 版本号相同并不代表运行时来源一致。应用更新或旧安装可能让 VirtualApp
                // 继续引用私有 base-1.apk，AppSealing 随后会在 PlayDone 后阻断标题页。
                val requiresSourceResync = bridge.requiresInstalledSourceResync(LocalContainerRuntime.GAME_PACKAGE)
                local.copy(
                    available = true,
                    message = local.message + if (requiresSourceResync) {
                        "; VirtualApp APK 来源需要重新同步"
                    } else {
                        "; VirtualApp 引擎已打包"
                    },
                    requiresInstalledGameResync = requiresSourceResync
                )
            }.getOrElse { error ->
                val cause = (error as? java.lang.reflect.InvocationTargetException)?.targetException ?: error
                Log.e(TAG, "Unable to query VirtualApp container status", cause)
                local.copy(
                    available = false,
                    message = local.message + "; 容器服务初始化异常(${cause.javaClass.simpleName}: ${cause.message ?: "请检查后台关联启动权限"})"
                )
            }
        } else {
            local.copy(
                available = false,
                message = local.message + "; VirtualApp 引擎不可用: ${bridge.unavailableReason}"
            )
        }
    }

    /**
     * 记录导入元数据，并把官方游戏及所需的原生库同步到 VirtualApp。
     *
     * @param request 官方 APK/split 路径、版本和来源信息。
     * @return 实际导入的包名、split 数量与版本信息。
     */
    override fun importGame(request: GameImportRequest): GameImportResult {
        val localResult = fallback.importGame(request)
        bridge.requireAvailable()
        val useInstalledSource = request.source == "installed"
        // Keep VirtualApp game data/storage intact: post-login resources are large
        // and must survive weekly host APK/split resyncs.
        if (request.splitApkPaths.size > 1 && !useInstalledSource) {
            throw ContainerRuntimeUnavailableException("VirtualApp 适配层已建立,但 split APK 安装尚未迁移;Limbus 不能只安装 base.apk")
        }
        val baseApk = request.splitApkPaths.first()
        val result = bridge.installBaseApk(baseApk, useInstalledSource)
        if (!result.success) {
            throw ContainerRuntimeUnavailableException("VirtualApp 安装失败: ${result.error ?: "unknown"}")
        }
        bridge.logGamePackageDiagnostics(LocalContainerRuntime.GAME_PACKAGE)
        val googlePackages = bridge.ensureGoogleAppsInstalled()
        Log.i(TAG, "importGame ensured Google packages=$googlePackages")
        val packageName = result.packageName ?: LocalContainerRuntime.GAME_PACKAGE
        val nativeLibs = bridge.installNativeLibraries(packageName, request.splitApkPaths)
        Log.i(TAG, "importGame installed native libs count=$nativeLibs package=$packageName")
        return localResult.copy(packageName = packageName)
    }

    /**
     * 获取指向 VirtualApp 游戏数据目录的汉化资源存储。
     *
     * @return 引擎可用时返回容器存储，否则返回基础实现以便显示诊断信息。
     */
    override fun storage() =
        if (bridge.available) {
            runCatching {
                ContainerWorkspaceStorage(
                    bridge.localizeRoot(LocalContainerRuntime.GAME_PACKAGE).toPath(),
                    bridge.resourceMigrationRoots(LocalContainerRuntime.GAME_PACKAGE)
                )
            }.getOrElse { error ->
                Log.w(TAG, "VirtualApp storage unavailable, fallback to local workspace", error)
                fallback.storage()
            }
        } else {
            fallback.storage()
        }

    /**
     * 准备容器存储和 Google 服务后，通过 VirtualApp 入口启动游戏。
     */
    override fun launchGame() {
        if (isGameRunning()) {
            Log.i(TAG, "launchGame requested while game is already running; resuming existing task")
            if (resumeGameTask()) {
                return
            }
        }
        GameResourceTransfer(
            storage(), context.filesDir.toPath().resolve("resource-transfers"),
            status().importedVersionCode ?: 1L
        ).recoverInterruptedImports()
        Log.i(TAG, "launchGame requested pid=${Process.myPid()}")
        bridge.requireAvailable()
        // Redirects must not survive into the next resource-validation pass.
        TranslationRedirectGate(context).close()
        ensureGameInstalledInVirtualApp()
        val googlePackages = bridge.ensureGoogleAppsInstalled()
        Log.i(TAG, "launchGame ensured Google packages=$googlePackages")
        bridge.logGamePackageDiagnostics(LocalContainerRuntime.GAME_PACKAGE)
        bridge.ensureGameLocalizeRoot(LocalContainerRuntime.GAME_PACKAGE)
        bridge.logGameLocalizeDiagnostics(LocalContainerRuntime.GAME_PACKAGE)
        bridge.launch(LocalContainerRuntime.GAME_PACKAGE)
    }

    override fun stopGameForResourceTransfer() {
        bridge.stopGameForResourceTransfer(LocalContainerRuntime.GAME_PACKAGE)
    }

    override fun maskedGoogleAccounts(): SandboxAccounts? {
        if (!bridge.available) return null
        return try {
            // 直接查询虚拟用户 0，绝不回退到宿主系统 AccountManager。
            val snapshot = VAccountManager.get().service.getSandboxGoogleAccounts() ?: return null
            val guard = try {
                val manager = VActivityManager.get().service
                val processes = context.getSystemService(ActivityManager::class.java)?.runningAppProcesses
                val slots = processes?.filter { it.processName.startsWith("${context.packageName}:p") }
                    ?.map { it.pid }?.toSet()
                accountGuard(
                    manager.getRunningAppProcesses(LocalContainerRuntime.GAME_PACKAGE, 0)?.map { it.pid }?.toSet(),
                    manager.getRunningAppProcesses("com.google.android.gms", 0)?.map { it.pid }?.toSet(),
                    slots,
                    if (snapshot.containsKey("authBusy")) snapshot.getBoolean("authBusy") else null
                )
            } catch (error: Exception) {
                AccountGuard.UNKNOWN
            }
            maskedSnapshot(
                snapshot.getStringArrayList("ids") ?: return null,
                snapshot.getStringArrayList("names") ?: return null,
                guard
            )
        } catch (error: Exception) {
            Log.w(TAG, "Sandbox account list unavailable (${error.javaClass.simpleName})")
            null
        }
    }

    override fun removeSandboxGoogleAccount(id: String, confirmed: SandboxAccounts): AccountRemovalResult {
        return try {
            removeConfirmedAccount(id, confirmed, ::maskedGoogleAccounts) { target, expected ->
                VAccountManager.get().service.removeSandboxGoogleAccount(target, expected)
            }
        } catch (failure: Exception) {
            // A Binder disconnect can occur after commit. Do not retry or log the request.
            AccountRemovalResult.UNCERTAIN
        }
    }

    override fun isGameRunning(): Boolean =
        if (bridge.available) {
            bridge.isGameRunning(LocalContainerRuntime.GAME_PACKAGE)
        } else {
            false
        }

    override fun resumeGameTask(): Boolean =
        if (bridge.available) {
            bridge.resumeExistingGameTask(LocalContainerRuntime.GAME_PACKAGE)
        } else {
            false
        }

    private fun ensureGameInstalledInVirtualApp() {
        if (bridge.isVirtualAppInstalled(LocalContainerRuntime.GAME_PACKAGE)) {
            return
        }
        // This is a package-cache repair only. Do not call uninstall or clear data
        // here; a valid container can hold many GB of downloaded game resources.
        val splitApkPaths = fallback.importedSplitApkPaths()
        if (splitApkPaths.isEmpty()) {
            throw ContainerRuntimeUnavailableException("VirtualApp 未安装游戏,且本地工作区没有可恢复的 APK")
        }
        val baseApk = splitApkPaths.first()
        Log.w(TAG, "VirtualApp game package missing; reinstalling from workspace base=$baseApk splits=${splitApkPaths.size}")
        val result = bridge.installBaseApk(baseApk, useSourceLocationApk = false)
        if (!result.success) {
            throw ContainerRuntimeUnavailableException("VirtualApp 恢复安装游戏失败: ${result.error ?: "unknown"}")
        }
        val nativeLibs = bridge.installNativeLibraries(LocalContainerRuntime.GAME_PACKAGE, splitApkPaths)
        Log.i(TAG, "VirtualApp restored game native libs count=$nativeLibs")
        bridge.logGamePackageDiagnostics(LocalContainerRuntime.GAME_PACKAGE)
    }

    companion object {
        private const val TAG = "LimbusContainer"

        /**
         * 判断当前 APK 是否已包含 VirtualApp 运行时。
         *
         * @return 能加载 VirtualCore 时返回 `true`。
         */
        fun isEnginePackaged(): Boolean =
            runCatching { Class.forName("com.lody.virtual.client.core.VirtualCore") }.isSuccess
    }
}

private class VirtualAppReflectionBridge(
    private val context: Context
) {
    val available: Boolean
    val unavailableReason: String?

    private val virtualCoreClass: Class<*>?

    init {
        val loaded = runCatching { Class.forName("com.lody.virtual.client.core.VirtualCore") }
        virtualCoreClass = loaded.getOrNull()
        available = loaded.isSuccess
        unavailableReason = loaded.exceptionOrNull()?.javaClass?.simpleName
    }

    fun requireAvailable() {
        if (!available || virtualCoreClass == null) {
            throw ContainerRuntimeUnavailableException("VirtualApp 引擎未打包: $unavailableReason")
        }
    }

    fun installBaseApk(apkPath: String, useSourceLocationApk: Boolean): VirtualInstallResult {
        requireAvailable()
        Log.i(TAG, "installBaseApk path=$apkPath useSourceLocationApk=$useSourceLocationApk pid=${Process.myPid()}")
        val core = core()
        val options = installOptions(useSourceLocationApk)
        val result = virtualCoreClass!!
            .getMethod("installPackageSync", String::class.java, options.javaClass)
            .invoke(core, apkPath, options)
        val success = result.javaClass.getField("isSuccess").getBoolean(result)
        val packageName = result.javaClass.getField("packageName").get(result) as? String
        val error = result.javaClass.getField("error").get(result) as? String
        Log.i(TAG, "installBaseApk result success=$success package=$packageName error=$error")
        return VirtualInstallResult(success = success, packageName = packageName, error = error)
    }

    fun launch(packageName: String) {
        requireAvailable()
        val gameRunning = isGameRunning(packageName)
        val hasExistingTask = findExistingGameTask(packageName) != null
        val action = selectVirtualGameLaunchAction(gameRunning, hasExistingTask)
        if (action == VirtualGameLaunchAction.RESUME_EXISTING) {
            if (resumeExistingGameTask(packageName)) {
                return
            }
            discardStaleGameTasks(packageName)
        }
        val core = core()
        Log.i(TAG, "VirtualApp launch begin package=$packageName pid=${Process.myPid()}")
        val intent = virtualCoreClass!!
            .getMethod("getLaunchIntent", String::class.java, Int::class.javaPrimitiveType)
            .invoke(core, packageName, 0) as? android.content.Intent
            ?: throw ContainerRuntimeUnavailableException("VirtualApp 未找到启动入口: $packageName")
        val forceOpenGlEs = GraphicsCompatPolicy.isForceOpenGlEsEnabled(context)
        GraphicsCompatPolicy.applyLaunchGraphicsCompat(intent, forceOpenGlEs)
        Log.i(TAG, "VirtualApp launch intent=${intent.describeForLog()} forceOpenGlEs=$forceOpenGlEs")
        requireGameLaunchIntent(intent, packageName)
        startVirtualActivity(intent, packageName)
        val verified = waitForGameProcess(packageName, timeoutMillis = 2000L)
        Log.i(
            TAG,
            "VirtualApp launch verification package=$packageName running=$verified " +
                "action=$action"
        )
        if (!verified) {
            throw ContainerRuntimeUnavailableException(
                "VirtualApp 已接受启动请求，但游戏进程未能建立: $packageName"
            )
        }
    }

    /**
     * 将已存在的游戏 ShadowActivity 任务恢复到前台。
     *
     * @param packageName 容器内的目标游戏包名。
     * @return 找到并成功恢复任务时返回 `true`。
     */
    private fun getRunningStubProcesses(): List<LiveStubProcess> {
        val activityManager = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
            ?: return emptyList()
        val hostPkg = context.packageName
        return runCatching {
            activityManager.runningAppProcesses?.mapNotNull { info ->
                val name = info.processName ?: return@mapNotNull null
                if (name.startsWith("$hostPkg:p") || name.startsWith("io.limbuspe.box:p")) {
                    LiveStubProcess(pid = info.pid, processName = name)
                } else {
                    null
                }
            } ?: emptyList()
        }.getOrDefault(emptyList())
    }

    fun isGameRunning(packageName: String): Boolean {
        val liveStubProcesses = getRunningStubProcesses()
        if (liveStubProcesses.isEmpty()) {
            return false
        }
        val session = LimbusGameSessionTracker.get().readSession(context)
        val validSession = session?.takeIf { it.isValid }
        if (validSession != null &&
            !isSessionStubProcessAlive(context.packageName, validSession.pid, validSession.vpid, liveStubProcesses)
        ) {
            LimbusGameSessionTracker.get().clearSessionIfMatchingPid(context, validSession.pid)
        }
        return evaluateVirtualGameRunning(
            liveStubProcesses = liveStubProcesses,
            hostPackageName = context.packageName,
            sessionPid = validSession?.pid,
            sessionVpid = validSession?.vpid,
            serverReportsRunning = {
                runCatching {
                    val managerClass = Class.forName("com.lody.virtual.client.ipc.VActivityManager")
                    val manager = managerClass.getMethod("get").invoke(null)
                    managerClass.getMethod(
                        "isAppRunning",
                        String::class.java,
                        Int::class.javaPrimitiveType,
                        Boolean::class.javaPrimitiveType
                    ).invoke(manager, packageName, 0, false) == true
                }.onFailure { error ->
                    Log.w(TAG, "Unable to query running VirtualApp game package=$packageName", error)
                }.getOrDefault(false)
            }
        )
    }

    fun resumeExistingGameTask(packageName: String): Boolean {
        if (!isGameRunning(packageName)) {
            Log.w(TAG, "resumeExistingGameTask: game process not alive for $packageName")
            return false
        }
        val existingTask = findExistingGameTask(packageName)
        if (existingTask != null) {
            val moved = runCatching {
                existingTask.moveToFront()
                true
            }.onFailure { error ->
                Log.w(TAG, "Unable to moveToFront for existing VirtualApp game task package=$packageName", error)
            }.getOrDefault(false)
            Log.i(TAG, "resumeExistingGameTask moveToFront result=$moved package=$packageName")
            if (moved) return true
        }

        // 兜底唤醒已存活进程：构建带 REORDER_TO_FRONT 的 Intent
        return runCatching {
            val core = core()
            val intent = virtualCoreClass!!
                .getMethod("getLaunchIntent", String::class.java, Int::class.javaPrimitiveType)
                .invoke(core, packageName, 0) as? android.content.Intent
            if (intent != null) {
                intent.addFlags(
                    android.content.Intent.FLAG_ACTIVITY_NEW_TASK or
                        android.content.Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or
                        android.content.Intent.FLAG_ACTIVITY_SINGLE_TOP
                )
                startVirtualActivity(intent, packageName)
                Log.i(TAG, "resumeExistingGameTask fallback intent reorder to front package=$packageName")
                true
            } else false
        }.getOrDefault(false)
    }

    private fun findExistingGameTask(packageName: String): ActivityManager.AppTask? {
        val activityManager = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
            ?: return null
        val session = LimbusGameSessionTracker.get().readSession(context)
        val sessionTaskId = if (session != null && session.isValid) session.taskId else -1
        return runCatching {
            activityManager.appTasks.firstOrNull { appTask ->
                val taskInfo = appTask.taskInfo
                isVirtualGameTask(
                    packageName = packageName,
                    baseIntentType = taskInfo.baseIntent?.type,
                    baseActivityClassName = taskInfo.baseActivity?.className,
                    topActivityClassName = taskInfo.topActivity?.className,
                    taskId = taskInfo.id,
                    sessionTaskId = sessionTaskId
                )
            }
        }.onFailure { error ->
            Log.w(TAG, "Unable to query existing VirtualApp game task package=$packageName", error)
        }.getOrNull()
    }

    /**
     * 清除没有对应存活游戏进程的历史任务，避免 moveToFront 打开缺少目标记录的
     * ShadowActivity。
     */
    private fun discardStaleGameTasks(packageName: String): Int {
        val activityManager = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
            ?: return 0
        if (isGameRunning(packageName)) {
            Log.i(TAG, "Preserve game tasks because game process is still alive package=$packageName")
            return 0
        }
        return runCatching {
            val staleTasks = activityManager.appTasks.filter { appTask ->
                val taskInfo = appTask.taskInfo
                isVirtualGameTask(
                    packageName = packageName,
                    baseIntentType = taskInfo.baseIntent?.type,
                    baseActivityClassName = taskInfo.baseActivity?.className,
                    topActivityClassName = taskInfo.topActivity?.className
                )
            }
            staleTasks.forEach { appTask ->
                runCatching { appTask.finishAndRemoveTask() }
                    .onFailure { error ->
                        Log.w(
                            TAG,
                            "Unable to remove stale VirtualApp game task package=$packageName",
                            error
                        )
                    }
            }
            if (staleTasks.isNotEmpty()) {
                Thread.sleep(120L)
            }
            Log.i(
                TAG,
                "Discarded stale VirtualApp game tasks package=$packageName count=${staleTasks.size}"
            )
            staleTasks.size
        }.onFailure { error ->
            Log.w(TAG, "Unable to query stale VirtualApp game tasks package=$packageName", error)
        }.getOrDefault(0)
    }

    private fun waitForGameProcess(packageName: String, timeoutMillis: Long): Boolean {
        val deadline = SystemClock.elapsedRealtime() + timeoutMillis
        do {
            if (isGameRunning(packageName)) return true
            Thread.sleep(50L)
        } while (SystemClock.elapsedRealtime() < deadline)
        return false
    }

    fun ensureGoogleAppsInstalled(): List<String> {
        requireAvailable()
        val microgConfig = MicrogContainerConfig(context)
        val microgApks = microgConfig.microgApks()
        if (microgApks.isEmpty()) {
            throw ContainerRuntimeUnavailableException(
                "内置 microG 组件不可用，请重新安装完整的汉化器 APK"
            )
        }
        val expectedPackages = microgApks.map { apk ->
            context.packageManager.getPackageArchiveInfo(apk.absolutePath, 0)?.packageName
                ?: throw ContainerRuntimeUnavailableException("无法识别 microG APK: ${apk.absolutePath}")
        }
        if (microgConfig.migrationCompleted() && expectedPackages.all(::isVirtualAppInstalled)) {
            Log.i(TAG, "ensureGoogleAppsInstalled microG already installed=$expectedPackages")
            return expectedPackages
        }
        val staleGooglePackages = listOf(
            "com.google.android.gms",
            "com.google.android.gsf",
            "com.android.vending",
            "com.google.android.play.games"
        )
        if (!microgConfig.migrationCompleted()) {
            staleGooglePackages.filter { isVirtualAppInstalled(it) }.forEach { packageName ->
                if (uninstallVirtualPackage(packageName)) {
                    Log.i(TAG, "ensureGoogleAppsInstalled removed previous Google implementation=$packageName")
                }
            }
        }
        val installed = microgApks.zip(expectedPackages).map { (apk, expectedPackage) ->
            val result = installBaseApk(apk.absolutePath, useSourceLocationApk = false)
            if (!result.success || result.packageName != expectedPackage) {
                throw ContainerRuntimeUnavailableException(
                    "microG APK 安装失败: expected=$expectedPackage actual=${result.packageName} error=${result.error}"
                )
            }
            val nativeLibs = installNativeLibraries(expectedPackage, listOf(apk.absolutePath))
            Log.i(TAG, "Installed container microG package=$expectedPackage nativeLibs=$nativeLibs")
            expectedPackage
        }
        if ("com.google.android.gms" !in installed) {
            throw ContainerRuntimeUnavailableException(
                "配置的 APK 不包含 com.google.android.gms microG Services: $installed"
            )
        }
        microgConfig.markMigrationCompleted()
        Log.i(TAG, "ensureGoogleAppsInstalled microG installed=$installed")
        return installed
    }

    private fun uninstallVirtualPackage(packageName: String): Boolean {
        requireAvailable()
        return runCatching {
            virtualCoreClass!!
                .getMethod("uninstallPackage", String::class.java)
                .invoke(core(), packageName) as Boolean
        }.onFailure {
            Log.w(TAG, "uninstallVirtualPackage failed package=$packageName", it)
        }.getOrDefault(false)
    }

    fun localizeRoot(packageName: String): File {
        requireAvailable()
        val environment = Class.forName("com.lody.virtual.os.VEnvironment")
        val appData = environment
            .getMethod("getExternalStorageAppDataDir", Int::class.javaPrimitiveType, String::class.java)
            .invoke(null, 0, packageName) as File
        return appData.resolve("files/Assets/Resources_moved/Localize")
    }

    fun resourceMigrationRoots(packageName: String): Map<String, java.nio.file.Path> {
        val assets = localizeRoot(packageName).parentFile!!.parentFile!!
        val files = assets.parentFile!!
        val external = files.parentFile!!
        val environment = Class.forName("com.lody.virtual.os.VEnvironment")
        val internal = environment.getMethod(
            "getDataUserPackageDirectory", Int::class.javaPrimitiveType, String::class.java
        ).invoke(null, 0, packageName) as File
        return mapOf(
            "assets" to assets.toPath(),
            "external-unity-cache" to external.resolve("cache/UnityCache/Shared").toPath(),
            "external-files-unity-cache" to files.resolve("UnityCache/Shared").toPath(),
            "internal-unity-cache" to internal.resolve("cache/UnityCache/Shared").toPath(),
            "internal-files-unity-cache" to internal.resolve("files/UnityCache/Shared").toPath(),
            "external-addressables" to files.resolve("com.unity.addressables").toPath(),
            "external-fmod" to files.resolve("fmod").toPath()
        )
    }

    fun stopGameForResourceTransfer(packageName: String) {
        requireAvailable()
        val manager = Class.forName("com.lody.virtual.client.ipc.VActivityManager")
        val instance = manager.getMethod("get").invoke(null)
        manager.getMethod("killAppByPkg", String::class.java, Int::class.javaPrimitiveType)
            .invoke(instance, packageName, 0)
        LimbusGameSessionTracker.get().clearSession(context)
        val running = manager.getMethod("isAppRunning", String::class.java,
            Int::class.javaPrimitiveType, Boolean::class.javaPrimitiveType)
        repeat(40) {
            if (running.invoke(instance, packageName, 0, false) != true) return
            Thread.sleep(200)
        }
        error("游戏尚未完全退出，请退出游戏后重试资源迁移")
    }

    fun ensureGameLocalizeRoot(packageName: String) {
        val root = localizeRoot(packageName)
        if (root.isDirectory) {
            return
        }
        val created = root.mkdirs()
        Log.i(TAG, "ensureGameLocalizeRoot root=${root.absolutePath} created=$created exists=${root.isDirectory}")
    }

    fun logGamePackageDiagnostics(packageName: String) {
        requireAvailable()
        val installed = runCatching { isVirtualAppInstalled(packageName) }.getOrElse {
            Log.w(TAG, "diagnostics isVirtualAppInstalled failed package=$packageName", it)
            false
        }
        val component = android.content.ComponentName(packageName, "com.unity3d.player.UnityPlayerActivity")
        val activityInfo = runCatching {
            val pmClass = Class.forName("com.lody.virtual.client.ipc.VPackageManager")
            val pm = pmClass.getMethod("get").invoke(null)
            pmClass
                .getMethod(
                    "getActivityInfo",
                    android.content.ComponentName::class.java,
                    Int::class.javaPrimitiveType,
                    Int::class.javaPrimitiveType
                )
                .invoke(pm, component, 0, 0)
        }.onFailure {
            Log.w(TAG, "diagnostics getActivityInfo failed component=$component", it)
        }.getOrNull()
        val launcherCount = runCatching {
            val pmClass = Class.forName("com.lody.virtual.client.ipc.VPackageManager")
            val pm = pmClass.getMethod("get").invoke(null)
            val intent = Intent(Intent.ACTION_MAIN)
                .addCategory(Intent.CATEGORY_LAUNCHER)
                .setPackage(packageName)
            @Suppress("UNCHECKED_CAST")
            val result = pmClass
                .getMethod(
                    "queryIntentActivities",
                    Intent::class.java,
                    String::class.java,
                    Int::class.javaPrimitiveType,
                    Int::class.javaPrimitiveType
                )
                .invoke(pm, intent, intent.resolveType(context), 0, 0) as? List<Any>
            result?.size ?: -1
        }.onFailure {
            Log.w(TAG, "diagnostics query launcher failed package=$packageName", it)
        }.getOrDefault(-1)
        Log.i(TAG, "diagnostics package=$packageName installed=$installed activityInfo=${activityInfo != null} launcherCount=$launcherCount")
    }

    fun logGameLocalizeDiagnostics(packageName: String) {
        val root = localizeRoot(packageName)
        val remoteList = root.resolve("RemoteLocalizeFileList.json")
        val localizeZip = root.resolve("localize_en.zip")
        val enDir = root.resolve("en")
        val tempDir = root.resolve("Temp/LocalizeTemp_en/LocalizeTemp_en")
        Log.i(
            TAG,
            "localize diagnostics root=${root.absolutePath} rootExists=${root.exists()} " +
                "remoteList=${remoteList.exists()}:${remoteList.length()} " +
                "localizeZip=${localizeZip.exists()}:${localizeZip.length()} " +
                "enDir=${enDir.exists()}:${enDir.listFiles()?.size ?: -1} " +
                "tempDir=${tempDir.exists()}:${tempDir.listFiles()?.size ?: -1}"
        )
    }

    fun installNativeLibraries(packageName: String, apkPaths: List<String>): Int {
        requireAvailable()
        val environment = Class.forName("com.lody.virtual.os.VEnvironment")
        val libDir = environment
            .getMethod("getAppLibDirectory", String::class.java)
            .invoke(null, packageName) as File
        if (!libDir.exists() && !libDir.mkdirs()) {
            throw ContainerRuntimeUnavailableException("无法创建容器 native lib 目录: ${libDir.absolutePath}")
        }
        libDir.listFiles()
            ?.filter { it.isFile && it.name.endsWith(".so") }
            ?.forEach { file ->
                if (!file.delete()) {
                    Log.w(TAG, "installNativeLibraries failed to delete stale lib=${file.absolutePath}")
                }
            }

        var count = 0
        apkPaths.forEach { rawPath ->
            val apk = File(rawPath)
            if (!apk.isFile) {
                Log.w(TAG, "installNativeLibraries skip missing apk=$rawPath")
                return@forEach
            }
            ZipFile(apk).use { zip ->
                val nativeEntries = zip.entries().asSequence()
                    .filter { !it.isDirectory }
                    .filter { it.name.startsWith("lib/") && it.name.endsWith(".so") }
                    .toList()
                val selectedAbi = Build.SUPPORTED_ABIS.firstOrNull { abi ->
                    nativeEntries.any { it.name.startsWith("lib/$abi/") }
                }
                if (nativeEntries.isNotEmpty() && selectedAbi == null) {
                    throw ContainerRuntimeUnavailableException(
                        "APK 不包含设备支持的 native ABI: apk=${apk.name} supported=${Build.SUPPORTED_ABIS.toList()}"
                    )
                }
                nativeEntries.asSequence()
                    .filter { selectedAbi == null || it.name.startsWith("lib/$selectedAbi/") }
                    .forEach { entry ->
                        val target = libDir.resolve(entry.name.substringAfterLast('/'))
                        zip.getInputStream(entry).use { input ->
                            target.outputStream().use { output -> input.copyTo(output) }
                        }
                        target.setReadable(true, false)
                        target.setExecutable(true, false)
                        count += 1
                        Log.i(TAG, "installNativeLibraries copied ${entry.name} -> ${target.absolutePath}")
                    }
            }
        }
        return count
    }

    private fun core(): Any =
        requireNotNull(virtualCoreClass!!.getMethod("get").invoke(null)) { "VirtualCore.get() returned null" }

    fun isVirtualAppInstalled(packageName: String): Boolean {
        val core = core()
        return virtualCoreClass!!
            .getMethod("isAppInstalled", String::class.java)
            .invoke(core, packageName) as Boolean
    }

    /**
     * 判断 VirtualApp 的游戏记录是否仍引用旧的私有 APK，而不是当前系统安装源。
     *
     * 同版本更新不会触发旧的版本号比较，但 AppSealing 会同时核对 APK 路径与包信息，
     * 因此必须把来源路径作为独立的新鲜度条件。读取失败时保守地保持现状，避免仅因
     * 一次反射异常就重复复制体积较大的 split APK。
     */
    fun requiresInstalledSourceResync(packageName: String): Boolean {
        if (!isVirtualAppInstalled(packageName)) {
            return true
        }
        val hasExtractedNativeLibs = runCatching {
            val environment = Class.forName("com.lody.virtual.os.VEnvironment")
            val libDir = environment
                .getMethod("getAppLibDirectory", String::class.java)
                .invoke(null, packageName) as File
            libDir.resolve("libil2cpp.so").isFile || libDir.resolve("libmain.so").isFile
        }.getOrDefault(true)
        if (!hasExtractedNativeLibs) {
            Log.w(TAG, "Container native libs missing for package=$packageName; forcing resync")
            return true
        }
        val installedSourceDir = runCatching {
            context.packageManager.getApplicationInfo(packageName, 0).sourceDir
        }.onFailure { error ->
            Log.w(TAG, "Unable to read installed game source package=$packageName", error)
        }.getOrNull() ?: return false
        val virtualSourceDir = runCatching {
            val pmClass = Class.forName("com.lody.virtual.client.ipc.VPackageManager")
            val pm = pmClass.getMethod("get").invoke(null)
            val appInfo = pmClass
                .getMethod(
                    "getApplicationInfo",
                    String::class.java,
                    Int::class.javaPrimitiveType,
                    Int::class.javaPrimitiveType
                )
                .invoke(pm, packageName, 0, 0) as? android.content.pm.ApplicationInfo
            appInfo?.sourceDir
        }.onFailure { error ->
            Log.w(TAG, "Unable to read VirtualApp game source package=$packageName", error)
        }.getOrNull() ?: return false
        val needsResync = installedSourceNeedsResync(installedSourceDir, virtualSourceDir)
        Log.i(
            TAG,
            "game source freshness package=$packageName installed=$installedSourceDir " +
                "virtual=$virtualSourceDir requiresResync=$needsResync"
        )
        return needsResync
    }

    private fun installedPackageApkPaths(packageName: String): List<String> =
        runCatching {
            val info = context.packageManager.getApplicationInfo(packageName, 0)
            buildList {
                add(info.sourceDir)
                info.splitSourceDirs?.let(::addAll)
            }.filter { it.isNotBlank() }
        }.onFailure { error ->
            Log.w(TAG, "installedPackageApkPaths unavailable package=$packageName", error)
        }.getOrDefault(emptyList())

    private fun startVirtualActivity(intent: Intent, packageName: String) {
        Log.i(TAG, "VActivityManager.startActivity call package=$packageName intent=${intent.describeForLog()}")
        val managerClass = Class.forName("com.lody.virtual.client.ipc.VActivityManager")
        val manager = managerClass.getMethod("get").invoke(null)
        val result = managerClass
            .getMethod("startActivity", Intent::class.java, Int::class.javaPrimitiveType)
            .invoke(manager, intent, 0) as Int
        Log.i(TAG, "VActivityManager.startActivity result=$result package=$packageName intent=${intent.describeForLog()}")
        // Android 的正数非致命拒绝码从 100 开始；仅判断负数会误报被中止的启动。
        if (!isActivityStartAccepted(result)) {
            throw ContainerRuntimeUnavailableException("VirtualApp 启动失败: result=$result, package=$packageName, intent=$intent")
        }
    }

    private fun requireGameLaunchIntent(intent: Intent, packageName: String) {
        val componentPackage = intent.component?.packageName
        val intentPackage = intent.`package`
        val resolvedPackage = componentPackage ?: intentPackage
        Log.i(TAG, "requireGameLaunchIntent expected=$packageName componentPackage=$componentPackage intentPackage=$intentPackage intent=${intent.describeForLog()}")
        if (resolvedPackage != packageName) {
            throw ContainerRuntimeUnavailableException(
                "拒绝启动非游戏入口: expected=$packageName, actual=${resolvedPackage ?: "null"}, intent=$intent"
            )
        }
    }

    private fun installOptions(useSourceLocationApk: Boolean): Any {
        val optionsClass = Class.forName("com.lody.virtual.remote.InstallOptions")
        val strategyClass = Class.forName("com.lody.virtual.remote.InstallOptions\$UpdateStrategy")
        val strategies = requireNotNull(strategyClass.enumConstants) { "Missing InstallOptions.UpdateStrategy enum constants" }
        val forceUpdate = strategies.first { (it as Enum<*>).name == "FORCE_UPDATE" }
        return requireNotNull(optionsClass
            .getMethod(
                "makeOptions",
                Boolean::class.javaPrimitiveType,
                Boolean::class.javaPrimitiveType,
                strategyClass
            )
            .invoke(null, useSourceLocationApk, false, forceUpdate)) { "InstallOptions.makeOptions() returned null" }
    }
}

private data class VirtualInstallResult(
    val success: Boolean,
    val packageName: String?,
    val error: String?
)

private const val TAG = "LimbusContainer"

/**
 * 比较系统安装源与 VirtualApp 记录的 base APK 路径。
 *
 * @param installedSourceDir Google Play 当前安装的 base APK 路径。
 * @param virtualSourceDir VirtualApp 包记录中的 base APK 路径。
 * @return 两者均可判断且路径不一致时返回 `true`。
 */
internal fun installedSourceNeedsResync(installedSourceDir: String?, virtualSourceDir: String?): Boolean =
    !installedSourceDir.isNullOrBlank() &&
        !virtualSourceDir.isNullOrBlank() &&
        File(installedSourceDir).absolutePath != File(virtualSourceDir).absolutePath

/**
 * 判断宿主任务是否是指定虚拟包的 VirtualApp 游戏任务。
 *
 * VirtualApp 把真实目标组件写入 ShadowActivity 基础 Intent 的 MIME type。同时校验
 * ShadowActivity 类名可避免把同宿主的启动器任务误认为游戏。
 *
 * @param packageName 目标虚拟包名。
 * @param baseIntentType 任务基础 Intent 的 MIME type。
 * @param baseActivityClassName 任务根 Activity 类名。
 * @param topActivityClassName 任务顶部 Activity 类名。
 * @return MIME type 指向目标包且任务由 ShadowActivity 承载时返回 `true`。
 */
internal fun isVirtualGameTask(
    packageName: String,
    baseIntentType: String?,
    baseActivityClassName: String?,
    topActivityClassName: String?,
    taskId: Int = -1,
    sessionTaskId: Int = -1
): Boolean {
    if (sessionTaskId > 0 && taskId == sessionTaskId) {
        return true
    }
    val targetsPackage = baseIntentType?.startsWith("$packageName/") == true ||
        baseActivityClassName?.contains(packageName) == true ||
        topActivityClassName?.contains(packageName) == true
    val usesShadowActivity = sequenceOf(baseActivityClassName, topActivityClassName)
        .filterNotNull()
        .any { className ->
            className.startsWith("com.lody.virtual.client.stub.ShadowActivity") ||
                className.contains("UnityPlayerActivity")
        }
    return (targetsPackage && usesShadowActivity) || (sessionTaskId > 0 && taskId == sessionTaskId)
}

private fun Intent.describeForLog(): String =
    "action=$action component=$component package=$`package` flags=0x${flags.toString(16)} data=$data type=$type categories=$categories extras=${extras?.keySet()}"
