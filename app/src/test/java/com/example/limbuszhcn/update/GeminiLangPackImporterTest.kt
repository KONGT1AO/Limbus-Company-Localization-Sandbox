package com.example.limbuszhcn.update

import com.example.limbuszhcn.TaskProgress
import com.example.limbuszhcn.TaskReporter

import com.example.limbuszhcn.container.ContainerPatchInstaller
import com.example.limbuszhcn.container.ContainerWorkspaceStorage
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.FileOutputStream
import java.nio.file.Files
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import kotlin.io.path.isRegularFile

class GeminiLangPackImporterTest {

    @get:Rule
    val tempFolder = TemporaryFolder()

    @Test
    fun `imports GEMINI_zh-CN zip with custom font and pairs case-insensitive Japanese sources`() {
        val root = tempFolder.newFolder("workspace").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val localizeRoot = root.resolve("Localize")

        // 构造带外层目录包裹、自定义 TTF 字体、大小写差异文件名与顺序对话的 GEMINI_zh-CN.zip
        val zipFile = root.resolve("GEMINI_zh-CN_v2026101501.zip").toFile()
        ZipOutputStream(FileOutputStream(zipFile)).use { zos ->
            fun addText(entryName: String, content: String) {
                zos.putNextEntry(ZipEntry(entryName))
                zos.write(content.toByteArray(Charsets.UTF_8))
                zos.closeEntry()
            }
            addText(
                "GEMINI_zh-CN/Info/version.json",
                """{"version": 2026101501, "notice": "MD8 本地化测试公告"}"""
            )
            // 超过 100 KB 的模拟 TTF 字节流
            zos.putNextEntry(ZipEntry("GEMINI_zh-CN/Font/Context/ChineseFont.ttf"))
            zos.write(ByteArray(128 * 1024) { 0x42 })
            zos.closeEntry()

            // 注意小写 q: Donquixote
            addText(
                "GEMINI_zh-CN/PersonalityVoiceDlg/Voice_Donquixote_LCB_10301.json",
                """{"dataList":[{"id":"battle_win_1","desc":"胜利语音","dlg":"吾乃堂吉诃德！"}]}"""
            )
            // 无 id 顺序对话
            addText(
                "GEMINI_zh-CN/StoryData/S901B.json",
                """{"dataList":[{"model":"단테","content":"滴答……滴答……"},{"model":"파우스트","content":"浮士德明白。"}]}"""
            )
        }

        val importer = GeminiLangPackImporter(cacheRoot)
        val result = importer.importFromArchiveFile(zipFile)

        assertEquals("2026101501", result.version)
        assertEquals("MD8 本地化测试公告", result.notice)
        assertTrue(result.customFontInstalled)
        assertTrue(cacheRoot.resolve("runtime-font/CustomChineseFont.ttf").isRegularFile())
        assertEquals(2, result.extraction.manifest.extractedFileCount)

        // 模拟容器首次启动前尚未下载日文资源
        val storage = ContainerWorkspaceStorage(localizeRoot)
        val installer = ContainerPatchInstaller(cacheRoot, storage)
        val initialSummary = installer.activateRedirect(result.extraction.outputDirectory, result.extraction.manifest)
        assertFalse(initialSummary.indexActivated)
        assertEquals(0, initialSummary.availableSourceFiles)
        assertEquals("2026101501", installer.latestCachedPatchMetadata()?.version)

        // 模拟进入游戏后下载完成日文资源（注意官方文件名为大写 Q: DonQuixote）
        val jpVoice = localizeRoot.resolve("jp/PersonalityVoiceDlg/JP_Voice_DonQuixote_LCB_10301.json")
        Files.createDirectories(jpVoice.parent)
        Files.write(
            jpVoice,
            """{"dataList":[{"id":"battle_win_1","desc":"勝利ボイス","dlg":"我が名はドンキホーテなり！"}]}""".toByteArray(Charsets.UTF_8)
        )
        val jpStory = localizeRoot.resolve("jp/StoryData/JP_S901B.json")
        Files.createDirectories(jpStory.parent)
        Files.write(
            jpStory,
            """{"dataList":[{"model":"단테","content":"カチッ……カチッ……"},{"model":"파우스트","content":"ファウストは理解しています。"}]}""".toByteArray(Charsets.UTF_8)
        )

        // 第二次点击启动前应自动检测到日文资源已就绪并触发重编
        assertTrue(installer.shouldRecompileForCurrentResources())
        val activatedSummary = installer.refreshActiveRedirects()
        assertTrue(activatedSummary.indexActivated)
        assertEquals(2, activatedSummary.availableSourceFiles)
        assertFalse(installer.shouldRecompileForCurrentResources())

        // 模拟周四游戏内热更新增日文文件，应再次触发自动重编检测
        val jpNew = localizeRoot.resolve("jp/JP_NewEvent.json")
        Files.write(jpNew, """{"dataList":[{"id":1,"content":"新規イベント"}]}""".toByteArray(Charsets.UTF_8))
        assertTrue(installer.shouldRecompileForCurrentResources())
    }

