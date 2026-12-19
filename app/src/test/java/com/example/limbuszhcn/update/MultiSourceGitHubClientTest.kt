package com.example.limbuszhcn.update

import com.example.limbuszhcn.TaskProgress
import com.example.limbuszhcn.TaskReporter

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.ByteArrayInputStream
import java.security.MessageDigest

class MultiSourceGitHubClientTest {

    @get:Rule
    val tempFolder = TemporaryFolder()

    private class FakeTransport(
        private val responder: (MultiSourceHttpRequest) -> MultiSourceHttpResponse
    ) : MultiSourceHttpTransport {
        val requestedUrls = mutableListOf<String>()
        override fun execute(request: MultiSourceHttpRequest): MultiSourceHttpResponse {
            requestedUrls += request.url
            return responder(request)
        }
    }

    @Test
    fun `separates full and _Patch_ incremental assets in MEOWPHISTO releases and falls back across releases`() {
        val patchSha = "a".repeat(64)
        val fullSha = "b".repeat(64)
        val apiJson = """
            [
              {
                "tag_name": "v2026120801",
                "name": "v2026120801 - 增量补丁包 (Patch)",
                "draft": false,
                "prerelease": false,
                "published_at": "2026-12-08T06:00:00Z",
                "body": "> [!IMPORTANT]\n> 仅包含本周新增剧情\n### 本次更新\n- **新增惜春复刻剧情**",
                "assets": [
                  {
                    "name": "MEOWPHISTO_zh-CN_Patch_v2026120801.zip",
                    "size": 81920,
                    "digest": "sha256:$patchSha",
                    "browser_download_url": "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/v2026120801/MEOWPHISTO_zh-CN_Patch_v2026120801.zip"
                  }
                ]
              },
              {
                "tag_name": "v2026120617",
                "name": "v2026120617 - 完整全量包",
                "draft": false,
                "prerelease": false,
                "published_at": "2026-12-06T10:00:00Z",
                "body": "完整全量包说明",
                "assets": [
                  {
                    "name": "MEOWPHISTO_zh-CN_Patch_v2026120617.zip",
                    "size": 70000,
                    "digest": "sha256:${"c".repeat(64)}",
                    "browser_download_url": "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/v2026120617/MEOWPHISTO_zh-CN_Patch_v2026120617.zip"
                  },
                  {
                    "name": "MEOWPHISTO_zh-CN_PE_v2026120617.zip",
                    "size": 6136453,
                    "digest": "sha256:$fullSha",
                    "browser_download_url": "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/v2026120617/MEOWPHISTO_zh-CN_PE_v2026120617.zip"
                  }
                ]
              }
            ]
        """.trimIndent()

        val client = MultiSourceGitHubClient(FakeTransport {
            MultiSourceHttpResponse(200, apiJson.toByteArray().size.toLong(), ByteArrayInputStream(apiJson.toByteArray()))
        })

        // 增量模式只命中 _Patch_ 资产并保留原始 Markdown 供 UI 渲染
        val patchRelease = client.fetchLatestPackRelease(
            TranslationSourceStore.MEOWPHISTO_RELEASES_URL,
            GitHubPackAssetMode.INCREMENTAL_PATCH
        )
        assertEquals("v2026120801", patchRelease.tagName)
        assertEquals("2026120801", patchRelease.normalizedVersion)
        assertEquals("MEOWPHISTO_zh-CN_Patch_v2026120801.zip", patchRelease.assetName)
        assertEquals(patchSha, patchRelease.sha256)
        assertTrue(patchRelease.releaseNotes.contains("新增惜春复刻剧情"))
        assertTrue(patchRelease.releaseNotes.contains("### 本次更新"))

        // 全量模式自动跳过仅含增量包的最新一条，回溯找到包含全量包的 Release 并排除 _Patch_
        val fullRelease = client.fetchLatestPackRelease(
            TranslationSourceStore.MEOWPHISTO_RELEASES_URL,
            GitHubPackAssetMode.FULL
        )
        assertEquals("v2026120617", fullRelease.tagName)
        assertEquals("MEOWPHISTO_zh-CN_PE_v2026120617.zip", fullRelease.assetName)
        assertEquals(fullSha, fullRelease.sha256)
    }

    @Test
    fun `falls back to public release page HTML on API 403 and verifies downloaded SHA-256`() {
        val payload = "simulated patch zip bytes".toByteArray(Charsets.UTF_8)
        val expectedSha = MessageDigest.getInstance("SHA-256")
            .digest(payload)
            .joinToString("") { "%02x".format(it) }

        val releasesHtml = """
            <html><body>
              <include-fragment src="/KONGT1AO/MEOWPHISTO-zh-CN/releases/expanded_assets/v2026120301"></include-fragment>
            </body></html>
        """.trimIndent()
        val expandedHtml = """
            <ul>
              <li class="Box-row">
                <a href="/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/v2026120301/MEOWPHISTO_zh-CN_PE_v2026120301.zip">full</a>
                <clipboard-copy value="sha256:${"d".repeat(64)}"></clipboard-copy>
              </li>
              <li class="Box-row">
                <a href="/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/v2026120301/MEOWPHISTO_zh-CN_Patch_v2026120301.zip">patch</a>
                <clipboard-copy value="sha256:$expectedSha"></clipboard-copy>
              </li>
            </ul>
        """.trimIndent()

        val client = MultiSourceGitHubClient(FakeTransport { req ->
            when {
                req.url.startsWith("https://api.github.com/") ->
                    MultiSourceHttpResponse(403, 0, ByteArrayInputStream(ByteArray(0)))
                req.url == "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases" ->
                    MultiSourceHttpResponse(200, releasesHtml.toByteArray().size.toLong(), ByteArrayInputStream(releasesHtml.toByteArray()))
                req.url == "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/expanded_assets/v2026120301" ->
                    MultiSourceHttpResponse(200, expandedHtml.toByteArray().size.toLong(), ByteArrayInputStream(expandedHtml.toByteArray()))
                req.url.endsWith("MEOWPHISTO_zh-CN_Patch_v2026120301.zip") ->
                    MultiSourceHttpResponse(200, payload.size.toLong(), ByteArrayInputStream(payload))
                else -> error("Unexpected url: ${req.url}")
            }
        })

        val release = client.fetchLatestPackRelease(
            TranslationSourceStore.MEOWPHISTO_RELEASES_URL,
            GitHubPackAssetMode.INCREMENTAL_PATCH
        )
        assertEquals("MEOWPHISTO_zh-CN_Patch_v2026120301.zip", release.assetName)
        assertEquals(expectedSha, release.sha256)

        val dlDir = tempFolder.newFolder("downloads").toPath()
        val events = mutableListOf<TaskProgress>()
        val firstDownload = TaskReporter.observe({ events.add(it) }) {
            client.downloadAsset(release, dlDir)
        }
        assertEquals(payload.size.toLong(), events.last { it.unit == "B" }.completed)
        assertEquals(1f, events.last { it.unit == "B" }.fraction)
        assertEquals("正在校验下载文件", events.last().stage)
        assertFalse(firstDownload.fromCache)
        events.clear()
        val cachedDownload = TaskReporter.observe({ events.add(it) }) {
            client.downloadAsset(release, dlDir)
        }
        assertFalse(events.any { it.unit == "B" })
        assertTrue(cachedDownload.fromCache)
    }
}
