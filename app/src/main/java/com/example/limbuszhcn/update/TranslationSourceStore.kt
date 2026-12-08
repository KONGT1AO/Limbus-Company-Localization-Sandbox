package com.example.limbuszhcn.update

import android.content.SharedPreferences
import org.json.JSONArray
import org.json.JSONObject
import java.net.URI
import java.util.UUID

/**
 * 在线汉化源类别。
 */
enum class TranslationSourceKind {
    /** 都市零协会官方仓库（沿用既有严格数字 Tag 与 LimbusLocalize_<ver> 协议）。 */
    ZERO_ASSOCIATION,

    /** MEOWPHISTO 汉化仓库（同仓库同时发布全量包与 `_Patch_` 增量补丁包，需严格区分）。 */
    MEOWPHISTO,

    /** 用户自定义 GitHub Releases 汉化源。 */
    CUSTOM
}

/**
 * 单条在线汉化源配置。
 */
data class TranslationSource(
    val id: String,
    val name: String,
    val releaseUrl: String,
    val kind: TranslationSourceKind,
    val builtIn: Boolean = false
)

/**
 * 轻量键值对存储抽象，便于 JVM 单元测试直接验证持久化与旧链接迁移逻辑。
 */
internal interface TranslationSourcePrefsBackend {
    fun getString(key: String): String?
    fun putString(key: String, value: String?)
}

internal class SharedPreferencesSourceBackend(
    private val preferences: SharedPreferences
) : TranslationSourcePrefsBackend {
    override fun getString(key: String): String? = preferences.getString(key, null)

    override fun putString(key: String, value: String?) {
        val editor = preferences.edit()
        if (value == null) {
            editor.remove(key)
        } else {
            editor.putString(key, value)
        }
        editor.apply()
    }
}

/**
 * 管理内置与用户自定义的在线汉化源列表，并兼容旧版本单条 `github_release_url` 配置的无损迁移。
 */
