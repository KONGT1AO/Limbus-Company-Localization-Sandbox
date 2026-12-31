package com.example.limbuszhcn.update

import com.example.limbuszhcn.ProgressPhase
import com.example.limbuszhcn.TaskProgress
import com.example.limbuszhcn.TaskReporter
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.ByteArrayOutputStream
import java.io.File
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

class IncrementalHistoryTest {
    @get:Rule val tmp = TemporaryFolder()
    private val root by lazy { tmp.root.toPath().resolve("cache") }
    private val importer by lazy { GeminiLangPackImporter(root) }
    private val a = "2026122401"
    private val b = "2026123102"
    private val origin = "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/download"
    private val files = mutableMapOf<String, ByteArray>()
    private val requests = mutableListOf<String>()

    private fun pack(version: String, vararg tables: String): ByteArray {
        val output = ByteArrayOutputStream()
        ZipOutputStream(output).use { zip ->
            for (path in tables.toList() + "Info/version") {
                zip.putNextEntry(ZipEntry("Pack/$path.json"))
                zip.write("""{"version":$version}""".toByteArray())
                zip.closeEntry()
            }
        }
        return output.toByteArray()
    }

    private fun base(version: String = "20261220"): Path {
        val archive = tmp.newFile("base$version.zip").apply { writeBytes(pack(version, "Original", "Text")) }
        return importer.importFromArchiveFile(archive, sourceLabel = "零协会汉化",
            allowIncrementalAutoMerge = false).extraction.outputDirectory
    }

    private fun release(version: String, data: ByteArray = pack(version, "Text")): JSONObject {
        val file = "MEOWPHISTO_Patch_v$version.zip"
        files[file] = data
        val sha = MessageDigest.getInstance("SHA-256").digest(data).joinToString("") { "%02x".format(it) }
        val asset = JSONObject().put("name", file).put("browser_download_url", "$origin/v$version/$file")
            .put("size", data.size).put("digest", "sha256:$sha")
        return JSONObject().put("tag_name", "v$version").put("assets", JSONArray().put(asset))
    }

    private fun client(vararg pages: JSONArray) = MultiSourceGitHubClient(object : MultiSourceHttpTransport {
        override fun execute(request: MultiSourceHttpRequest): MultiSourceHttpResponse {
            val url = request.url
            val bytes = if (url.contains("api.github.com")) {
                pages[url.substringAfterLast("page=").toInt() - 1].toString().toByteArray()
            } else files.getValue(url.substringAfterLast('/').also { requests.add(it) })
            return MultiSourceHttpResponse(200, bytes.size.toLong(), bytes.inputStream())
        }
    })

    private fun two() = client(JSONArray().put(release(b)).put(release(a, pack(a, "Text", "OnlyA"))))
    private fun text(dir: Path, table: String) = dir.resolve("files/en/EN_$table.json").toFile().readText()

    @Test fun ordersAcrossPagesAndSkipsFullDraftAndPrerelease() {
        val page = JSONArray().put(release(b))
        repeat(27) { page.put(JSONObject().put("draft", true)) }
        page.put(JSONObject().put("prerelease", true))
        page.put(JSONObject().put("tag_name", "v2026122001").put("name", "Full PE").put("assets", JSONArray()))
        val catalog = client(page, JSONArray().put(release(a))).fetchIncrementalCatalog()
        assertEquals(listOf(a, b), catalog.patches.map { it.normalizedVersion })
        fun pending(v: String) = catalog.plan(IncrementalHistory(v, "其他来源"), v).pending.size
        assertEquals(2, pending("20261224"))
        assertEquals(1, pending("20261225"))
        assertEquals(1, pending("v2026123101"))
        assertEquals(0, pending("2026123102"))
        assertEquals(0, pending("20270101"))
        assertNull(patchStamp("2026023101"))
    }

