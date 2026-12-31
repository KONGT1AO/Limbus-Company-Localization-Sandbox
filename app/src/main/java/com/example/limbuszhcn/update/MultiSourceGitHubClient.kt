package com.example.limbuszhcn.update

import com.example.limbuszhcn.ProgressPhase
import com.example.limbuszhcn.TaskReporter

import android.content.SharedPreferences
import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedOutputStream
import java.io.FilterInputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URI
import java.net.URL
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import kotlin.io.path.createDirectories
import kotlin.io.path.deleteIfExists
import kotlin.io.path.exists
import kotlin.io.path.inputStream
import kotlin.io.path.moveTo
import kotlin.io.path.outputStream

/**
 * 远端 GitHub 汉化资产匹配模式。
 */
enum class GitHubPackAssetMode {
    /** 全量汉化包：严格排除文件名含 `_Patch_` 的增量补丁资产。 */
    FULL,

    /** 增量补丁包：仅匹配文件名含 `_Patch_` 的增量压缩包资产。 */
    INCREMENTAL_PATCH
}

/**
 * 从 GitHub Releases 解析出的汉化发布与目标资产信息。
 */
data class GitHubPackReleaseInfo(
    val owner: String,
    val repository: String,
    val tagName: String,
    val normalizedVersion: String,
    val releaseName: String,
    val releaseNotes: String,
    val publishedAt: String,
    val assetName: String,
    val assetUrl: String,
    val sizeBytes: Long?,
    val sha256: String?,
    val mode: GitHubPackAssetMode
)

/**
 * 「02 语言覆写」页增量汉化更新功能框的展示状态。
 */
sealed class IncrementalPatchUiState {
    data object Idle : IncrementalPatchUiState()
    data object Checking : IncrementalPatchUiState()
    data class Available(val catalog: IncrementalCatalog) : IncrementalPatchUiState() {
        val release get() = catalog.latest
    }
    data class Error(
        val message: String,
        val lastRelease: GitHubPackReleaseInfo? = null
    ) : IncrementalPatchUiState()
}

/**
 * 面向 MEOWPHISTO 与任意自定义 GitHub 汉化仓库的 Release 检查与安全下载客户端。
 *
 * 与原有零协会严格协议解耦：支持任意合法 Tag 格式（如 `v2026120301`、纯数字等），
 * 在同一仓库同步发布全量包与增量包时按 `_Patch_` 标识严格区分，
 * 并在 GitHub API 403/429 时自动回退到同仓库官方 Releases 网页解析。
 */