    @Test
    fun `switching active pack pins user choice and does not get reverted by older higher version patch`() {
        val root = tempFolder.newFolder("workspace_multi").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val localizeRoot = root.resolve("Localize")

        // 1. 准备官方日文资源
        val jpSkill = localizeRoot.resolve("jp/JP_Skills.json")
        Files.createDirectories(jpSkill.parent)
        Files.write(jpSkill, """{"dataList":[{"id":101,"name":"日文技能"}]}""".toByteArray(Charsets.UTF_8))

        val storage = ContainerWorkspaceStorage(localizeRoot)
        val installer = ContainerPatchInstaller(cacheRoot, storage)
        val importer = GeminiLangPackImporter(cacheRoot)

        // 2. 先导入高版本号的旧包（v2026110101）
        val highZip = root.resolve("OldHighVersion.zip").toFile()
        ZipOutputStream(FileOutputStream(highZip)).use { zos ->
            zos.putNextEntry(ZipEntry("Info/version.json"))
            zos.write("""{"version": 2026110101}""".toByteArray(Charsets.UTF_8))
            zos.closeEntry()
            zos.putNextEntry(ZipEntry("Skills.json"))
            zos.write("""{"dataList":[{"id":101,"name":"高版本旧译文"}]}""".toByteArray(Charsets.UTF_8))
            zos.closeEntry()
        }
        val highResult = importer.importFromArchiveFile(highZip, sourceLabel = "旧高版本")
        val highSummary = installer.activateRedirect(highResult.extraction.outputDirectory, highResult.extraction.manifest)
        assertTrue(highSummary.indexActivated)
        assertEquals("2026110101", installer.activeInstallSummary()?.version)

        // 3. 用户手动导入较低版本号的新包（零协会 2026103002）
        val llcZip = root.resolve("LimbusLocalize_2026103002.zip").toFile()
        ZipOutputStream(FileOutputStream(llcZip)).use { zos ->
            zos.putNextEntry(ZipEntry("LimbusCompany_Data/Lang/LLC_zh-CN/Info/version.json"))
            zos.write("""{"version": 2026103002}""".toByteArray(Charsets.UTF_8))
            zos.closeEntry()
            zos.putNextEntry(ZipEntry("LimbusCompany_Data/Lang/LLC_zh-CN/Skills.json"))
            zos.write("""{"dataList":[{"id":101,"name":"零协会新译文"}]}""".toByteArray(Charsets.UTF_8))
            zos.closeEntry()
        }
        val llcResult = importer.importFromArchiveFile(llcZip, sourceLabel = "零协会")
        val llcSummary = installer.activateRedirect(llcResult.extraction.outputDirectory, llcResult.extraction.manifest)
        assertTrue(llcSummary.indexActivated)

        // 验证当前生效版本已被切换并锁定为零协会 2026103002
        assertEquals("2026103002", installer.activeInstallSummary()?.version)
        assertEquals("2026103002", installer.pinnedPatchVersion())

        // 启动游戏前的重编检查：绝对不能因为 patch-cache 中存在数值更大的 2026110101 就反冲触发重编！
        assertFalse(installer.shouldRecompileForCurrentResources())
        val refreshed = installer.refreshActiveRedirects()
        assertEquals("2026103002", refreshed.version)
        assertEquals("2026103002", installer.activeInstallSummary()?.version)

        // 验证已安装补丁列表能够列出两个包，且零协会包处于 active 状态
        val installedList = installer.listInstalledPatches()
        assertEquals(2, installedList.size)
        val activePack = installedList.first { it.isActive }
        assertEquals("2026103002", activePack.version)

        // 4. 用户若主动点击切回高版本旧包，可成功自由切换
        val switchedBack = installer.activatePatchByVersion("2026110101")
        assertEquals("2026110101", switchedBack.version)
        assertEquals("2026110101", installer.pinnedPatchVersion())
    }

