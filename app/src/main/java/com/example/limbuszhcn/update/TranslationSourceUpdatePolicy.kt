package com.example.limbuszhcn.update

import java.math.BigInteger

/**
 * 在线汉化源远端最新全量版本的检查摘要。
 */
data class TranslationSourceLatestInfo(
    val sourceId: String,
    val sourceName: String,
    val tagName: String,
    val normalizedVersion: String,
    val assetName: String,
    val publishedAt: String = ""
) {
    /** 用于「看过即消」的唯一提醒标识，避免同一版本重复亮红点。 */
    val updateKey: String
        get() = "full#$sourceId#$normalizedVersion#$assetName"

    /** 面向界面展示的简洁版本号文本。 */
    val displayVersion: String
        get() {
            val trimmed = tagName.trim()
            return when {
                trimmed.isEmpty() -> "v$normalizedVersion"
                trimmed.startsWith("v", ignoreCase = true) -> trimmed
                else -> "v$trimmed"
            }
        }
}

/**
 * 「02 语言覆写 → 在线汉化源」卡片的手动/自动检查状态。
 */
sealed class TranslationSourceCheckState {
    data object Idle : TranslationSourceCheckState()
    data class Checking(val sourceId: String) : TranslationSourceCheckState()
    data class UpdateAvailable(
        val info: TranslationSourceLatestInfo,
        val localVersion: String?
    ) : TranslationSourceCheckState()
    data class UpToDate(
        val info: TranslationSourceLatestInfo,
        val localVersion: String?
    ) : TranslationSourceCheckState()
    data class Error(
        val sourceId: String,
        val message: String
    ) : TranslationSourceCheckState()
}

/**
 * 约束在线汉化源自动检查的冷却窗口、版本比较与「02 汉化」克制红点规则（纯 JVM 可单测）。
 */
internal object TranslationSourceUpdatePolicy {
    /** 自动静默检查冷却时间：3 小时，避免频繁切回启动台反复请求 GitHub。 */
    const val AUTO_CHECK_COOLDOWN_MS = 3L * 60L * 60L * 1000L
    const val MAX_ACKNOWLEDGED_KEYS = 30

    private val dottedNumericPattern = Regex("^[0-9]+(?:\\.[0-9]+)+$")
    private val pureDigitsPattern = Regex("^[0-9]+$")
    private val dateStampPattern = Regex("^(20[0-9]{6})([0-9]{0,4})$")

    /**
     * 仅在用户主动开启设置开关且冷却时间已过时允许自动静默检查。
     */
    fun shouldRunAutoCheck(
        autoCheckEnabled: Boolean,
        nowMs: Long,
        lastCheckMs: Long
    ): Boolean {
        if (!autoCheckEnabled) return false
        if (lastCheckMs <= 0L) return true
        return nowMs - lastCheckMs >= AUTO_CHECK_COOLDOWN_MS
    }

    /**
     * 规范化版本号（去除首尾空白与前缀 `v`/`V`）。
     */
    fun normalizeVersion(raw: String?): String {
        val trimmed = raw?.trim().orEmpty()
        if (trimmed.isEmpty()) return ""
        return trimmed.removePrefix("v").removePrefix("V").trim()
    }

