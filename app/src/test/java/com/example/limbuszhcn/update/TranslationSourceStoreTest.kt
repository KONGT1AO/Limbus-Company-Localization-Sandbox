package com.example.limbuszhcn.update

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TranslationSourceStoreTest {

    private class InMemoryPrefsBackend(
        initial: Map<String, String> = emptyMap()
    ) : TranslationSourcePrefsBackend {
        val values = initial.toMutableMap()
        override fun getString(key: String): String? = values[key]
        override fun putString(key: String, value: String?) {
            if (value == null) values.remove(key) else values[key] = value
        }
    }

    @Test
    fun `defaults to Zero Association and exposes built-in MEOWPHISTO source`() {
        val store = TranslationSourceStore(InMemoryPrefsBackend())
        val sources = store.loadSources()

        assertEquals(2, sources.size)
        assertEquals("零协会汉化", sources[0].name)
        assertEquals(TranslationSourceKind.ZERO_ASSOCIATION, sources[0].kind)
        assertTrue(sources[0].builtIn)
        assertEquals("MEOWPHISTO", sources[1].name)
        assertEquals(TranslationSourceKind.MEOWPHISTO, sources[1].kind)
        assertEquals(TranslationSourceStore.MEOWPHISTO_RELEASES_URL, sources[1].releaseUrl)
        assertTrue(sources[1].builtIn)

        assertEquals(TranslationSourceStore.ZERO_ASSOCIATION_SOURCE.id, store.selectedSource().id)
    }

    @Test
    fun `supports adding editing selecting and deleting custom sources with URL normalization`() {
        val backend = InMemoryPrefsBackend()
        val store = TranslationSourceStore(backend)

        val added = store.addCustomSource("我的自建汉化", "https://github.com/Alice/Limbus-CN")
        assertEquals("我的自建汉化", added.name)
        assertEquals("https://github.com/Alice/Limbus-CN/releases", added.releaseUrl)
        assertEquals(TranslationSourceKind.CUSTOM, added.kind)
        assertFalse(added.builtIn)
        assertEquals(added.id, store.selectedSource().id)

        val updated = store.updateCustomSource(added.id, "Alice 汉化组", "https://github.com/Alice/Limbus-CN/releases/latest")
        assertEquals("Alice 汉化组", updated.name)
        assertEquals("https://github.com/Alice/Limbus-CN/releases/latest", updated.releaseUrl)
        assertEquals("Alice 汉化组", store.selectedSource().name)

        // 删除当前选中自定义源后自动回退到默认的零协会汉化
        val fallback = store.deleteCustomSource(added.id)
        assertEquals(TranslationSourceStore.ZERO_ASSOCIATION_SOURCE.id, fallback.id)
        assertEquals(2, store.loadSources().size)
    }

    @Test
    fun `migrates legacy custom github_release_url into selectable custom source`() {
        val backend = InMemoryPrefsBackend(
            mapOf(
                TranslationSourceStore.LEGACY_KEY_GITHUB_RELEASE_URL to
                    "https://github.com/ThirdParty/CustomLimbusZh/releases"
            )
        )
        val store = TranslationSourceStore(backend)
        val selected = store.selectedSource()

        assertEquals(TranslationSourceKind.CUSTOM, selected.kind)
        assertEquals("https://github.com/ThirdParty/CustomLimbusZh/releases", selected.releaseUrl)
        assertEquals(3, store.loadSources().size)
    }

    @Test(expected = IllegalArgumentException::class)
    fun `rejects non-GitHub custom source URL`() {
        TranslationSourceStore.normalizeGitHubReleaseUrl("https://evil.example.com/owner/repo/releases")
    }
}