    @Test
    fun `deleting installed patch removes cache directory and gracefully deactivates active patch`() {
        val root = tempFolder.newFolder("workspace_delete").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val localizeRoot = root.resolve("Localize")

        val jpSkill = localizeRoot.resolve("jp/JP_Skills.json")
        Files.createDirectories(jpSkill.parent)
        Files.write(jpSkill, """{"dataList":[{"id":101,"name":"日文技能"}]}""".toByteArray(Charsets.UTF_8))

        val storage = ContainerWorkspaceStorage(localizeRoot)
        val installer = ContainerPatchInstaller(cacheRoot, storage)
        val importer = GeminiLangPackImporter(cacheRoot)

        // 1. 准备两个包：v2026110101 与 v2026110202
        fun createZip(ver: String): java.io.File {
            val f = root.resolve("pack_$ver.zip").toFile()
            ZipOutputStream(FileOutputStream(f)).use { zos ->
                zos.putNextEntry(ZipEntry("Info/version.json"))
                zos.write("""{"version": $ver}""".toByteArray(Charsets.UTF_8))
                zos.closeEntry()
                zos.putNextEntry(ZipEntry("Skills.json"))
                zos.write("""{"dataList":[{"id":101,"name":"译文_$ver"}]}""".toByteArray(Charsets.UTF_8))
                zos.closeEntry()
            }
            return f
        }

        val zip1 = createZip("2026110101")
        val zip2 = createZip("2026110202")

        val res1 = importer.importFromArchiveFile(zip1, sourceLabel = "包1")
        installer.activateRedirect(res1.extraction.outputDirectory, res1.extraction.manifest)

        val res2 = importer.importFromArchiveFile(zip2, sourceLabel = "包2")
        installer.activateRedirect(res2.extraction.outputDirectory, res2.extraction.manifest)

        // 当前激活的是包2
        assertEquals("2026110202", installer.activeInstallSummary()?.version)
        assertEquals(2, installer.listInstalledPatches().size)

        // 2. 删除未激活的历史包1（2026110101）
        val del1Success = installer.deleteInstalledPatch("2026110101")
        assertTrue(del1Success)
        assertFalse(cacheRoot.resolve("patch-cache/2026110101").toFile().exists())
        assertEquals(1, installer.listInstalledPatches().size)
        // 当前激活的包2不受影响
        assertEquals("2026110202", installer.activeInstallSummary()?.version)

        // 3. 删除当前处于激活/锁定状态的包2（2026110202）
        val del2Success = installer.deleteInstalledPatch("2026110202")
        assertTrue(del2Success)
        assertFalse(cacheRoot.resolve("patch-cache/2026110202").toFile().exists())
        // 索引与锁定标记已被安全停用与清理
        assertEquals(null, installer.activeInstallSummary())
        assertEquals(null, installer.pinnedPatchVersion())
        assertTrue(installer.listInstalledPatches().isEmpty())

        // 4. 测试删除 drop-in 候选文件
        val dropInFile = root.resolve("candidate.zip").toFile().apply { writeText("dummy zip") }
        val candidate = GeminiLangPackImporter.DropInCandidate(
            file = dropInFile,
            isArchive = true,
            name = "candidate.zip",
            sizeBytes = 9,
            lastModified = System.currentTimeMillis(),
            versionHint = "20261109"
        )
        assertTrue(dropInFile.exists())
        val delCandidateSuccess = importer.deleteDropInCandidate(candidate)
        assertTrue(delCandidateSuccess)
        assertFalse(dropInFile.exists())
    }