    /**
     * 判断远端汉化版本是否严格新于当前本地版本。
     *
     * 兼容三种常见格式：
     * 1. 日期戳格式（如零协会 `20261211` 与 MEOWPHISTO `2026121001`）：先比前 8 位日期，再比当日序号；
     * 2. 纯数字或点分语义版本（如 `1.2.0` vs `1.1.9`）：按整数段逐段比较；
     * 3. 其他自定义非数字 Tag：内容不同即视为可能存在新版本，由「看过即消」防止反复打扰。
     */
    fun isRemoteVersionNewer(
        remoteVersionRaw: String?,
        localVersionRaw: String?
    ): Boolean {
        val remote = normalizeVersion(remoteVersionRaw)
        if (remote.isEmpty()) return false
        val local = normalizeVersion(localVersionRaw)
        if (local.isEmpty()) return true
        if (remote.equals(local, ignoreCase = true)) return false

        val remoteDate = dateStampPattern.matchEntire(remote)
        val localDate = dateStampPattern.matchEntire(local)
        if (remoteDate != null && localDate != null) {
            val dayCmp = remoteDate.groupValues[1].compareTo(localDate.groupValues[1])
            if (dayCmp != 0) return dayCmp > 0
            val remoteSeq = remoteDate.groupValues[2].takeIf { it.isNotEmpty() }?.toBigInteger() ?: BigInteger.ZERO
            val localSeq = localDate.groupValues[2].takeIf { it.isNotEmpty() }?.toBigInteger() ?: BigInteger.ZERO
            return remoteSeq > localSeq
        }

        if (pureDigitsPattern.matches(remote) && pureDigitsPattern.matches(local)) {
            return BigInteger(remote) > BigInteger(local)
        }

        if (dottedNumericPattern.matches(remote) && dottedNumericPattern.matches(local)) {
            val rParts = remote.split('.').map { BigInteger(it) }
            val lParts = local.split('.').map { BigInteger(it) }
            val count = maxOf(rParts.size, lParts.size)
            for (i in 0 until count) {
                val cmp = (rParts.getOrNull(i) ?: BigInteger.ZERO)
                    .compareTo(lParts.getOrNull(i) ?: BigInteger.ZERO)
                if (cmp != 0) return cmp > 0
            }
            return false
        }

        return true
    }

    /** 生成 MEOWPHISTO 增量补丁的「看过即消」唯一键。 */
    fun incrementalUpdateKey(release: GitHubPackReleaseInfo): String =
        "inc#${normalizeVersion(release.normalizedVersion.ifBlank { release.tagName })}#${release.assetName}"

    /**
     * 收集当前满足“有更新且尚未被查看”条件的提醒键列表。
     */
    fun pendingReminderKeys(
        autoCheckEnabled: Boolean,
        fullCheckState: TranslationSourceCheckState,
        selectedSourceId: String,
        incrementalRelease: GitHubPackReleaseInfo?,
        hasBasePack: Boolean,
        localVersion: String?,
        acknowledgedKeys: Set<String>,
        incrementalPlan: IncrementalPlan? = null
    ): Set<String> {
        if (!autoCheckEnabled) return emptySet()
        val pending = linkedSetOf<String>()
        if (fullCheckState is TranslationSourceCheckState.UpdateAvailable &&
            fullCheckState.info.sourceId == selectedSourceId &&
            isRemoteVersionNewer(fullCheckState.info.normalizedVersion, localVersion) &&
            fullCheckState.info.updateKey !in acknowledgedKeys
        ) {
            pending += fullCheckState.info.updateKey
        }
        if (hasBasePack && incrementalRelease != null) {
            val incVersion = incrementalRelease.normalizedVersion.ifBlank { incrementalRelease.tagName }
            val incKey = incrementalUpdateKey(incrementalRelease)
            val needsPatch = incrementalPlan?.canApply ?: isRemoteVersionNewer(incVersion, localVersion)
            if (needsPatch && incKey !in acknowledgedKeys) {
                pending += incKey
            }
        }
        return pending
    }

    /**
     * 判断底部「02 汉化」页签是否需要显示克制小红点。
     */
    fun shouldShowTranslationTabBadge(
        autoCheckEnabled: Boolean,
        fullCheckState: TranslationSourceCheckState,
        selectedSourceId: String,
        incrementalRelease: GitHubPackReleaseInfo?,
        hasBasePack: Boolean,
        localVersion: String?,
        acknowledgedKeys: Set<String>
    ): Boolean = pendingReminderKeys(
        autoCheckEnabled = autoCheckEnabled,
        fullCheckState = fullCheckState,
        selectedSourceId = selectedSourceId,
        incrementalRelease = incrementalRelease,
        hasBasePack = hasBasePack,
        localVersion = localVersion,
        acknowledgedKeys = acknowledgedKeys
    ).isNotEmpty()

    /**
     * 合并新确认的已读键并裁剪历史容量，避免 SharedPreferences 无限增长。
     */
    fun mergeAcknowledgedKeys(existing: Set<String>, newlySeen: Set<String>): Set<String> {
        if (newlySeen.isEmpty()) return existing
        val merged = LinkedHashSet<String>(existing.size + newlySeen.size)
        merged.addAll(existing)
        merged.addAll(newlySeen)
        if (merged.size <= MAX_ACKNOWLEDGED_KEYS) return merged
        return merged.toList().takeLast(MAX_ACKNOWLEDGED_KEYS).toSet()
    }
}
