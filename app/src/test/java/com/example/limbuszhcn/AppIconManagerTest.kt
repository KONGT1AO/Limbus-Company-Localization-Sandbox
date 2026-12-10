package com.example.limbuszhcn

import android.content.pm.PackageManager
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppIconManagerTest {

    private class FakeComponentStateStore(
        initialStates: Map<String, Int> = emptyMap()
    ) : ComponentStateStore {
        val states = initialStates.toMutableMap()
        val operations = mutableListOf<Pair<String, Boolean>>()
        val batches = mutableListOf<List<Pair<String, Boolean>>>()

        override fun getState(aliasClassName: String): Int =
            states[aliasClassName] ?: PackageManager.COMPONENT_ENABLED_STATE_DEFAULT

        override fun setEnabled(aliasClassName: String, enabled: Boolean) {
            operations += aliasClassName to enabled
            states[aliasClassName] = if (enabled) {
                PackageManager.COMPONENT_ENABLED_STATE_ENABLED
            } else {
                PackageManager.COMPONENT_ENABLED_STATE_DISABLED
            }
        }

        override fun applyBatch(updates: List<Pair<String, Boolean>>) {
            batches += updates
            super.applyBatch(updates)
        }
    }

    @Test
    fun `presets have unique ids aliases drawables and single default`() {
        val presets = AppIconPreset.entries
        assertEquals(15, presets.size)
        assertEquals(
            listOf(
                "xicun",
                "pwie",
                "dante",
                "yi_sang",
                "faust",
                "don_quixote",
                "ryoshu",
                "meursault",
                "hong_lu",
                "heathcliff",
                "ishmael",
                "rodya",
                "sinclair",
                "outis",
                "gregor"
            ),
            presets.map { it.id }
        )
        assertEquals(presets.size, presets.map { it.id }.toSet().size)
        assertEquals(presets.size, presets.map { it.aliasClassName }.toSet().size)
        assertEquals(presets.size, presets.map { it.iconRes }.toSet().size)
        assertEquals(1, presets.count { it.isDefault })
        assertEquals(AppIconPreset.XICUN, presets.single { it.isDefault })
        assertEquals(AppIconPreset.XICUN, AppIconPreset.defaultPreset)
    }

    @Test
    fun `initial default manifest state resolves to Xicun and ignores redundant switch`() {
        val store = FakeComponentStateStore()
        assertEquals(AppIconPreset.XICUN, AppIconManager.currentPreset(store))
        assertFalse(AppIconManager.applyPreset(store, AppIconPreset.XICUN))
        assertTrue(store.operations.isEmpty())
    }

    @Test
    fun `switching to sinners enables target alias and only disables active alias in a single batch`() {
        val store = FakeComponentStateStore()

        assertTrue(AppIconManager.applyPreset(store, AppIconPreset.PWIE))
        assertEquals(AppIconPreset.PWIE, AppIconManager.currentPreset(store))
        assertEquals(1, store.batches.size)
        assertEquals(
            listOf(
                AppIconPreset.PWIE.aliasClassName to true,
                AppIconPreset.XICUN.aliasClassName to false
            ),
            store.operations
        )
        assertFalse(AppIconManager.applyPreset(store, AppIconPreset.PWIE))

        store.operations.clear()
        store.batches.clear()
        assertTrue(AppIconManager.applyPreset(store, AppIconPreset.YI_SANG))
        assertEquals(AppIconPreset.YI_SANG, AppIconManager.currentPreset(store))
        assertEquals(1, store.batches.size)
        assertEquals(
            listOf(
                AppIconPreset.YI_SANG.aliasClassName to true,
                AppIconPreset.PWIE.aliasClassName to false
            ),
            store.operations
        )

        // 切换到格里高尔：仅单次批量提交启用格里高尔与禁用李箱，不重复触碰其余已禁用别名
        store.operations.clear()
        store.batches.clear()
        assertTrue(AppIconManager.applyPreset(store, AppIconPreset.GREGOR))
        assertEquals(AppIconPreset.GREGOR, AppIconManager.currentPreset(store))
        assertEquals(1, store.batches.size)
        assertEquals(
            listOf(
                AppIconPreset.GREGOR.aliasClassName to true,
                AppIconPreset.YI_SANG.aliasClassName to false
            ),
            store.operations
        )
        assertFalse(AppIconManager.applyPreset(store, AppIconPreset.GREGOR))

        // 再切换回当期默认惜春
        store.operations.clear()
        store.batches.clear()
        assertTrue(AppIconManager.applyPreset(store, AppIconPreset.XICUN))
        assertEquals(AppIconPreset.XICUN, AppIconManager.currentPreset(store))
        assertEquals(1, store.batches.size)
        assertEquals(
            listOf(
                AppIconPreset.XICUN.aliasClassName to true,
                AppIconPreset.GREGOR.aliasClassName to false
            ),
            store.operations
        )
    }

    private class FakePendingPresetStore(
        private var pendingId: String? = null
    ) : PendingPresetStore {
        override fun getPendingPresetId(): String? = pendingId
        override fun setPendingPresetId(id: String?) {
            pendingId = id
        }
    }

    @Test
    fun `reconcileAliasStates disables newly introduced default alias when previous choice is active`() {
        val store = FakeComponentStateStore(
            initialStates = mapOf(
                AppIconPreset.FAUST.aliasClassName to PackageManager.COMPONENT_ENABLED_STATE_ENABLED,
                AppIconPreset.DANTE.aliasClassName to PackageManager.COMPONENT_ENABLED_STATE_DISABLED
            )
        )

        assertTrue(AppIconManager.reconcileAliasStates(store))
        assertEquals(
            PackageManager.COMPONENT_ENABLED_STATE_DISABLED,
            store.getState(AppIconPreset.XICUN.aliasClassName)
        )
        assertEquals(
            PackageManager.COMPONENT_ENABLED_STATE_ENABLED,
            store.getState(AppIconPreset.FAUST.aliasClassName)
        )
        assertEquals(AppIconPreset.FAUST, AppIconManager.currentPreset(store))
        assertFalse(AppIconManager.reconcileAliasStates(store))
    }

    @Test
    fun `queuePreset previews selection without touching aliases until applyPendingPresetIfNeeded runs`() {
        val store = FakeComponentStateStore()
        val pendingStore = FakePendingPresetStore()

        // 连续点选多个角色时，不应立即修改任何 <activity-alias> 状态
        assertEquals(
            IconSelectionOutcome.QUEUED,
            AppIconManager.queuePreset(store, pendingStore, AppIconPreset.YI_SANG)
        )
        assertEquals(AppIconPreset.YI_SANG, AppIconManager.selectedPreset(store, pendingStore))
        assertEquals(AppIconPreset.XICUN, AppIconManager.currentPreset(store))
        assertTrue(store.operations.isEmpty())

        assertEquals(
            IconSelectionOutcome.QUEUED,
            AppIconManager.queuePreset(store, pendingStore, AppIconPreset.GREGOR)
        )
        assertEquals(AppIconPreset.GREGOR, AppIconManager.selectedPreset(store, pendingStore))
        assertTrue(store.operations.isEmpty())

        // 点回当前真实已生效图标时，自动撤销待切换队列
        assertEquals(
            IconSelectionOutcome.REVERTED_PENDING,
            AppIconManager.queuePreset(store, pendingStore, AppIconPreset.XICUN)
        )
        assertEquals(null, AppIconManager.pendingPreset(store, pendingStore))
        assertEquals(AppIconPreset.XICUN, AppIconManager.selectedPreset(store, pendingStore))
        assertEquals(
            IconSelectionOutcome.ALREADY_ACTIVE,
            AppIconManager.queuePreset(store, pendingStore, AppIconPreset.XICUN)
        )

        // 重新选择格里高尔并在退后台时一次性应用且保持幂等
        assertEquals(
            IconSelectionOutcome.QUEUED,
            AppIconManager.queuePreset(store, pendingStore, AppIconPreset.GREGOR)
        )
        assertEquals(
            AppIconPreset.GREGOR,
            AppIconManager.applyPendingPresetIfNeeded(store, pendingStore)
        )
        assertEquals(AppIconPreset.GREGOR, AppIconManager.currentPreset(store))
        assertEquals(
            AppIconPreset.GREGOR.aliasClassName to true,
            store.operations.first()
        )
        assertEquals(null, AppIconManager.pendingPreset(store, pendingStore))
        assertEquals(null, AppIconManager.applyPendingPresetIfNeeded(store, pendingStore))
    }
}