    @Test fun catchesUpOnceWithCrossSourceHistoryProgressAndNewestFileWinning() {
        val client = two()
        val catalog = client.fetchIncrementalCatalog()
        val dir = base()
        val events = mutableListOf<TaskProgress>()
        val result = TaskReporter.observe({ events.add(it) }) { importer.catchUp(dir, catalog, client) }
        assertEquals(b, result.version)
        val target = result.extraction.outputDirectory
        assertTrue(text(target, "Text").contains(b))
        assertTrue(text(target, "OnlyA").contains(a))
        assertTrue(text(target, "Original").contains("20261220"))
        val history = IncrementalHistory.read(target, b, "")
        assertEquals("20261220", history.baseVersion)
        assertEquals("零协会汉化", history.baseSource)
        assertEquals(catalog.patches.map { it.sha256 }, history.applied.map { it.sha256 })
        assertFalse(catalog.plan(history, b).canApply)
        assertEquals(2, requests.size)
        assertEquals(b, root.resolve("pinned_patch.name").toFile().readText())
        assertFalse(Files.exists(dir))
        for (phase in listOf(ProgressPhase.Download, ProgressPhase.Merge)) {
            val steps = events.filter { it.phase == phase }
            assertTrue(steps.any { it.stage.contains("2/2") })
            assertTrue(steps.mapNotNull { it.fraction }.zipWithNext().all { (x, y) -> x <= y })
            assertEquals(1f, steps.last().fraction)
        }
    }

    @Test fun manualGapReplaysNewerOverlayEvenWhenVersionAlreadyLatest() {
        val client = two()
        val catalog = client.fetchIncrementalCatalog()
        base()
        val file = tmp.newFile(catalog.latest.assetName).apply { writeBytes(files.getValue(name)) }
        val dir = importer.importFromArchiveFile(file).extraction.outputDirectory
        val history = IncrementalHistory.read(dir, b, "")
        assertEquals(1, history.applied.size)
        assertEquals(2, catalog.plan(history, b).pending.size)
        importer.catchUp(dir, catalog, client)
        assertTrue(text(dir, "Text").contains(b))
        assertTrue(text(dir, "OnlyA").contains(a))
        assertFalse(catalog.plan(IncrementalHistory.read(dir, b, ""), b).canApply)
    }

    @Test fun refusesMissingExpectedPatchButSkipsGapsOlderThanFullBase() {
        val missing = JSONObject().put("tag_name", "v$a").put("name", "Full & Patch").put("assets", JSONArray())
        val catalog = client(JSONArray().put(release(b)).put(missing)).fetchIncrementalCatalog(setOf("2026121001"))
        assertEquals(setOf(a, "2026121001"), catalog.missing)
        assertTrue(catalog.plan(IncrementalHistory("20261220", ""), "20261220").blocked)
        assertTrue(catalog.plan(IncrementalHistory("20261225", ""), "20261225").canApply)
    }

    @Test fun badLaterVersionDoesNotPublishPartialChanges() {
        val dir = base()
        val client = client(JSONArray().put(release(a)).put(release(b, pack("2026123101", "Text"))))
        val failure = runCatching { importer.catchUp(dir, client.fetchIncrementalCatalog(), client) }.exceptionOrNull()
        assertTrue(failure?.message.orEmpty().contains("版本"))
        assertTrue(text(dir, "Text").contains("20261220"))
        assertTrue(IncrementalHistory.read(dir, "20261220", "").applied.isEmpty())
        assertEquals("20261220", root.resolve("pinned_patch.name").toFile().readText())
        assertFalse(Files.exists(root.resolve("incremental-staging")))
        assertFalse(Files.exists(root.resolve("patch-cache/$a")))
    }

    @Test fun failedDownloadKeepsBaseAndRetryUsesVerifiedCache() {
        val dir = base()
        val client = two()
        val catalog = client.fetchIncrementalCatalog()
        val name = catalog.latest.assetName
        val data = files.getValue(name)
        files[name] = ByteArray(data.size)
        assertTrue(runCatching { importer.catchUp(dir, catalog, client) }.exceptionOrNull() is DownloadValidationException)
        assertTrue(text(dir, "Text").contains("20261220"))
        files[name] = data
        assertEquals(b, importer.catchUp(dir, catalog, client).version)
        assertEquals(1, requests.count { it.contains(a) })
    }