    @Test
    fun `incremental patch overlays changed and new json, replaces version info, preserves base files and font, and allows future full pack overwrite`() {
        val root = tempFolder.newFolder("workspace_incremental").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val localizeRoot = root.resolve("Localize")

        // 准备官方日文源（含原有表与本周热更新增表）
        fun writeJp(rel: String, content: String) {
            val target = localizeRoot.resolve(rel)
            Files.createDirectories(target.parent)
            Files.write(target, content.toByteArray(Charsets.UTF_8))
        }
        writeJp("jp/JP_Skills.json", """{"dataList":[{"id":1,"name":"旧スキル"}]}""")
        writeJp("jp/JP_UiSkin.json", """{"dataList":[{"id":10,"name":"旧スキン"},{"id":11,"name":"新スキン"}]}""")
        writeJp("jp/JP_NewBoss.json", """{"dataList":[{"id":99,"name":"紅派ボス"}]}""")

        val storage = ContainerWorkspaceStorage(localizeRoot)
        val installer = ContainerPatchInstaller(cacheRoot, storage)
        val importer = GeminiLangPackImporter(cacheRoot)

        // 1. 先导入全量底包（含自定义字体与 2 个原有 JSON）
        val baseZip = root.resolve("ThirdParty_zh-CN_v2026112601.zip").toFile()
        ZipOutputStream(FileOutputStream(baseZip)).use { zos ->
            fun add(entry: String, bytes: ByteArray) {
                zos.putNextEntry(ZipEntry(entry))
                zos.write(bytes)
                zos.closeEntry()
            }
            add("Info/version.json", """{"version": 2026112601, "notice": "旧底包公告"}""".toByteArray())
            add("Font/Context/ChineseFont.ttf", ByteArray(128 * 1024) { 0x33 })
            add("Skills.json", """{"dataList":[{"id":1,"name":"原底包保留技能"}]}""".toByteArray())
            add("UiSkin.json", """{"dataList":[{"id":10,"name":"旧皮肤译名"}]}""".toByteArray())
        }
        val baseResult = importer.importFromArchiveFile(baseZip, sourceLabel = "第三方全量底包")
        val baseSummary = installer.activateRedirect(baseResult.extraction.outputDirectory, baseResult.extraction.manifest)
        assertTrue(baseSummary.indexActivated)
        assertEquals("2026112601", baseSummary.version)

        // 2. 构造增量补丁包（文件名含 _Patch_）：覆盖 UiSkin.json、新增 NewBoss.json，并替换 Info/version.json
        val patchZip = root.resolve("MEOWPHISTO_zh-CN_Patch_v2026120301.zip").toFile()
        ZipOutputStream(FileOutputStream(patchZip)).use { zos ->
            fun addText(entry: String, text: String) {
                zos.putNextEntry(ZipEntry(entry))
                zos.write(text.toByteArray(Charsets.UTF_8))
                zos.closeEntry()
            }
            addText("MEOWPHISTO/Info/version.json", """{"version": 2026120301, "notice": "增量更新公告 1203"}""")
            addText("MEOWPHISTO/UiSkin.json", """{"dataList":[{"id":10,"name":"新皮肤旧条目"},{"id":11,"name":"图式构筑通行证皮肤"}]}""")
            addText("MEOWPHISTO/NewBoss.json", """{"dataList":[{"id":99,"name":"红派 品牌总监"}]}""")
        }

        // 手动通过本地导入入口导入 _Patch_ 包也应自动防手滑走增量合并
        val updates = mutableListOf<TaskProgress>()
        val merged = TaskReporter.observe({ updates.add(it) }) {
            importer.importFromArchiveFile(patchZip, sourceLabel = "本地压缩包")
        }
        assertEquals(3L, updates.last { it.stage == "正在解压汉化文件" }.completed)
        assertEquals(1f, updates.last { it.stage == "正在合并增量补丁" }.fraction)
        assertTrue(merged.isIncrementalMerge)
        assertEquals(2, merged.mergedJsonCount)
        assertEquals("2026112601", merged.previousVersion)
        assertEquals("2026120301", merged.version)
        assertEquals("增量更新公告 1203", merged.notice)
        // 原底包自定义字体必须保留
        assertEquals("Font/Context/ChineseFont.ttf", merged.customFontName)
        assertTrue(cacheRoot.resolve("runtime-font/CustomChineseFont.ttf").isRegularFile())
        // 合并后底包共 3 个 JSON（保留了未改动的 Skills.json + 覆盖了 UiSkin.json + 新增了 NewBoss.json）
        assertEquals(3, merged.extraction.manifest.extractedFileCount)
        assertTrue(merged.extraction.outputDirectory.resolve("files/en/EN_Skills.json").isRegularFile())
        assertTrue(
            String(Files.readAllBytes(merged.extraction.outputDirectory.resolve("files/en/EN_Skills.json")), Charsets.UTF_8)
                .contains("原底包保留技能")
        )
        assertTrue(
            String(Files.readAllBytes(merged.extraction.outputDirectory.resolve("files/en/EN_UiSkin.json")), Charsets.UTF_8)
                .contains("图式构筑通行证皮肤")
        )
        // 旧目录已原子重命名为新版本号，且 pinned_patch.name 已同步
        assertFalse(cacheRoot.resolve("patch-cache/2026112601").toFile().exists())
        assertEquals("2026120301", installer.pinnedPatchVersion())

        val mergedSummary = installer.activateRedirect(merged.extraction.outputDirectory, merged.extraction.manifest)
        assertTrue(mergedSummary.indexActivated)
        assertEquals("2026120301", mergedSummary.version)
        assertEquals(3, mergedSummary.availableSourceFiles)
        assertEquals("增量更新公告 1203", installer.latestCachedPatchMetadata()?.notice)

        // 3. 两天后用户导入第三方最新全量包（v2026120501），应完整覆盖不受旧增量影响
        val newFullZip = root.resolve("ThirdParty_zh-CN_v2026120501.zip").toFile()
        ZipOutputStream(FileOutputStream(newFullZip)).use { zos ->
            fun addText(entry: String, text: String) {
                zos.putNextEntry(ZipEntry(entry))
                zos.write(text.toByteArray(Charsets.UTF_8))
                zos.closeEntry()
            }
            addText("Info/version.json", """{"version": 2026120501, "notice": "第三方全新全量包"}""")
            addText("Skills.json", """{"dataList":[{"id":1,"name":"第三方新版技能"}]}""")
            addText("UiSkin.json", """{"dataList":[{"id":10,"name":"第三方新版皮肤"},{"id":11,"name":"第三方新版通行证皮肤"}]}""")
            addText("NewBoss.json", """{"dataList":[{"id":99,"name":"第三方新版总监"}]}""")
        }
        val newFull = importer.importFromArchiveFile(newFullZip, sourceLabel = "第三方全量包")
        assertFalse(newFull.isIncrementalMerge)
        val newFullSummary = installer.activateRedirect(newFull.extraction.outputDirectory, newFull.extraction.manifest)
        assertTrue(newFullSummary.indexActivated)
        assertEquals("2026120501", newFullSummary.version)
        assertEquals("第三方全新全量包", installer.latestCachedPatchMetadata()?.notice)
    }

