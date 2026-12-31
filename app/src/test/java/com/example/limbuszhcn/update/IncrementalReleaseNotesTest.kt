package com.example.limbuszhcn.update

import java.io.File
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class IncrementalReleaseNotesTest {
    private val client = MultiSourceGitHubClient()
    private val repo = MultiSourceGitHubClient.parseRepoRef(TranslationSourceStore.MEOWPHISTO_RELEASES_URL)

    private fun release(body: String, tag: String = "v2026123102",
                        mode: GitHubPackAssetMode = GitHubPackAssetMode.INCREMENTAL_PATCH): GitHubPackReleaseInfo {
        val name = if (mode == GitHubPackAssetMode.FULL) "Pack_Full_PE_$tag.zip" else "Pack_Patch_$tag.zip"
        val url = "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN/releases/download/$tag/$name"
        val asset = JSONObject().put("browser_download_url", url).put("name", name).put("size", 1000)
        val obj = JSONObject().put("tag_name", tag).put("body", body).put("assets", JSONArray().put(asset))
        return client.parseApiReleases(repo, obj.toString(), mode)
    }

    @Test fun selectsGameSectionsBeforeTruncatingAndKeepsDownloadFields() {
        val intro = "> [!IMPORTANT]\r\n> 安装教程\r\n".repeat(180)
        val parsed = release(intro + """
            ### 本次官方资源更新新增内容（1 全新文件）
            - **异想体图鉴**：新增 `Table.json`（5 条：编号及排序）
            ### 官方存量机制与文案同步
            - `Combat.json`（3 条）：碎片消耗调整；精英怪保护机制。
            ### 全量包同步包含的近期存量精修
            - 重新翻译剧情
            ### 2026-12-30 全量包原地覆盖更新
            - 全库翻新
        """.trimIndent())
        assertEquals("### 本次新增内容\n- 异想体图鉴：编号及排序\n\n### 机制与文案修订\n- 碎片消耗调整\n- 精英怪保护机制。", parsed.releaseNotes)
        assertEquals("Pack_Patch_v2026123102.zip", parsed.assetName)
        assertEquals(1000L, parsed.sizeBytes)
    }

    @Test fun oldHeadingNestedChangesAndUnknownSection() {
        val notes = release("""
            > [!IMPORTANT]
            > 请按需下载
            ### 本次更新内容（v2026120301）
            - **新增 UI 皮肤**：图式构筑
              - 通行证 40 级
            - **存量机制同步**：下限降至 `-15`
            ### 安装方式
            - 解压至游戏目录
        """.trimIndent()).releaseNotes
        assertEquals("### 本次更新内容\n- 新增 UI 皮肤：图式构筑\n- 通行证 40 级\n- 存量机制同步：下限降至 `-15`", notes)
    }

    @Test fun fullPackNotesAreUnchangedAndUnrecognizedPatchTextIsNotDumped() {
        val body = "> 安装教程\n### 全量包重译\n- 章节精修"
        assertEquals(body, release(body, mode = GitHubPackAssetMode.FULL).releaseNotes)
        assertEquals("", release(body).releaseNotes)
        assertEquals("", release("").releaseNotes)
    }

    @Test fun groupOnlyPendingReleasesAndAvoidRepeatingTheSingleVersion() {
        val a = release("### 本次更新\n- 已安装", "v2026120301")
        val b = release("### 本次更新\n- 圣诞活动", "v2026122401")
        val c = release("### 本次新增内容\n- 图鉴")
        val all = IncrementalCatalog(listOf(a, b, c))
        val pending = all.plan(IncrementalHistory("20261220", "零协会"), "20261220").pending
        val shown = IncrementalReleaseNotes.forCard(c, pending)
        assertFalse(shown.contains("已安装"))
        assertEquals("## v2026122401\n${b.releaseNotes}\n\n## v2026123102\n${c.releaseNotes}", shown)
        assertEquals(c.releaseNotes, IncrementalReleaseNotes.forCard(c, listOf(c)))
        assertEquals(c.releaseNotes, IncrementalReleaseNotes.forCard(c, emptyList()))
    }

    @Test fun quotedColonsSubjectsAndEmptyFileListsSurviveCompaction() {
        val text = release("""
            ### 本次新增内容
            - **新 E.G.O「特别节目：圣诞节的劳动 堂吉诃德」(`20311`)**：${"详细条目".repeat(25)}
            - **新增皮肤**：通行证皮肤（`Skin.json`、`Select.json`）
            ### 机制与文案修订
            - `Skills.json`（`#148803` 大脑鞣制）：目标限制调整。
        """.trimIndent()).releaseNotes
        assertTrue(text.contains("新 E.G.O「特别节目：圣诞节的劳动 堂吉诃德」"))
        assertTrue(text.contains("大脑鞣制：目标限制调整"))
        assertFalse(text.contains("（、）"))
        assertFalse(text.contains(".json"))
    }

    @Test fun optionalDecemberReleaseBodies() {
        val location = System.getenv("LIMBUS_NOTES_FIXTURE")
        org.junit.Assume.assumeNotNull(location)
        val dir = File(requireNotNull(location))
        val expected = mapOf(
            "v2026120301" to listOf("红派", "理智下限"),
            "v2026121001" to listOf("污血泣泪", "存量机制"),
            "v2026121701" to listOf("醉手夜客", "但丁笔记"),
            "v2026122401" to listOf("帕莱特", "攻击目标", "特别节目：圣诞节的劳动 堂吉诃德」", "大脑鞣制"),
            "v2026123102" to listOf("图鉴", "充能，震颤", "精英怪反伤", "因人格费用而异")
        )
        expected.forEach { (tag, words) ->
            val body = dir.resolve("$tag.md").readText()
            val shown = release(body, tag).releaseNotes
            println("$tag ${body.length} -> ${shown.length}\n$shown")
            assertTrue(tag, words.all { shown.contains(it) })
            assertFalse(tag, listOf("IMPORTANT", "全量包", "重译", "精修", "安装", ".json", ".zip", "（、）", "：（", tag)
                .any { shown.contains(it) })
        }
    }
}
