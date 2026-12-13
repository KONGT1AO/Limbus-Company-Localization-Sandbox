package com.example.limbuszhcn.update

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 验证在线汉化源自动检查冷却、版本比较与「02 汉化」克制红点逻辑。
 */
class TranslationSourceUpdatePolicyTest {

    @Test
    fun `auto check stays disabled when setting is off`() {
        val now = 100_000_000L
        assertFalse(
            TranslationSourceUpdatePolicy.shouldRunAutoCheck(
                autoCheckEnabled = false,
                nowMs = now,
                lastCheckMs = 0L
            )
        )
        assertTrue(
            TranslationSourceUpdatePolicy.shouldRunAutoCheck(
                autoCheckEnabled = true,
                nowMs = now,
                lastCheckMs = 0L
            )
        )
        assertFalse(
            TranslationSourceUpdatePolicy.shouldRunAutoCheck(
                autoCheckEnabled = true,
                nowMs = now,
                lastCheckMs = now - TranslationSourceUpdatePolicy.AUTO_CHECK_COOLDOWN_MS + 1L
            )
        )
        assertTrue(
            TranslationSourceUpdatePolicy.shouldRunAutoCheck(
                autoCheckEnabled = true,
                nowMs = now,
                lastCheckMs = now - TranslationSourceUpdatePolicy.AUTO_CHECK_COOLDOWN_MS
            )
        )
    }

    @Test
    fun `compares date stamp and semver versions accurately across sources`() {
        // 同一日期下增量序号递增
        assertTrue(TranslationSourceUpdatePolicy.isRemoteVersionNewer("v2026121002", "2026121001"))
        assertFalse(TranslationSourceUpdatePolicy.isRemoteVersionNewer("v2026121001", "2026121001"))
        assertFalse(TranslationSourceUpdatePolicy.isRemoteVersionNewer("20261210", "2026121001"))
        // 跨源：零协会新一天 8 位日期 > 昨日 10 位日期序号
        assertTrue(TranslationSourceUpdatePolicy.isRemoteVersionNewer("20261211", "2026121001"))
        assertTrue(TranslationSourceUpdatePolicy.isRemoteVersionNewer("v2026121001", "20261210"))
        // 语义版本
        assertTrue(TranslationSourceUpdatePolicy.isRemoteVersionNewer("v1.10.0", "1.9.5"))
        assertFalse(TranslationSourceUpdatePolicy.isRemoteVersionNewer("v1.2.0", "1.2.0"))
        // 无本地版本时视远端为可用更新
        assertTrue(TranslationSourceUpdatePolicy.isRemoteVersionNewer("20261210", null))
    }

    @Test
    fun `badge never shows when auto check is disabled and clears once acknowledged`() {
        val latest = TranslationSourceLatestInfo(
            sourceId = TranslationSourceStore.ZERO_ASSOCIATION_SOURCE.id,
            sourceName = "零协会汉化",
            tagName = "20261213",
            normalizedVersion = "20261213",
            assetName = "LimbusLocalize_20261213.7z"
        )
        val state = TranslationSourceCheckState.UpdateAvailable(latest, localVersion = "20261210")

        // 默认关闭时不亮红点
        assertFalse(
            TranslationSourceUpdatePolicy.shouldShowTranslationTabBadge(
                autoCheckEnabled = false,
                fullCheckState = state,
                selectedSourceId = latest.sourceId,
                incrementalRelease = null,
                hasBasePack = true,
                localVersion = "20261210",
                acknowledgedKeys = emptySet()
            )
        )
        // 开启后有更新且未读时亮红点
        assertTrue(
            TranslationSourceUpdatePolicy.shouldShowTranslationTabBadge(
                autoCheckEnabled = true,
                fullCheckState = state,
                selectedSourceId = latest.sourceId,
                incrementalRelease = null,
                hasBasePack = true,
                localVersion = "20261210",
                acknowledgedKeys = emptySet()
            )
        )
        // 看过即消
        assertFalse(
            TranslationSourceUpdatePolicy.shouldShowTranslationTabBadge(
                autoCheckEnabled = true,
                fullCheckState = state,
                selectedSourceId = latest.sourceId,
                incrementalRelease = null,
                hasBasePack = true,
                localVersion = "20261210",
                acknowledgedKeys = setOf(latest.updateKey)
            )
        )
    }

    @Test
    fun `incremental patch update triggers badge only when base pack exists and version is newer`() {
        val inc = GitHubPackReleaseInfo(
            owner = "KONGT1AO",
            repository = "MEOWPHISTO-zh-CN",
            tagName = "v2026121301",
            normalizedVersion = "2026121301",
            releaseName = "v2026121301",
            releaseNotes = "更新",
            publishedAt = "2026-12-13T00:00:00Z",
            assetName = "MEOWPHISTO_zh-CN_Patch_v2026121301.zip",
            assetUrl = "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/v2026121301/MEOWPHISTO_zh-CN_Patch_v2026121301.zip",
            sizeBytes = 1024L,
            sha256 = null,
            mode = GitHubPackAssetMode.INCREMENTAL_PATCH
        )

        // 没有底包时不靠增量包亮红点
        assertFalse(
            TranslationSourceUpdatePolicy.shouldShowTranslationTabBadge(
                autoCheckEnabled = true,
                fullCheckState = TranslationSourceCheckState.Idle,
                selectedSourceId = TranslationSourceStore.ZERO_ASSOCIATION_SOURCE.id,
                incrementalRelease = inc,
                hasBasePack = false,
                localVersion = null,
                acknowledgedKeys = emptySet()
            )
        )
        // 有底包且增量更新更晚时亮红点
        assertTrue(
            TranslationSourceUpdatePolicy.shouldShowTranslationTabBadge(
                autoCheckEnabled = true,
                fullCheckState = TranslationSourceCheckState.Idle,
                selectedSourceId = TranslationSourceStore.ZERO_ASSOCIATION_SOURCE.id,
                incrementalRelease = inc,
                hasBasePack = true,
                localVersion = "2026121001",
                acknowledgedKeys = emptySet()
            )
        )
        // 合并已读键保持上限
        val keys = (1..35).map { "k$it" }.toSet()
        val merged = TranslationSourceUpdatePolicy.mergeAcknowledgedKeys(emptySet(), keys)
        assertEquals(TranslationSourceUpdatePolicy.MAX_ACKNOWLEDGED_KEYS, merged.size)
    }
}