    @Test(expected = ArchiveValidationException::class)
    fun `rejects _Patch_ archive when no base pack is installed yet`() {
        val root = tempFolder.newFolder("workspace_patch_no_base").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val importer = GeminiLangPackImporter(cacheRoot)

        val patchZip = root.resolve("MEOWPHISTO_zh-CN_Patch_v2026120301.zip").toFile()
        ZipOutputStream(FileOutputStream(patchZip)).use { zos ->
            zos.putNextEntry(ZipEntry("UiSkin.json"))
            zos.write("""{"dataList":[{"id":1,"name":"测试"}]}""".toByteArray())
            zos.closeEntry()
        }

        importer.importFromArchiveFile(patchZip)
    }

    @Test
    fun `preserves lowercase kr_ prefix in kr_settings-ui-donttranslate and pairs with JP_kr_ file`() {
        val root = tempFolder.newFolder("workspace_kr_settings").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val localizeRoot = root.resolve("container-localize")

        val jpFile = localizeRoot.resolve("jp/JP_kr_settings-ui-donttranslate.json")
        Files.createDirectories(jpFile.parent)
        Files.write(
            jpFile,
            """{"dataList":[{"id":"mainui_settings_ego_fast_forward_speed","content":"E.G.O早送り時の再生速度"}]}"""
                .toByteArray(Charsets.UTF_8)
        )

        val zipFile = root.resolve("MEOWPHISTO_zh-CN_PE_v2026121402.zip").toFile()
        ZipOutputStream(FileOutputStream(zipFile)).use { zos ->
            zos.putNextEntry(ZipEntry("MEOWPHISTO_zh-CN/Info/version.json"))
            zos.write("""{"version": 2026121402}""".toByteArray(Charsets.UTF_8))
            zos.closeEntry()
            zos.putNextEntry(ZipEntry("MEOWPHISTO_zh-CN/kr_settings-ui-donttranslate.json"))
            zos.write(
                """{"dataList":[{"id":"mainui_settings_ego_fast_forward_speed","content":"E.G.O快速播放倍速"}]}"""
                    .toByteArray(Charsets.UTF_8)
            )
            zos.closeEntry()
        }

        val importer = GeminiLangPackImporter(cacheRoot)
        val result = importer.importFromArchiveFile(zipFile)
        assertTrue(
            result.extraction.outputDirectory
                .resolve("files/en/EN_kr_settings-ui-donttranslate.json")
                .isRegularFile()
        )
        assertEquals(
            "en/EN_kr_settings-ui-donttranslate.json",
            result.extraction.manifest.entries.single().targetPath
        )

        val storage = ContainerWorkspaceStorage(localizeRoot)
        val installer = ContainerPatchInstaller(cacheRoot, storage)
        val summary = installer.activateRedirect(result.extraction.outputDirectory, result.extraction.manifest)
        assertTrue(summary.indexActivated)
        assertEquals(1, summary.availableSourceFiles)
        assertEquals(1, summary.sourceRecordCount)
    }

