package com.example.limbuszhcn.container

import android.content.Context
import android.content.Intent
import java.nio.charset.StandardCharsets
import java.nio.file.AtomicMoveNotSupportedException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption

/**
 * 管理“图形兼容模式（强制 OpenGL ES 绕过 Vulkan）”开关与启动参数策略。
 *
 * 针对部分骁龙/Adreno 机型在 Unity Vulkan 渲染后端触发 `vulkan.adreno.so` 驱动闪退的场景，
 * 启用后同时执行两重回退：
 * 1. 向游戏启动 Intent 注入 Unity 官方命令行参数 `unity = "-force-gles"`；
 * 2. 在宿主 `no_backup` 目录写入标记文件，供原生层在 `libunity.so` 请求加载 `libvulkan.so` 时精准回退到 OpenGL ES 3。
 */
internal object GraphicsCompatPolicy {
    /** UnityPlayerActivity 读取附加启动命令行参数的 Intent Extra 键名。 */
    const val UNITY_COMMAND_LINE_EXTRA = "unity"

    /** 指示 Unity Android 引擎跳过 Vulkan、直接使用 OpenGL ES 3 的官方参数。 */
    const val FORCE_GLES_ARG = "-force-gles"

    /** 供原生层快速检测的 `no_backup` 目录标记文件名。 */
    const val FLAG_FILE_NAME = "limbus_force_gles"

    fun flagFile(noBackupDir: Path): Path = noBackupDir.resolve(FLAG_FILE_NAME)

    fun isForceOpenGlEsEnabled(context: Context): Boolean =
        isForceOpenGlEsEnabled(context.applicationContext.noBackupFilesDir.toPath())

    fun isForceOpenGlEsEnabled(noBackupDir: Path): Boolean =
        Files.isRegularFile(flagFile(noBackupDir))

    /**
     * 原子写入或删除强制 OpenGL ES 标记文件。
     *
     * @return 写入或删除后当前是否处于开启状态。
     */
    fun setForceOpenGlEsEnabled(context: Context, enabled: Boolean): Boolean =
        setForceOpenGlEsEnabled(context.applicationContext.noBackupFilesDir.toPath(), enabled)

    fun setForceOpenGlEsEnabled(noBackupDir: Path, enabled: Boolean): Boolean {
        val target = flagFile(noBackupDir)
        if (!enabled) {
            Files.deleteIfExists(target)
            return false
        }
        Files.createDirectories(noBackupDir)
        val tmp = noBackupDir.resolve(".$FLAG_FILE_NAME.tmp-${System.nanoTime()}")
        Files.write(tmp, "1\n".toByteArray(StandardCharsets.US_ASCII))
        try {
            Files.move(tmp, target, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        } catch (_: AtomicMoveNotSupportedException) {
            Files.move(tmp, target, StandardCopyOption.REPLACE_EXISTING)
        }
        return true
    }

    /**
     * 合并 Unity 启动命令行参数；仅在启用强制 OpenGL ES 且尚未包含 `-force-gles` 时追加。
     */
    fun mergeUnityCommandLine(existing: String?, forceOpenGlEs: Boolean): String? {
        val trimmed = existing?.trim().orEmpty()
        if (!forceOpenGlEs) {
            return trimmed.ifEmpty { null }
        }
        if (trimmed.isEmpty()) {
            return FORCE_GLES_ARG
        }
        val tokens = trimmed.split(Regex("\\s+"))
        if (FORCE_GLES_ARG in tokens) {
            return trimmed
        }
        return "$trimmed $FORCE_GLES_ARG"
    }

    /**
     * 将当前图形兼容模式策略应用到虚拟容器启动游戏的 Intent 上。
     */
    fun applyLaunchGraphicsCompat(intent: Intent, forceOpenGlEs: Boolean) {
        val merged = mergeUnityCommandLine(
            existing = intent.getStringExtra(UNITY_COMMAND_LINE_EXTRA),
            forceOpenGlEs = forceOpenGlEs
        )
        if (merged != null) {
            intent.putExtra(UNITY_COMMAND_LINE_EXTRA, merged)
        }
    }
}