internal class MultiSourceGitHubClient(
    private val transport: MultiSourceHttpTransport = DefaultMultiSourceHttpTransport()
) {
    /** A latest-only or partially parsed page cannot prove that all intervening patches were found. */
    fun fetchIncrementalCatalog(previouslySeen: Set<String> = emptySet()): IncrementalCatalog {
        val repo = parseRepoRef(TranslationSourceStore.MEOWPHISTO_RELEASES_URL)
        val patches = sortedMapOf<Long, GitHubPackReleaseInfo>()
        val expected = previouslySeen.toMutableSet()
        val fullSizes = mutableMapOf<Long, Long>()
        val seen = mutableSetOf<String>()
        var page = 1
        while (true) {
            val response = try {
                transport.execute(MultiSourceHttpRequest(
                url = repo.apiUrl.substringBefore('?') + "?per_page=30&page=$page",
                headers = mapOf("Accept" to "application/vnd.github+json", "User-Agent" to USER_AGENT),
                allowRedirect = { _, _ -> false }, readTimeoutMillis = 25_000
                ))
            } catch (_: IOException) {
                null
            }
            val htmlFallback = response == null || response.statusCode in listOf(403, 429)
            val releases = if (htmlFallback) {
                response?.body?.close()
                // Never mix a partial API page with a differently paginated snapshot.
                seen.clear()
                patches.clear()
                fullSizes.clear()
                publicIncrementalHistory(repo)
            } else if (response != null && response.statusCode == 200) {
                JSONArray(response.bodyText())
            } else {
                checkNotNull(response)
                response.body.close()
                throw TranslationHttpException("无法核实完整补丁历史（HTTP ${response.statusCode}），请稍后刷新")
            }
            for (i in 0 until releases.length()) {
                val obj = releases.getJSONObject(i)
                if (obj.optBoolean("draft") || obj.optBoolean("prerelease")) continue
                val tag = obj.getString("tag_name")
                if (!seen.add(tag)) throw TranslationProtocolException("发布列表有变动，请刷新后再试")
                val assets = obj.getJSONArray("assets")
                val mode = GitHubPackAssetMode.INCREMENTAL_PATCH
                val hasPatch = (0 until assets.length()).any { matchesAssetMode(assets.getJSONObject(it).getString("name"), mode) }
                val announced = obj.optString("name").let {
                    it.contains("Patch", ignoreCase = true) || it.contains("增量")
                }
                if (!hasPatch && !announced) continue // 纯全量发布不占一个补丁版本
                val version = normalizeVersionFromTag(tag)
                val stamp = patchStamp(version) ?: throw TranslationProtocolException("无法判断补丁日期：$tag")
                expected += version
                if (!hasPatch) continue
                val release = parseApiReleases(repo, obj.toString(), mode)
                if (patches.put(stamp, release) != null) throw TranslationProtocolException("补丁版本重复：$tag")
                pickAssetFromJsonArray(repo, tag, assets, GitHubPackAssetMode.FULL)?.sizeBytes?.let {
                    fullSizes[stamp] = it
                }
            }
            if (htmlFallback || releases.length() < 30) break
            page++
        }
        if (patches.isEmpty()) throw TranslationProtocolException("未找到可用增量，请检查全量汉化包")
        val missing = expected.filterTo(mutableSetOf()) { patchStamp(it) !in patches.keys }
        return IncrementalCatalog(patches.values.toList(), missing, fullSizes[patches.lastKey()])
    }

    private fun publicIncrementalHistory(repo: ParsedGitHubRepoRef): JSONArray {
        fun read(url: String): String {
            val res = transport.execute(MultiSourceHttpRequest(url,
                headers = mapOf("Accept" to "text/html", "Accept-Language" to "en-US", "User-Agent" to USER_AGENT),
                allowRedirect = { _, _ -> false }, readTimeoutMillis = 25_000))
            if (res.statusCode != 200) {
                res.body.close()
                throw TranslationHttpException("无法核实历史附件，请稍后刷新")
            }
            return res.bodyText()
        }
        val result = JSONArray()
        var url = repo.pageUrl
        val visited = mutableSetOf<String>()
        while (visited.add(url)) {
            val html = read(url)
            val sections = html.split("<section id=\"release-").drop(1)
            if (sections.isEmpty() || extractExpandedAssetsFragments(html, repo).size != sections.size) {
                throw TranslationProtocolException("无法核实完整发布列表，请稍后刷新")
            }
            for (section in sections) {
                val block = section.substringBefore("</section>")
                if (Regex(""">\s*(Pre-release|Draft)\s*<""", RegexOption.IGNORE_CASE).containsMatchIn(block)) continue
                val (tag, link) = extractExpandedAssetsFragments(block, repo).single()
                val title = block.substringAfter("<h2 ", "").substringAfter('>').substringBefore("</h2>")
                val assets = JSONArray()
                val body = read(link)
                for (mode in GitHubPackAssetMode.entries) {
                    for (asset in parseExpandedAssetsHtml(body, repo, tag, mode)) {
                        assets.put(JSONObject().put("name", asset.name).put("browser_download_url", asset.url)
                            .put("digest", asset.sha256?.let { "sha256:$it" }))
                    }
                }
                if (assets.length() == 0) throw TranslationProtocolException("无法核实 $tag 的历史附件，请稍后刷新")
                result.put(JSONObject().put("tag_name", tag).put("name", title).put("assets", assets))
            }
            val next = Regex("""<a\b[^>]*(?:rel="next"|class="[^"]*next_page)[^>]*>""").find(html)
            if (next == null) {
                if (sections.size >= 10 && !html.contains("next_page disabled")) break
                return result
            }
            val href = Regex("""href="([^"]+)"""").find(next.value)?.groupValues?.get(1) ?: break
            val nextUrl = URI(url).resolve(href.replace("&amp;", "&"))
            if (nextUrl.toASCIIString().substringBefore('?') != repo.pageUrl ||
                !nextUrl.rawQuery.orEmpty().matches(Regex("""(?:after|page)=[a-zA-Z0-9_.-]+"""))) break
            url = nextUrl.toASCIIString()
        }
        throw TranslationProtocolException("无法确认历史分页完整，请稍后刷新")
    }

    /**
     * 检查目标仓库中匹配指定模式（全量或 `_Patch_` 增量）的最新一条正式 Release。
     */
    fun fetchLatestPackRelease(
        releaseUrl: String,
        mode: GitHubPackAssetMode
    ): GitHubPackReleaseInfo {
        val parsed = parseRepoRef(releaseUrl)
        val apiResponse = runCatching {
            transport.execute(
                MultiSourceHttpRequest(
                    url = parsed.apiUrl,
                    headers = mapOf(
                        "Accept" to "application/vnd.github+json",
                        "User-Agent" to USER_AGENT
                    ),
                    allowRedirect = { _, _ -> false },
                    readTimeoutMillis = 25_000
                )
            )
        }
        val response = apiResponse.getOrNull()
        if (response != null) {
            if (response.statusCode == HttpURLConnection.HTTP_OK) {
                val body = response.bodyText()
                return parseApiReleases(parsed, body, mode)
            }
            response.body.close()
            if (response.statusCode != 403 && response.statusCode != 429) {
                throw TranslationHttpException("GitHub API 返回状态码 ${response.statusCode}")
            }
        }
        // API 限流/失败时回退到同仓库公开 Releases 页面与 expanded_assets 片段。
        return fetchFromPublicReleasePage(parsed, mode)
    }

    /**
     * 安全下载并校验匹配到的 GitHub Release 汉化归档（支持 SHA-256 缓存复用）。
     */
    fun downloadAsset(
        release: GitHubPackReleaseInfo,
        destinationDirectory: Path,
        maxAttempts: Int = 3
    ): DownloadResult {
        val validatedUrl = validateAssetDownloadUrl(
            url = release.assetUrl,
            owner = release.owner,
            repository = release.repository,
            tag = release.tagName,
            assetName = release.assetName
        )
        destinationDirectory.createDirectories()
        val safeFileName = sanitizeDownloadFileName(release.assetName)
        val finalFile = destinationDirectory.resolve(safeFileName)
        TaskReporter.stage(ProgressPhase.Cache)
        if (finalFile.exists() && release.sha256 != null && finalFile.sha256() == release.sha256) {
            return DownloadResult(finalFile, fromCache = true)
        }

        val maxBytes = when (release.mode) {
            GitHubPackAssetMode.FULL -> MAX_FULL_ARCHIVE_BYTES
            GitHubPackAssetMode.INCREMENTAL_PATCH -> MAX_PATCH_ARCHIVE_BYTES
        }
        val tempFile = destinationDirectory.resolve("$safeFileName.part")
        var lastError: Exception? = null
        repeat(maxAttempts) { attempt ->
            try {
                tempFile.deleteIfExists()
                if (attempt == 0) TaskReporter.stage(ProgressPhase.Connect)
                else TaskReporter.stage(ProgressPhase.Retry, "正在重试下载（第 ${attempt + 1} 次）")
                val response = transport.execute(
                    MultiSourceHttpRequest(
                        url = validatedUrl,
                        headers = mapOf(
                            "Accept" to "application/octet-stream",
                            "User-Agent" to USER_AGENT
                        ),
                        allowRedirect = { origin, target ->
                            allowsAssetRedirect(origin, target)
                        },
                        readTimeoutMillis = 180_000
                    )
                )
                if (response.statusCode != HttpURLConnection.HTTP_OK) {
                    response.body.close()
                    throw TranslationHttpException("下载汉化归档失败（HTTP ${response.statusCode}）")
                }
                if (response.contentLength > maxBytes) {
                    response.body.close()
                    throw DownloadValidationException("远端归档体积超出安全限制")
                }
                val (writtenBytes, actualSha256) = copyAndDigest(response, tempFile, maxBytes, release.sizeBytes)
                TaskReporter.stage(ProgressPhase.Verify)
                if (response.contentLength > 0 && writtenBytes != response.contentLength) {
                    throw DownloadValidationException(
                        "归档大小校验失败：期望 ${response.contentLength} 字节，实际 $writtenBytes 字节"
                    )
                }
                if (release.sha256 != null && !actualSha256.equals(release.sha256, ignoreCase = true)) {
                    throw DownloadValidationException("归档 SHA-256 校验不匹配，文件可能已损坏")
                }
                finalFile.deleteIfExists()
                tempFile.moveTo(finalFile)
                return DownloadResult(finalFile, fromCache = false)
            } catch (error: Exception) {
                lastError = error
                tempFile.deleteIfExists()
                if (attempt == maxAttempts - 1) {
                    throw error
                }
            }
        }
        throw lastError ?: DownloadValidationException("下载汉化归档失败")
    }

    internal fun parseApiReleases(
        repo: ParsedGitHubRepoRef,
        jsonText: String,
        mode: GitHubPackAssetMode
    ): GitHubPackReleaseInfo {
        val trimmed = jsonText.trim()
        val objects = buildList {
            if (trimmed.startsWith("[")) {
                val arr = JSONArray(trimmed)
                for (i in 0 until arr.length()) {
                    arr.optJSONObject(i)?.let(::add)
                }
            } else if (trimmed.startsWith("{")) {
                add(JSONObject(trimmed))
            }
        }
        if (objects.isEmpty()) {
            throw TranslationProtocolException("该 GitHub 仓库暂无可用 Release 发布")
        }

        for (releaseObj in objects) {
            if (releaseObj.optBoolean("draft", false)) continue
            if (repo.fixedTag == null && releaseObj.optBoolean("prerelease", false)) continue

            val tag = releaseObj.optString("tag_name").trim()
            if (tag.isEmpty()) continue
            if (repo.fixedTag != null && repo.fixedTag != tag) {
                throw TranslationProtocolException("GitHub API 返回的 Tag 与指定版本不一致")
            }
            val assetsArray = releaseObj.optJSONArray("assets") ?: continue
            val picked = pickAssetFromJsonArray(repo, tag, assetsArray, mode) ?: continue
            val name = releaseObj.optString("name").trim().ifEmpty { tag }
            val rawBody = releaseObj.optString("body")
            val body = if (mode == GitHubPackAssetMode.INCREMENTAL_PATCH) {
                IncrementalReleaseNotes.extract(rawBody).takeIf { it.isNotEmpty() }
                    ?.let { formatReleaseNotesForDisplay(it) }.orEmpty()
            } else {
                formatReleaseNotesForDisplay(rawBody)
            }
            val publishedAt = releaseObj.optString("published_at").trim()
            return GitHubPackReleaseInfo(
                owner = repo.owner,
                repository = repo.repository,
                tagName = tag,
                normalizedVersion = normalizeVersionFromTag(tag),
                releaseName = name,
                releaseNotes = body,
                publishedAt = publishedAt,
                assetName = picked.name,
                assetUrl = picked.url,
                sizeBytes = picked.sizeBytes,
                sha256 = picked.sha256,
                mode = mode
            )
        }

        throw TranslationProtocolException(
            when (mode) {
                GitHubPackAssetMode.INCREMENTAL_PATCH ->
                    "最近发布的 Release 中未找到含 _Patch_ 标识的增量汉化包"
                GitHubPackAssetMode.FULL ->
                    "最近发布的 Release 中未找到可用的全量汉化压缩包（.zip / .7z）"
            }
        )
    }

    private fun pickAssetFromJsonArray(
        repo: ParsedGitHubRepoRef,
        tag: String,
        assets: JSONArray,
        mode: GitHubPackAssetMode
    ): CandidateAsset? {
        val candidates = mutableListOf<CandidateAsset>()
        for (i in 0 until assets.length()) {
            val obj = assets.optJSONObject(i) ?: continue
            val name = obj.optString("name").trim()
            val downloadUrl = obj.optString("browser_download_url").trim()
            if (name.isEmpty() || downloadUrl.isEmpty()) continue
            if (!matchesAssetMode(name, mode)) continue

            val validatedUrl = runCatching {
                validateAssetDownloadUrl(downloadUrl, repo.owner, repo.repository, tag, name)
            }.getOrNull() ?: continue

            val rawDigest = obj.optString("digest").trim()
            val sha256 = if (rawDigest.isEmpty() || rawDigest == "null") {
                null
            } else if (SHA256_DIGEST_REGEX.matches(rawDigest)) {
                rawDigest.removePrefix("sha256:").lowercase()
            } else {
                throw TranslationProtocolException("GitHub Release 资产 SHA-256 格式无效")
            }
            val size = obj.optLong("size", -1L).takeIf { it > 0L }
            candidates += CandidateAsset(name = name, url = validatedUrl, sizeBytes = size, sha256 = sha256)
        }
        return selectBestAsset(candidates, mode)
    }

    private fun fetchFromPublicReleasePage(
        repo: ParsedGitHubRepoRef,
        mode: GitHubPackAssetMode
    ): GitHubPackReleaseInfo {
        val pageRes = transport.execute(
            MultiSourceHttpRequest(
                url = repo.pageUrl,
                headers = mapOf(
                    "Accept" to "text/html",
                    "Accept-Language" to "en-US",
                    "User-Agent" to USER_AGENT
                ),
                allowRedirect = { origin, target -> allowsReleasePageRedirect(origin, target, repo) },
                readTimeoutMillis = 25_000
            )
        )
        if (pageRes.statusCode != HttpURLConnection.HTTP_OK) {
            pageRes.body.close()
            throw TranslationHttpException("无法访问 GitHub Releases 页面（HTTP ${pageRes.statusCode}）")
        }
        val html = pageRes.bodyText(maxBytes = 2 * 1024 * 1024)
        val fragments = extractExpandedAssetsFragments(html, repo).take(MAX_FALLBACK_RELEASES)
        if (fragments.isEmpty()) {
            throw TranslationProtocolException("未能从 GitHub 公开页面解析到 Release 资产列表")
        }

        for ((tag, expandedUrl) in fragments) {
            if (repo.fixedTag != null && repo.fixedTag != tag) continue
            val assetsRes = transport.execute(
                MultiSourceHttpRequest(
                    url = expandedUrl,
                    headers = mapOf(
                        "Accept" to "text/html",
                        "Accept-Language" to "en-US",
                        "User-Agent" to USER_AGENT
                    ),
                    allowRedirect = { _, _ -> false },
                    readTimeoutMillis = 25_000
                )
            )
            if (assetsRes.statusCode != HttpURLConnection.HTTP_OK) {
                assetsRes.body.close()
                continue
            }
            val assetsHtml = assetsRes.bodyText(maxBytes = 512 * 1024)
            val candidates = parseExpandedAssetsHtml(assetsHtml, repo, tag, mode)
            val picked = selectBestAsset(candidates, mode) ?: continue
            return GitHubPackReleaseInfo(
                owner = repo.owner,
                repository = repo.repository,
                tagName = tag,
                normalizedVersion = normalizeVersionFromTag(tag),
                releaseName = tag,
                releaseNotes = "已通过 GitHub 官方发布页回退获取最新汉化包（API 限流期间暂不展示完整更新日志）。",
                publishedAt = "",
                assetName = picked.name,
                assetUrl = picked.url,
                sizeBytes = picked.sizeBytes,
                sha256 = picked.sha256,
                mode = mode
            )
        }

        throw TranslationProtocolException(
            when (mode) {
                GitHubPackAssetMode.INCREMENTAL_PATCH ->
                    "GitHub 公开页面未找到含 _Patch_ 标识的增量汉化包"
                GitHubPackAssetMode.FULL ->
                    "GitHub 公开页面未找到可用的全量汉化压缩包"
            }
        )
    }

    private fun extractExpandedAssetsFragments(
        html: String,
        repo: ParsedGitHubRepoRef
    ): List<Pair<String, String>> {
        val prefix = "/${repo.owner}/${repo.repository}/releases/expanded_assets/"
        val seen = linkedSetOf<String>()
        val result = mutableListOf<Pair<String, String>>()
        for (match in INCLUDE_FRAGMENT_SRC_REGEX.findAll(html)) {
            val rawSrc = match.groupValues[1].replace("&amp;", "&")
            val resolved = runCatching { URI(repo.pageUrl).resolve(rawSrc) }.getOrNull() ?: continue
            if (!resolved.scheme.equals("https", ignoreCase = true) ||
                !resolved.host.equals("github.com", ignoreCase = true) ||
                resolved.rawQuery != null ||
                resolved.rawFragment != null
            ) continue
            val path = resolved.rawPath ?: continue
            if (!path.startsWith(prefix, ignoreCase = true)) continue
            val tag = path.substring(prefix.length)
            if (tag.isEmpty() || tag.contains('/') || !TAG_SEGMENT_REGEX.matches(tag)) continue
            if (seen.add(tag)) {
                result += tag to resolved.toASCIIString()
            }
        }
        return result
    }

    private fun parseExpandedAssetsHtml(
        html: String,
        repo: ParsedGitHubRepoRef,
        tag: String,
        mode: GitHubPackAssetMode
    ): List<CandidateAsset> {
        val candidates = mutableListOf<CandidateAsset>()
        val rows = html.split("<li ")
        for (row in rows.drop(1)) {
            val endLi = row.indexOf("</li>")
            val slice = if (endLi >= 0) row.substring(0, endLi) else row
            val hrefMatch = ASSET_HREF_REGEX.find(slice) ?: continue
            val rawHref = hrefMatch.groupValues[1].replace("&amp;", "&")
            val resolved = runCatching {
                URI("https://github.com").resolve(rawHref).toASCIIString()
            }.getOrNull() ?: continue
            val fileName = resolved.substringAfterLast('/')
            if (!matchesAssetMode(fileName, mode)) continue
            val validatedUrl = runCatching {
                validateAssetDownloadUrl(resolved, repo.owner, repo.repository, tag, fileName)
            }.getOrNull() ?: continue
            val sha = CLIPBOARD_SHA_REGEX.find(slice)?.groupValues?.get(1)?.lowercase()
            candidates += CandidateAsset(name = fileName, url = validatedUrl, sizeBytes = null, sha256 = sha)
        }
        return candidates
    }

    private fun copyAndDigest(
        response: MultiSourceHttpResponse,
        destination: Path,
        maxBytes: Long,
        assetSize: Long?
    ): Pair<Long, String> {
        val expected = response.contentLength.takeIf { it > 0 } ?: assetSize ?: 0L
        TaskReporter.download(0, expected)
        val digest = MessageDigest.getInstance("SHA-256")
        var total = 0L
        response.body.use { input ->
            BufferedOutputStream(destination.outputStream()).use { output ->
                val buffer = ByteArray(64 * 1024)
                while (true) {
                    val read = input.read(buffer)
                    if (read < 0) break
                    total += read
                    if (total > maxBytes) {
                        throw DownloadValidationException("下载内容超出安全体积上限")
                    }
                    output.write(buffer, 0, read)
                    digest.update(buffer, 0, read)
                    TaskReporter.download(total, expected)
                }
            }
        }
        val hex = digest.digest().joinToString("") { "%02x".format(it) }
        return total to hex
    }

    private data class CandidateAsset(
        val name: String,
        val url: String,
        val sizeBytes: Long?,
        val sha256: String?
    )

    private fun selectBestAsset(
        candidates: List<CandidateAsset>,
        mode: GitHubPackAssetMode
    ): CandidateAsset? {
        if (candidates.isEmpty()) return null
        return when (mode) {
            GitHubPackAssetMode.INCREMENTAL_PATCH -> candidates.sortedWith(
                compareByDescending<CandidateAsset> { it.name.endsWith(".zip", ignoreCase = true) }
                    .thenByDescending { it.sizeBytes ?: 0L }
            ).firstOrNull()

            GitHubPackAssetMode.FULL -> candidates.sortedWith(
                compareByDescending<CandidateAsset> {
                    it.name.contains("_PE_", ignoreCase = true) ||
                        it.name.startsWith("LimbusLocalize", ignoreCase = true)
                }
                    .thenByDescending { it.name.endsWith(".zip", ignoreCase = true) }
                    .thenByDescending { it.sizeBytes ?: 0L }
            ).firstOrNull()
        }
    }

    internal data class ParsedGitHubRepoRef(
        val owner: String,
        val repository: String,
        val fixedTag: String? = null,
        val latestOnly: Boolean = false
    ) {
        val apiUrl: String
            get() = "https://api.github.com/repos/$owner/$repository/releases" + when {
                fixedTag != null -> "/tags/$fixedTag"
                latestOnly -> "/latest"
                else -> "?per_page=10"
            }

        val pageUrl: String
            get() = "https://github.com/$owner/$repository/releases" + when {
                fixedTag != null -> "/tag/$fixedTag"
                latestOnly -> "/latest"
                else -> ""
            }
    }

    companion object {
        private const val USER_AGENT = "limbuszhcn-android"
        private const val MAX_FALLBACK_RELEASES = 5
        private const val MAX_FULL_ARCHIVE_BYTES = 256L * 1024L * 1024L
        private const val MAX_PATCH_ARCHIVE_BYTES = 64L * 1024L * 1024L

        private const val KEY_LAST_INCREMENTAL_CHECK_MS = "meowphisto_incremental_last_check_ms"
        private const val INCREMENTAL_CHECK_COOLDOWN_MS = 6L * 60L * 60L * 1000L

        private val SHA256_DIGEST_REGEX = Regex("^sha256:[0-9a-fA-F]{64}$")
        private val TAG_SEGMENT_REGEX = Regex("^[A-Za-z0-9._+-]{1,128}$")
        private val INCLUDE_FRAGMENT_SRC_REGEX = Regex(
            """<include-fragment\b[^>]*\bsrc="([^"]+)"""",
            RegexOption.IGNORE_CASE
        )
        private val ASSET_HREF_REGEX = Regex(
            """href="(/[^"]+/releases/download/[^"]+)"""",
            RegexOption.IGNORE_CASE
        )
        private val CLIPBOARD_SHA_REGEX = Regex(
            """value="sha256:([0-9a-fA-F]{64})"""",
            RegexOption.IGNORE_CASE
        )

        /** 后台自动检查 MEOWPHISTO 增量更新是否已过 6 小时冷却。 */
        fun shouldRunAutoIncrementalCheck(
            preferences: SharedPreferences,
            nowMs: Long = System.currentTimeMillis()
        ): Boolean {
            val last = preferences.getLong(KEY_LAST_INCREMENTAL_CHECK_MS, 0L)
            return last <= 0L || (nowMs - last) >= INCREMENTAL_CHECK_COOLDOWN_MS
        }

        fun markAutoIncrementalCheckCompleted(
            preferences: SharedPreferences,
            nowMs: Long = System.currentTimeMillis()
        ) {
            preferences.edit().putLong(KEY_LAST_INCREMENTAL_CHECK_MS, nowMs).apply()
        }

        /** 判断资产文件名是否符合全量包或 `_Patch_` 增量包规则。 */
        fun matchesAssetMode(fileName: String, mode: GitHubPackAssetMode): Boolean {
            val isArchive = fileName.endsWith(".zip", ignoreCase = true) ||
                fileName.endsWith(".7z", ignoreCase = true)
            if (!isArchive) return false
            val isPatch = fileName.contains("_Patch_", ignoreCase = true)
            return when (mode) {
                GitHubPackAssetMode.INCREMENTAL_PATCH -> isPatch
                GitHubPackAssetMode.FULL -> !isPatch
            }
        }

        /** 从 Release Tag（如 `v2026120301`）提取用于展示和目录命名的版本号。 */
        fun normalizeVersionFromTag(tag: String): String {
            val stripped = tag.trim().removePrefix("v").removePrefix("V")
            val sanitized = stripped.replace(Regex("[^a-zA-Z0-9._-]"), "_").take(64)
            return sanitized.ifBlank { "latest" }
        }

        /** 保留 GitHub Release 的原始 Markdown 结构供 UI 渲染，仅规范化换行与长度上限。 */
        fun formatReleaseNotesForDisplay(rawBody: String?): String {
            if (rawBody.isNullOrBlank()) return "本次发布未附带额外说明。"
            val normalized = rawBody
                .replace("\r\n", "\n")
                .replace('\r', '\n')
                .replace(Regex("\n{3,}"), "\n\n")
                .trim()
            if (normalized.isEmpty()) return "本次发布未附带额外说明。"
            return if (normalized.length > 2400) {
                normalized.take(2400).trimEnd() + "\n..."
            } else {
                normalized
            }
        }

        internal fun parseRepoRef(releaseUrl: String): ParsedGitHubRepoRef {
            val normalized = TranslationSourceStore.normalizeGitHubReleaseUrl(releaseUrl)
            val uri = URI(normalized)
            val parts = uri.rawPath.trim('/').split('/')
            val owner = parts[0]
            val repo = parts[1]
            return when {
                parts.size == 4 && parts[3] == "latest" ->
                    ParsedGitHubRepoRef(owner = owner, repository = repo, latestOnly = true)
                parts.size == 5 && parts[3] == "tag" ->
                    ParsedGitHubRepoRef(owner = owner, repository = repo, fixedTag = parts[4])
                else ->
                    ParsedGitHubRepoRef(owner = owner, repository = repo)
            }
        }

        internal fun validateAssetDownloadUrl(
            url: String,
            owner: String,
            repository: String,
            tag: String,
            assetName: String
        ): String {
            val uri = githubHttpsUri(url)
            if (!uri.host.equals("github.com", ignoreCase = true) ||
                uri.rawQuery != null ||
                uri.rawFragment != null
            ) {
                throw TranslationProtocolException("GitHub 资产下载地址超出官方主机边界")
            }
            val expectedPath = "/$owner/$repository/releases/download/$tag/$assetName"
            val decodedPath = uri.path ?: ""
            if (!uri.rawPath.equals(expectedPath, ignoreCase = true) &&
                !decodedPath.equals(expectedPath, ignoreCase = true)
            ) {
                throw TranslationProtocolException("GitHub 资产路径与目标仓库/版本不匹配")
            }
            return uri.toASCIIString()
        }

        private fun allowsAssetRedirect(originUrl: String, targetUrl: String): Boolean {
            val origin = runCatching { githubHttpsUri(originUrl) }.getOrNull() ?: return false
            val target = runCatching { githubHttpsUri(targetUrl) }.getOrNull() ?: return false
            if (target.rawFragment != null) return false
            val targetHost = target.host.lowercase()
            if (targetHost in setOf(
                    "release-assets.githubusercontent.com",
                    "objects.githubusercontent.com",
                    "github-releases.githubusercontent.com"
                )
            ) {
                return true
            }
            return targetHost == "github.com" && target.rawPath == origin.rawPath && target.rawQuery == null
        }

        private fun allowsReleasePageRedirect(
            originUrl: String,
            targetUrl: String,
            repo: ParsedGitHubRepoRef
        ): Boolean {
            val target = runCatching { githubHttpsUri(targetUrl) }.getOrNull() ?: return false
            if (!target.host.equals("github.com", ignoreCase = true) ||
                target.rawQuery != null ||
                target.rawFragment != null
            ) return false
            val parts = target.rawPath.trim('/').split('/')
            if (parts.size < 3 ||
                !parts[0].equals(repo.owner, ignoreCase = true) ||
                !parts[1].equals(repo.repository, ignoreCase = true) ||
                parts[2] != "releases"
            ) return false
            return parts.size == 3 ||
                (parts.size == 4 && parts[3] == "latest") ||
                (parts.size == 5 && parts[3] in setOf("tag", "expanded_assets") && TAG_SEGMENT_REGEX.matches(parts[4]))
        }

        private fun sanitizeDownloadFileName(raw: String): String =
            raw.replace(Regex("[^a-zA-Z0-9._-]"), "_").ifBlank { "translation_pack.zip" }
    }
}

internal data class MultiSourceHttpRequest(
    val url: String,
    val headers: Map<String, String> = emptyMap(),
    val allowRedirect: (originUrl: String, targetUrl: String) -> Boolean = { _, _ -> false },
    val readTimeoutMillis: Int = 30_000
)

internal data class MultiSourceHttpResponse(
    val statusCode: Int,
    val contentLength: Long,
    val body: java.io.InputStream
) {
    fun bodyText(maxBytes: Int = 2 * 1024 * 1024): String = body.use { input ->
        if (contentLength > maxBytes) {
            throw TranslationProtocolException("GitHub 元数据响应超出大小限制")
        }
        val output = java.io.ByteArrayOutputStream(minOf(maxBytes, 8192))
        val buffer = ByteArray(8192)
        while (true) {
            val count = input.read(buffer)
            if (count < 0) break
            if (output.size() + count > maxBytes) {
                throw TranslationProtocolException("GitHub 元数据响应超出大小限制")
            }
            output.write(buffer, 0, count)
        }
        String(output.toByteArray(), Charsets.UTF_8)
    }
}

internal interface MultiSourceHttpTransport {
    fun execute(request: MultiSourceHttpRequest): MultiSourceHttpResponse
}

internal class DefaultMultiSourceHttpTransport(
    private val connectTimeoutMillis: Int = 15_000
) : MultiSourceHttpTransport {
    override fun execute(request: MultiSourceHttpRequest): MultiSourceHttpResponse {
        val initial = githubHttpsUri(request.url)
        if (initial.host.lowercase() !in setOf("github.com", "api.github.com")) {
            throw TranslationProtocolException("仅允许访问公开的 GitHub 主机")
        }
        var currentUrl = request.url
        for (redirectCount in 0..5) {
            val connection = (URL(currentUrl).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = false
                requestMethod = "GET"
                connectTimeout = connectTimeoutMillis
                readTimeout = request.readTimeoutMillis
                request.headers.forEach { (k, v) -> setRequestProperty(k, v) }
            }
            try {
                val status = connection.responseCode
                if (status in setOf(301, 302, 303, 307, 308)) {
                    val location = connection.getHeaderField("Location")
                        ?: throw TranslationProtocolException("GitHub 重定向缺少 Location 头")
                    val target = URI(currentUrl).resolve(location).toString()
                    if (redirectCount == 5 || !request.allowRedirect(request.url, target)) {
                        throw TranslationProtocolException("GitHub 重定向超出安全边界")
                    }
                    connection.disconnect()
                    currentUrl = target
                    continue
                }
                val stream = if (status in 200..299) connection.inputStream else connection.errorStream
                val owned = object : FilterInputStream(stream ?: ByteArray(0).inputStream()) {
                    override fun close() {
                        try {
                            super.close()
                        } finally {
                            connection.disconnect()
                        }
                    }
                }
                return MultiSourceHttpResponse(status, connection.contentLengthLong, owned)
            } catch (error: Exception) {
                connection.disconnect()
                throw error
            }
        }
        throw TranslationProtocolException("GitHub 重定向次数过多")
    }
}