    @Test
    fun `recovers legacy cached EN_settings-ui-donttranslate without kr_ prefix via JP_kr_ fallback`() {
        val root = tempFolder.newFolder("workspace_kr_legacy_fallback").toPath()
        val cacheRoot = root.resolve("translation-cache")
        val localizeRoot = root.resolve("container-localize")

        val jpFile = localizeRoot.resolve("jp/JP_kr_settings-ui-donttranslate.json")
        Files.createDirectories(jpFile.parent)
        Files.write(
            jpFile,
            """{"dataList":[{"id":"mainui_settings_ego_fast_forward_speed","content":"E.G.O早送り時の再生速度"}]}"""
                .toByteArray(Charsets.UTF_8)
        )

        // 模拟旧版导入器把 kr_settings-ui-donttranslate.json 误存为 EN_settings-ui-donttranslate.json 的缓存包
        val legacyZip = root.resolve("Legacy_v2026121001.zip").toFile()
        ZipOutputStream(FileOutputStream(legacyZip)).use { zos ->
            zos.putNextEntry(ZipEntry("Info/version.json"))
            zos.write("""{"version": 2026121001}""".toByteArray(Charsets.UTF_8))
            zos.closeEntry()
            zos.putNextEntry(ZipEntry("settings-ui-donttranslate.json"))
            zos.write(
                """{"dataList":[{"id":"mainui_settings_ego_fast_forward_speed","content":"E.G.O快速播放倍速"}]}"""
                    .toByteArray(Charsets.UTF_8)
            )
            zos.closeEntry()
        }

        val importer = GeminiLangPackImporter(cacheRoot)
        val result = importer.importFromArchiveFile(legacyZip)
        assertEquals(
            "en/EN_settings-ui-donttranslate.json",
            result.extraction.manifest.entries.single().targetPath
        )

        val storage = ContainerWorkspaceStorage(localizeRoot)
        val installer = ContainerPatchInstaller(cacheRoot, storage)
        val summary = installer.activateRedirect(result.extraction.outputDirectory, result.extraction.manifest)
        assertTrue(summary.indexActivated)
        assertEquals(1, summary.availableSourceFiles)
        assertEquals(1, summary.sourceRecordCount)
    }
}