    @Test fun recoversInterruptedSameVersionRename() {
        val dir = base(b)
        Files.write(root.resolve("incremental-commit"), listOf(b, b))
        Files.move(dir, root.resolve("incremental-previous"))
        IncrementalCommit.recover(root)
        assertTrue(text(dir, "Text").contains(b))
        assertFalse(Files.exists(root.resolve("incremental-commit")))
    }

    /** Optional offline integration fixture: the archived public December releases and API response. */
    @Test fun rateLimitFallbackFindsSameArchivedDigests() {
        val fixture = System.getenv("LIMBUS_DECEMBER_FIXTURE")
        org.junit.Assume.assumeNotNull(fixture)
        val folder = File(requireNotNull(fixture))
        val api = client(JSONArray(folder.resolve("releases.json").readText())).fetchIncrementalCatalog()
        val html = MultiSourceGitHubClient(object : MultiSourceHttpTransport {
            override fun execute(request: MultiSourceHttpRequest): MultiSourceHttpResponse {
                if (request.url.startsWith("https://api.")) {
                    return MultiSourceHttpResponse(403, 0L, ByteArray(0).inputStream())
                }
                val key = if (request.url.endsWith("/releases")) "list" else request.url.substringAfterLast('/')
                val file = folder.resolve("$key.html")
                return MultiSourceHttpResponse(200, file.length(), file.inputStream())
            }
        }).fetchIncrementalCatalog()
        assertEquals(api.patches.map { it.assetUrl to it.sha256 }, html.patches.map { it.assetUrl to it.sha256 })
    }

    @Test fun decemberReleaseArchiveCatchUp() {
        val fixture = System.getenv("LIMBUS_DECEMBER_FIXTURE")
        org.junit.Assume.assumeNotNull(fixture)
        val folder = File(requireNotNull(fixture))
        val client = client(JSONArray(folder.resolve("releases.json").readText()))
        val catalog = client.fetchIncrementalCatalog()
        assertEquals(5, catalog.patches.size)
        for (release in catalog.patches) {
            files[release.assetName] = folder.resolve(release.assetName).readBytes()
        }
        val archive = folder.resolve("MEOWPHISTO_zh-CN_Full_PE_v2026122001.zip")
        val dir = importer.importFromArchiveFile(archive, allowIncrementalAutoMerge = false).extraction.outputDirectory
        val result = importer.catchUp(dir, catalog, client)
        assertEquals(2, requests.size)
        assertEquals(52, result.mergedJsonCount)
        assertEquals(listOf(a, b), IncrementalHistory.read(result.extraction.outputDirectory, b, "").applied.map { it.version })
        assertTrue(text(result.extraction.outputDirectory, "MirrorDungeonRentalName").contains("充能"))
        requests.clear()
        val other = base("20261201")
        val crossClient = GeminiLangPackImporter(root)
        // An independent source with the same target version must not overwrite a different cached pack.
        val conflict = runCatching { crossClient.catchUp(other, catalog, client) }.exceptionOrNull()
        assertTrue(conflict?.message.orEmpty().contains("同版本"))
        assertTrue(requests.isEmpty())
        assertTrue(Files.exists(other))
        assertTrue(Files.exists(result.extraction.outputDirectory))
        val second = GeminiLangPackImporter(tmp.newFolder("isolated").toPath())
        val thirdParty = tmp.newFile("other.zip").apply { writeBytes(pack("20261201", "Original")) }
        val earlier = second.importFromArchiveFile(thirdParty, sourceLabel = "零协会汉化")
        val all = second.catchUp(earlier.extraction.outputDirectory, catalog, client)
        assertEquals(5, requests.size)
        assertEquals(151, all.mergedJsonCount)
        assertEquals(b, all.version)
    }

    @Test fun legacyStampIsOnlyAKnownStartingPoint() {
        val dir = base(a)
        Files.delete(dir.resolve("incremental-history.json"))
        val history = IncrementalHistory.read(dir, a, "MEOWPHISTO 增量补丁 (v$a)")
        val plan = two().fetchIncrementalCatalog().plan(history, a)
        assertTrue(history.incomplete)
        assertTrue(plan.description.contains("不完整"))
        assertEquals(listOf(b), plan.pending.map { it.normalizedVersion })
    }
}