class TranslationSourceStore internal constructor(
    private val backend: TranslationSourcePrefsBackend
) {
    constructor(preferences: SharedPreferences) : this(SharedPreferencesSourceBackend(preferences))

    private var migrated = false

    /** 返回全部可用汉化源（内置源置顶，随后为用户自定义源）。 */
    fun loadSources(): List<TranslationSource> {
        ensureMigrated()
        return BUILTIN_SOURCES + loadCustomSources()
    }

    /** 返回当前选中的在线汉化源；若缺失或已被删除则回退到默认的「零协会汉化」。 */
    fun selectedSource(): TranslationSource {
        val all = loadSources()
        val selectedId = backend.getString(KEY_SELECTED_SOURCE_ID)?.trim().orEmpty()
        return all.firstOrNull { it.id == selectedId } ?: DEFAULT_SOURCE
    }

    /** 切换当前选中的在线汉化源。 */
    fun selectSource(sourceId: String): TranslationSource {
        val all = loadSources()
        val matched = all.firstOrNull { it.id == sourceId }
            ?: throw IllegalArgumentException("未找到指定的汉化源")
        backend.putString(KEY_SELECTED_SOURCE_ID, matched.id)
        backend.putString(LEGACY_KEY_GITHUB_RELEASE_URL, matched.releaseUrl)
        return matched
    }

    /** 添加一条用户自定义汉化源并自动设为当前选中源。 */
    fun addCustomSource(rawName: String, rawUrl: String): TranslationSource {
        ensureMigrated()
        val cleanName = normalizeSourceName(rawName)
        val normalizedUrl = normalizeGitHubReleaseUrl(rawUrl)
        val existing = loadCustomSources().toMutableList()
        val created = TranslationSource(
            id = "custom_${UUID.randomUUID().toString().replace("-", "").take(12)}",
            name = cleanName,
            releaseUrl = normalizedUrl,
            kind = TranslationSourceKind.CUSTOM,
            builtIn = false
        )
        existing += created
        saveCustomSources(existing)
        backend.putString(KEY_SELECTED_SOURCE_ID, created.id)
        backend.putString(LEGACY_KEY_GITHUB_RELEASE_URL, created.releaseUrl)
        return created
    }

    /** 修改已有自定义汉化源的名称与 GitHub 链接。 */
    fun updateCustomSource(sourceId: String, rawName: String, rawUrl: String): TranslationSource {
        ensureMigrated()
        val cleanName = normalizeSourceName(rawName)
        val normalizedUrl = normalizeGitHubReleaseUrl(rawUrl)
        val existing = loadCustomSources().toMutableList()
        val index = existing.indexOfFirst { it.id == sourceId }
        require(index >= 0) { "内置汉化源不支持编辑，或该自定义源不存在" }
        val updated = existing[index].copy(name = cleanName, releaseUrl = normalizedUrl)
        existing[index] = updated
        saveCustomSources(existing)
        if (backend.getString(KEY_SELECTED_SOURCE_ID) == sourceId) {
            backend.putString(LEGACY_KEY_GITHUB_RELEASE_URL, updated.releaseUrl)
        }
        return updated
    }

    /** 删除指定自定义汉化源；若删除的是当前选中源，则自动回退到默认「零协会汉化」。 */
    fun deleteCustomSource(sourceId: String): TranslationSource {
        ensureMigrated()
        val existing = loadCustomSources().toMutableList()
        val removed = existing.removeAll { it.id == sourceId }
        require(removed) { "内置汉化源不可删除，或该自定义源不存在" }
        saveCustomSources(existing)
        if (backend.getString(KEY_SELECTED_SOURCE_ID) == sourceId) {
            backend.putString(KEY_SELECTED_SOURCE_ID, DEFAULT_SOURCE.id)
            backend.putString(LEGACY_KEY_GITHUB_RELEASE_URL, DEFAULT_SOURCE.releaseUrl)
        }
        return selectedSource()
    }

    private fun ensureMigrated() {
        if (migrated) return
        migrated = true
        if (backend.getString(KEY_MIGRATED_FLAG) == "1") return

        val legacyUrl = backend.getString(LEGACY_KEY_GITHUB_RELEASE_URL)?.trim().orEmpty()
        if (legacyUrl.isNotEmpty()) {
            val normalizedLegacy = runCatching { normalizeGitHubReleaseUrl(legacyUrl) }.getOrNull()
            if (normalizedLegacy != null) {
                val matchedBuiltin = BUILTIN_SOURCES.firstOrNull {
                    it.releaseUrl.equals(normalizedLegacy, ignoreCase = true)
                }
                if (matchedBuiltin != null) {
                    if (backend.getString(KEY_SELECTED_SOURCE_ID).isNullOrBlank()) {
                        backend.putString(KEY_SELECTED_SOURCE_ID, matchedBuiltin.id)
                    }
                } else {
                    val customList = loadCustomSources().toMutableList()
                    val alreadyPresent = customList.firstOrNull {
                        it.releaseUrl.equals(normalizedLegacy, ignoreCase = true)
                    }
                    val target = alreadyPresent ?: TranslationSource(
                        id = "custom_migrated",
                        name = "自定义汉化源",
                        releaseUrl = normalizedLegacy,
                        kind = TranslationSourceKind.CUSTOM,
                        builtIn = false
                    ).also {
                        customList += it
                        saveCustomSources(customList)
                    }
                    if (backend.getString(KEY_SELECTED_SOURCE_ID).isNullOrBlank()) {
                        backend.putString(KEY_SELECTED_SOURCE_ID, target.id)
                    }
                }
            }
        }
        if (backend.getString(KEY_SELECTED_SOURCE_ID).isNullOrBlank()) {
            backend.putString(KEY_SELECTED_SOURCE_ID, DEFAULT_SOURCE.id)
        }
        backend.putString(KEY_MIGRATED_FLAG, "1")
    }

    private fun loadCustomSources(): List<TranslationSource> {
        val raw = backend.getString(KEY_CUSTOM_SOURCES_JSON)?.trim().orEmpty()
        if (raw.isEmpty()) return emptyList()
        return runCatching {
            val array = JSONArray(raw)
            buildList {
                for (index in 0 until array.length()) {
                    val obj = array.optJSONObject(index) ?: continue
                    val id = obj.optString("id").trim()
                    val name = obj.optString("name").trim()
                    val url = obj.optString("releaseUrl").trim()
                    if (id.isNotEmpty() && name.isNotEmpty() && url.isNotEmpty()) {
                        add(
                            TranslationSource(
                                id = id,
                                name = name,
                                releaseUrl = url,
                                kind = TranslationSourceKind.CUSTOM,
                                builtIn = false
                            )
                        )
                    }
                }
            }
        }.getOrDefault(emptyList())
    }

    private fun saveCustomSources(sources: List<TranslationSource>) {
        val array = JSONArray()
        sources.forEach { src ->
            array.put(
                JSONObject().apply {
                    put("id", src.id)
                    put("name", src.name)
                    put("releaseUrl", src.releaseUrl)
                }
            )
        }
        backend.putString(KEY_CUSTOM_SOURCES_JSON, array.toString())
    }

    companion object {
        const val LEGACY_KEY_GITHUB_RELEASE_URL = "github_release_url"
        private const val KEY_SELECTED_SOURCE_ID = "selected_translation_source_id"
        private const val KEY_CUSTOM_SOURCES_JSON = "custom_translation_sources_json"
        private const val KEY_MIGRATED_FLAG = "translation_sources_migrated_v1"

        const val ZERO_ASSOCIATION_RELEASES_URL =
            "https://github.com/LocalizeLimbusCompany/LocalizeLimbusCompany/releases"
        const val MEOWPHISTO_RELEASES_URL =
            "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases"

        val ZERO_ASSOCIATION_SOURCE = TranslationSource(
            id = "builtin_zero_association",
            name = "零协会汉化",
            releaseUrl = ZERO_ASSOCIATION_RELEASES_URL,
            kind = TranslationSourceKind.ZERO_ASSOCIATION,
            builtIn = true
        )

        val MEOWPHISTO_SOURCE = TranslationSource(
            id = "builtin_meowphisto",
            name = "MEOWPHISTO",
            releaseUrl = MEOWPHISTO_RELEASES_URL,
            kind = TranslationSourceKind.MEOWPHISTO,
            builtIn = true
        )

        val DEFAULT_SOURCE: TranslationSource = ZERO_ASSOCIATION_SOURCE
        val BUILTIN_SOURCES: List<TranslationSource> = listOf(
            ZERO_ASSOCIATION_SOURCE,
            MEOWPHISTO_SOURCE
        )

        private val OWNER_REGEX = Regex("^[A-Za-z0-9][A-Za-z0-9-]{0,38}$")
        private val REPO_REGEX = Regex("^[A-Za-z0-9_.-]{1,100}$")
        private val TAG_REGEX = Regex("^[A-Za-z0-9._+-]{1,128}$")

        private fun normalizeSourceName(rawName: String): String {
            val clean = rawName.trim().replace(Regex("\\s+"), " ")
            require(clean.isNotEmpty()) { "请输入汉化源名称" }
            require(clean.length <= 24) { "汉化源名称不能超过 24 个字符" }
            return clean
        }

        /**
         * 规范化用户输入的 GitHub 仓库或 Releases 链接，仅接受公开 HTTPS GitHub 地址。
         */
        fun normalizeGitHubReleaseUrl(rawUrl: String): String {
            val trimmed = rawUrl.trim()
            require(trimmed.isNotEmpty()) { "请输入有效的 GitHub Releases 链接" }
            val uri = runCatching { URI(trimmed) }
                .getOrElse { throw IllegalArgumentException("GitHub 链接格式无效") }
            require(uri.scheme.equals("https", ignoreCase = true) && uri.host != null) {
                "仅支持 HTTPS 的公开 GitHub 仓库链接"
            }
            require(uri.rawUserInfo == null && uri.port in setOf(-1, 443) && uri.rawFragment == null) {
                "GitHub 链接不得包含账号凭据、自定义端口或锚点"
            }
            val host = uri.host.lowercase()
            require(host == "github.com" || host == "api.github.com") {
                "仅支持 github.com 或 api.github.com 公开仓库链接"
            }
            require(!uri.rawPath.contains("//")) { "GitHub 链接路径格式不正确" }

            val rawParts = uri.rawPath.trim('/').split('/').filter { it.isNotEmpty() }
            val parts = if (host == "api.github.com") {
                require(rawParts.firstOrNull() == "repos") { "无效的 GitHub API 仓库路径" }
                rawParts.drop(1)
            } else {
                rawParts
            }
            require(parts.size >= 2) { "请填写完整的 GitHub 仓库链接，例如 https://github.com/所有者/仓库名" }
            val owner = parts[0]
            val repo = parts[1].removeSuffix(".git")
            require(OWNER_REGEX.matches(owner) && REPO_REGEX.matches(repo) && repo !in setOf(".", "..")) {
                "GitHub 仓库所有者或仓库名无效"
            }

            if (parts.size == 2) {
                return "https://github.com/$owner/$repo/releases"
            }
            require(parts[2] == "releases") {
                "请填写仓库首页链接或 /releases 页面链接"
            }
            return when {
                parts.size == 3 -> "https://github.com/$owner/$repo/releases"
                parts.size == 4 && parts[3] == "latest" ->
                    "https://github.com/$owner/$repo/releases/latest"
                parts.size == 5 && (parts[3] == "tag" || parts[3] == "tags") && TAG_REGEX.matches(parts[4]) ->
                    "https://github.com/$owner/$repo/releases/tag/${parts[4]}"
                else -> throw IllegalArgumentException("不支持的 GitHub Releases 子路径")
            }
        }
    }
}
