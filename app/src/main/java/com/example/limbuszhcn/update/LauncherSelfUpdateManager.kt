package com.example.limbuszhcn.update

import android.content.Context
import android.content.Intent
import android.content.SharedPreferences
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.core.content.FileProvider
import com.example.limbuszhcn.PersistentDiagnosticLog
import com.example.limbuszhcn.ProgressPhase
import com.example.limbuszhcn.TaskProgress
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicBoolean

internal sealed class LauncherUpdateState {
    data object Idle : LauncherUpdateState()
    data object Checking : LauncherUpdateState()
    data class UpToDate(val checkedAtSummary: String) : LauncherUpdateState()
    data class Available(val release: LauncherUpdateRelease) : LauncherUpdateState()
    data class Downloading(
        val release: LauncherUpdateRelease,
        val progress: TaskProgress
    ) : LauncherUpdateState()

    data class ReadyToInstall(
        val release: LauncherUpdateRelease,
        val apkFile: File
    ) : LauncherUpdateState()

    data class Error(
        val message: String,
        val release: LauncherUpdateRelease? = null
    ) : LauncherUpdateState()
}

/**
 * 负责直连 GitHub Releases 检查更新、应用内流式下载、四重安全校验并调起系统覆盖安装。
 */
internal class LauncherSelfUpdateManager(
    private val context: Context,
    private val preferences: SharedPreferences
) {
    private val updateCacheDir: File
        get() = File(context.cacheDir, CACHE_DIR_NAME).apply { mkdirs() }

    fun acknowledgedUpdateKey(): String? = preferences.getString(KEY_ACKNOWLEDGED_UPDATE, null)

    fun acknowledgeUpdate(updateKey: String) {
        preferences.edit().putString(KEY_ACKNOWLEDGED_UPDATE, updateKey).apply()
    }

    fun shouldRunAutoCheck(nowMs: Long = System.currentTimeMillis()): Boolean {
        val lastMs = preferences.getLong(KEY_LAST_AUTO_CHECK_MS, 0L)
        return LauncherSelfUpdatePolicy.shouldRunAutoCheck(nowMs, lastMs)
    }

    fun markAutoCheckCompleted(nowMs: Long = System.currentTimeMillis()) {
        preferences.edit().putLong(KEY_LAST_AUTO_CHECK_MS, nowMs).apply()
    }

    /** 清理已安装或过期的临时缓存安装包，避免占用存储。 */
    @Synchronized
    fun cleanupStaleUpdates(currentVersionCode: Long) {
        val dir = File(context.cacheDir, CACHE_DIR_NAME)
        if (!dir.isDirectory) return
        dir.listFiles()?.forEach { file ->
            if (file.name.endsWith(".part") || file.name == STAGE) {
                file.delete()
                return@forEach
            }
            if (file.name.endsWith(".apk", ignoreCase = true)) {
                val archive = readArchiveInfo(file)
                val archiveCode = archive?.let(::extractVersionCode) ?: -1L
                if (archive == null || archive.packageName != context.packageName || archiveCode <= currentVersionCode) {
                    file.delete()
                }
            }
        }
    }

    /**
     * 检查官方仓库正式版更新；API 遭遇限流时自动回退解析 Releases 官方页面。
     */
    fun fetchLatestRelease(): LauncherUpdateRelease {
        val release = fetchOfficialRelease()
        val current = com.example.limbuszhcn.BuildConfig.VERSION_CODE.toLong()
        if (!release.hasManifest || release.sha256 == null ||
            (release.versionCodeHint ?: Long.MAX_VALUE) <= current) return release
        return try {
            val url = release.assetUrl.substringBeforeLast('/') + "/" + LauncherDelta.MANIFEST
            val bytes = java.io.ByteArrayOutputStream()
            withAsset(url) { input, _ ->
                copyLimited(input, bytes, LauncherDelta.MAX_MANIFEST.toLong(), {}, {})
            }
            val delta = LauncherDelta.select(release, current, bytes.toString("UTF-8")) ?: return release
            release.copy(delta = delta, versionCodeHint = delta.to, sizeBytes = delta.targetSize)
        } catch (error: Exception) {
            PersistentDiagnosticLog.warn(TAG, "Delta manifest unavailable, using full APK", error)
            release
        }
    }

    private fun fetchOfficialRelease(): LauncherUpdateRelease {
        val apiResponse = runCatching {
            fetchText(
                url = LauncherSelfUpdatePolicy.RELEASE_API_URL,
                accept = "application/vnd.github+json",
                allowRedirect = { _, _ -> false }
            )
        }
        apiResponse.getOrNull()?.let { res ->
            if (res.code == HttpURLConnection.HTTP_OK) {
                return LauncherSelfUpdatePolicy.parseApiRelease(res.body)
            }
            if (res.code != 403 && res.code != 429) {
                throw IOException("GitHub API 返回状态码 ${res.code}，请稍后重试")
            }
            PersistentDiagnosticLog.warn(
                TAG,
                "GitHub API rate limited (${res.code}), falling back to official release page"
            )
        } ?: run {
            val err = apiResponse.exceptionOrNull()
            PersistentDiagnosticLog.warn(TAG, "GitHub API request failed, trying release page fallback", err)
        }

        val pageRes = fetchText(
            url = LauncherSelfUpdatePolicy.RELEASE_LATEST_PAGE_URL,
            accept = "text/html",
            allowRedirect = LauncherSelfUpdatePolicy::allowsReleasePageRedirect
        )
        if (pageRes.code != HttpURLConnection.HTTP_OK) {
            throw IOException("无法访问 GitHub Releases 页面（HTTP ${pageRes.code}），请检查网络连接")
        }
        val tag = LauncherSelfUpdatePolicy.extractTagFromReleaseUrl(pageRes.finalUrl)
        val assetsRes = fetchText(
            url = LauncherSelfUpdatePolicy.expandedAssetsUrl(tag),
            accept = "text/html",
            allowRedirect = { _, _ -> false }
        )
        if (assetsRes.code != HttpURLConnection.HTTP_OK) {
            throw IOException("无法获取安装包列表（HTTP ${assetsRes.code}）")
        }
        return LauncherSelfUpdatePolicy.parseReleasePageFallback(
            resolvedTag = tag,
            releasePageHtml = pageRes.body,
            expandedAssetsHtml = assetsRes.body
        )
    }

    /**
     * 应用内流式下载安装包并执行四重校验（大小、SHA-256、包名与版本号、同签名证书一致）。
     */
    @Synchronized
    fun downloadAndVerify(
        release: LauncherUpdateRelease,
        currentVersionCode: Long,
        cancelled: AtomicBoolean,
        onProgress: (TaskProgress) -> Unit
    ): File {
        val dir = updateCacheDir
        val finalFile = File(dir, release.assetName)
        val part = File(dir, STAGE)
        val patch = File(dir, "incoming.delta.part")
        fun check() {
            if (cancelled.get()) throw CancelledDownloadException()
        }
        var lastPhase: ProgressPhase? = null
        var lastUpdate = 0L
        fun report(phase: ProgressPhase, done: Long = 0, total: Long = -1) {
            val now = android.os.SystemClock.elapsedRealtime()
            if (phase != lastPhase || done == total || now - lastUpdate >= 120) {
                onProgress(TaskProgress(phase.title, done, total, "B", phase = phase))
                lastPhase = phase
                lastUpdate = now
            }
        }
        fun verify(file: File) {
            report(if (file == finalFile) ProgressPhase.ApkCache else ProgressPhase.ApkVerify)
            verifyDownloadedApk(file, release, currentVersionCode, ::check)
            check()
        }
        if (finalFile.isFile) {
            try {
                verify(finalFile)
                return finalFile
            } catch (error: Exception) {
                check()
                finalFile.delete()
            }
        }
        fun space(required: Long) {
            if (dir.usableSpace < required + 8L * 1024 * 1024) throw IOException("可用空间不足，请清理后重试")
        }
        part.delete()
        patch.delete()
        try {
            withFullFallback(release.delta, ::check, incremental = { delta ->
                require(delta.from == currentVersionCode && delta.to == release.versionCodeHint)
                require(delta.targetSha == release.sha256 && delta.targetSize == release.sizeBytes)
                val base = File(context.applicationInfo.sourceDir)
                report(ProgressPhase.ApkBase)
                delta.checkBase(base, ::check)
                space(delta.size + delta.targetSize)
                val patchUrl = release.assetUrl.substringBeforeLast('/') + "/" + delta.name
                report(ProgressPhase.ApkDelta, 0, delta.size)
                withAsset(patchUrl) { input, length ->
                    require(length <= 0 || length == delta.size)
                    patch.outputStream().buffered().use { output ->
                        copyLimited(input, output, delta.size, ::check) {
                            report(ProgressPhase.ApkDelta, it, delta.size)
                        }
                    }
                }
                report(ProgressPhase.ApkPatchCheck)
                delta.apply(base, patch, part, ::check) { written ->
                    report(ProgressPhase.ApkBuild, written, delta.targetSize)
                }
                verify(part)
                PersistentDiagnosticLog.info(TAG, "Delta verified ${delta.from}->${delta.to} bytes=${delta.size} sha256=${delta.targetSha}")
            }, fallback = { error ->
                if (error != null) {
                    PersistentDiagnosticLog.warn(TAG, "Delta rejected, downloading full APK", error)
                }
                patch.delete()
                part.delete()
                check()
                val phase = if (error == null) ProgressPhase.ApkFull else ProgressPhase.ApkFallback
                report(phase, 0, release.sizeBytes ?: -1)
                withAsset(release.assetUrl) { input, length ->
                    val expected = release.sizeBytes ?: length
                    if (expected > 0) space(expected)
                    part.outputStream().buffered().use { output ->
                        val limit = if (expected > 0) expected else LauncherSelfUpdatePolicy.MAX_APK_BYTES
                        val n = copyLimited(input, output, limit, ::check) { report(phase, it, expected) }
                        if (expected > 0 && n != expected) throw IOException("完整安装包大小不匹配")
                    }
                }
                verify(part)
            })
            check()
            if (!part.renameTo(finalFile)) throw IOException("无法保存已校验的安装包")
            dir.listFiles()?.filter { it != finalFile && it.name.endsWith(".apk") }?.forEach { it.delete() }
            PersistentDiagnosticLog.info(TAG, "Verified launcher update apk=${finalFile.name} size=${finalFile.length()}")
            return finalFile
        } finally {
            part.delete()
            patch.delete()
        }
    }

    private fun withAsset(url: String, read: (java.io.InputStream, Long) -> Unit) {
        val conn = openConnectionFollowingRedirects(
            url, "application/octet-stream", LauncherSelfUpdatePolicy::allowsAssetRedirect
        )
        try {
            if (conn.responseCode != HttpURLConnection.HTTP_OK) throw IOException("更新下载失败（HTTP ${conn.responseCode}）")
            conn.inputStream.buffered().use { read(it, conn.contentLengthLong) }
        } finally {
            conn.disconnect()
        }
    }

    private fun copyLimited(
        input: java.io.InputStream, output: java.io.OutputStream, limit: Long,
        check: () -> Unit, progress: (Long) -> Unit
    ): Long {
        require(limit in 1..LauncherSelfUpdatePolicy.MAX_APK_BYTES)
        var total = 0L
        val buffer = ByteArray(65536)
        while (true) {
            check()
            val n = input.read(buffer)
            if (n < 0) return total
            total += n
            if (total > limit) throw IOException("下载内容超出预期大小")
            output.write(buffer, 0, n)
            progress(total)
        }
    }

    fun canRequestPackageInstalls(): Boolean {
        return Build.VERSION.SDK_INT < Build.VERSION_CODES.O || context.packageManager.canRequestPackageInstalls()
    }

    fun buildUnknownSourcesSettingsIntent(): Intent {
        return Intent(
            Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
            Uri.parse("package:${context.packageName}")
        )
    }

    fun buildInstallApkIntent(apkFile: File): Intent {
        val authority = "${context.packageName}.launcherupdate.fileprovider"
        val contentUri = FileProvider.getUriForFile(context, authority, apkFile)
        return Intent(Intent.ACTION_VIEW).apply {
            setDataAndType(contentUri, "application/vnd.android.package-archive")
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
    }

    private fun verifyDownloadedApk(
        apkFile: File,
        release: LauncherUpdateRelease,
        currentVersionCode: Long,
        check: () -> Unit
    ) {
        val size = apkFile.length()
        if (size <= 0 || size > LauncherSelfUpdatePolicy.MAX_APK_BYTES ||
            (release.sizeBytes != null && size != release.sizeBytes)) throw IOException("安装包大小不匹配")
        if (release.sha256 != null && !LauncherDelta.digest(apkFile, check).equals(release.sha256, true)) {
            throw IOException("安装包 SHA-256 校验失败")
        }
        val archiveInfo = readArchiveInfo(apkFile)
            ?: throw IOException("无法解析下载的安装包，文件可能已损坏")
        if (archiveInfo.packageName != LauncherSelfUpdatePolicy.EXPECTED_PACKAGE_NAME
            || archiveInfo.packageName != context.packageName
        ) {
            throw IOException("安装包包名不匹配（${archiveInfo.packageName}），拒绝安装以保护容器数据")
        }
        val archiveVersionCode = extractVersionCode(archiveInfo)
        if (archiveVersionCode <= currentVersionCode) {
            throw IOException("下载的安装包版本号（$archiveVersionCode）不高于当前版本（$currentVersionCode）")
        }
        if (release.delta != null && archiveVersionCode != release.delta.to) {
            throw IOException("安装包版本与增量清单不匹配")
        }
        val installedDigests = readInstalledSigningDigests()
        val archiveDigests = extractSigningDigests(archiveInfo)
        if (installedDigests.isEmpty() || archiveDigests.isEmpty() || installedDigests != archiveDigests) {
            throw IOException("安装包签名证书与当前应用不一致，拒绝覆盖安装以保护容器数据")
        }
    }

    @Suppress("DEPRECATION")
    private fun readArchiveInfo(apkFile: File): PackageInfo? {
        val pm = context.packageManager
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            pm.getPackageArchiveInfo(
                apkFile.absolutePath,
                PackageManager.PackageInfoFlags.of(PackageManager.GET_SIGNING_CERTIFICATES.toLong())
            )
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            pm.getPackageArchiveInfo(apkFile.absolutePath, PackageManager.GET_SIGNING_CERTIFICATES)
        } else {
            pm.getPackageArchiveInfo(apkFile.absolutePath, PackageManager.GET_SIGNATURES)
        }
    }

    @Suppress("DEPRECATION")
    private fun readInstalledSigningDigests(): Set<String> {
        val pm = context.packageManager
        val info = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            pm.getPackageInfo(
                context.packageName,
                PackageManager.PackageInfoFlags.of(PackageManager.GET_SIGNING_CERTIFICATES.toLong())
            )
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            pm.getPackageInfo(context.packageName, PackageManager.GET_SIGNING_CERTIFICATES)
        } else {
            pm.getPackageInfo(context.packageName, PackageManager.GET_SIGNATURES)
        }
        return extractSigningDigests(info)
    }

    @Suppress("DEPRECATION")
    private fun extractSigningDigests(info: PackageInfo): Set<String> {
        val signatures = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            val signingInfo = info.signingInfo ?: return emptySet()
            if (signingInfo.hasMultipleSigners()) signingInfo.apkContentsSigners
            else signingInfo.signingCertificateHistory
        } else {
            info.signatures
        } ?: return emptySet()
        return signatures.map { sig ->
            MessageDigest.getInstance("SHA-256")
                .digest(sig.toByteArray())
                .joinToString("") { "%02x".format(it) }
        }.toSet()
    }

    @Suppress("DEPRECATION")
    private fun extractVersionCode(info: PackageInfo): Long {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            info.longVersionCode
        } else {
            info.versionCode.toLong()
        }
    }

    private data class HttpTextResponse(val code: Int, val finalUrl: String, val body: String)

    private fun fetchText(
        url: String,
        accept: String,
        allowRedirect: (original: String, target: String) -> Boolean
    ): HttpTextResponse {
        val conn = openConnectionFollowingRedirects(url, accept, allowRedirect)
        return try {
            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else conn.errorStream
            val body = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }.orEmpty()
            HttpTextResponse(code = code, finalUrl = conn.url.toString(), body = body)
        } finally {
            conn.disconnect()
        }
    }

    private fun openConnectionFollowingRedirects(
        initialUrl: String,
        accept: String,
        allowRedirect: (original: String, target: String) -> Boolean
    ): HttpURLConnection {
        var currentUrl = initialUrl
        repeat(MAX_REDIRECTS + 1) { hop ->
            val conn = (URL(currentUrl).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = false
                connectTimeout = CONNECT_TIMEOUT_MS
                readTimeout = READ_TIMEOUT_MS
                requestMethod = "GET"
                setRequestProperty("Accept", accept)
                setRequestProperty("User-Agent", USER_AGENT)
            }
            val code = conn.responseCode
            if (code in setOf(301, 302, 303, 307, 308)) {
                val location = conn.getHeaderField("Location")
                conn.disconnect()
                if (location.isNullOrBlank() || hop >= MAX_REDIRECTS) {
                    throw IOException("更新请求重定向异常")
                }
                val resolved = URI(currentUrl).resolve(location).toASCIIString()
                if (!allowRedirect(initialUrl, resolved)) {
                    throw IOException("更新下载地址超出官方安全域名白名单")
                }
                currentUrl = resolved
                return@repeat
            }
            return conn
        }
        throw IOException("更新请求重定向次数过多")
    }

    internal class CancelledDownloadException : IOException("已取消下载")

    companion object {
        private const val TAG = "LauncherSelfUpdate"
        private const val STAGE = "incoming.part.apk"
        private const val CACHE_DIR_NAME = "launcher_updates"
        private const val KEY_ACKNOWLEDGED_UPDATE = "launcher_update_acknowledged_key"
        private const val KEY_LAST_AUTO_CHECK_MS = "launcher_update_last_auto_check_ms"
        private const val MAX_REDIRECTS = 5
        private const val CONNECT_TIMEOUT_MS = 15_000
        private const val READ_TIMEOUT_MS = 30_000
        private const val USER_AGENT = "LimbusLocalizer-Android-Updater"
    }
}
