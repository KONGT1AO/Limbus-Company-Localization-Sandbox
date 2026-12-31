package com.example.limbuszhcn.update

import com.example.limbuszhcn.ProgressPhase
import com.example.limbuszhcn.TaskReporter

import android.content.Context
import android.net.Uri
import androidx.documentfile.provider.DocumentFile
import com.example.limbuszhcn.container.ContainerPatchInstaller
import org.apache.commons.compress.archivers.sevenz.SevenZFile
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.Properties
import java.util.stream.Collectors
import java.util.zip.ZipInputStream
import kotlin.io.path.ExperimentalPathApi
import kotlin.io.path.createDirectories
import kotlin.io.path.deleteRecursively
import kotlin.io.path.exists
import kotlin.io.path.inputStream
import kotlin.io.path.isDirectory
import kotlin.io.path.isRegularFile
import kotlin.io.path.name
import kotlin.io.path.outputStream

/**
 * 本地汉化包全格式导入与热投递扫描引擎。
 *
 * 专门适配遵循官方自定义接口的中文汉化包目录结构（无语言前缀 JSON、各大子目录、`Info/version.json`、`Font/Context/ChineseFont.ttf` 等），
 * 兼容 `.zip`、`.7z`、文件夹导入以及公共热投递目录 `/storage/emulated/0/Download/LimbusLocalizer`。
 */
class GeminiLangPackImporter(
    private val cacheRoot: Path
) {
    private val patchCacheRoot: Path = cacheRoot.resolve("patch-cache")
    private val runtimeFontDir: Path = cacheRoot.resolve("runtime-font")
    private val stagingRoot: Path = cacheRoot.resolve("local-import-staging")

    data class LocalImportResult(
        val extraction: ExtractionResult,
        val version: String,
        val notice: String,
        val customFontInstalled: Boolean,
        val customFontName: String,
        val sourceLabel: String,
        val isIncrementalMerge: Boolean = false,
        val mergedJsonCount: Int = 0,
        val previousVersion: String? = null
    )

    data class DropInCandidate(
        val file: File,
        val isArchive: Boolean,
        val name: String,
        val sizeBytes: Long,
        val lastModified: Long,
        val versionHint: String
    )

    /**
     * 删除指定的热投递候选文件或文件夹，释放存储空间。
     */
    fun deleteDropInCandidate(candidate: DropInCandidate): Boolean {
        return runCatching { candidate.file.deleteRecursively() }.getOrDefault(false)
    }

    /**
     * 确保固定公共热投递目录存在并生成使用说明文件。
     * 优先使用公共可直接访问的 /storage/emulated/0/Download/LimbusLocalizer/。
     */
    fun ensureDropInDirectory(context: Context): File {
        val primaryDir = runCatching {
            val downloadPublic = android.os.Environment.getExternalStoragePublicDirectory(
                android.os.Environment.DIRECTORY_DOWNLOADS
            )
            File(downloadPublic, DROP_IN_PUBLIC_SUBDIR).apply { mkdirs() }
        }.getOrNull()

        val dir = if (primaryDir != null && (primaryDir.isDirectory || primaryDir.mkdirs())) {
            primaryDir
        } else {
            val base = context.getExternalFilesDir(null) ?: context.filesDir
            File(base, DROP_IN_DIR_NAME).apply { mkdirs() }
        }

        val readme = File(dir, DROP_IN_README_NAME)
        if (!readme.exists()) {
            runCatching {
                readme.writeText(
                    buildString {
                        appendLine("【Limbus PE 中文汉化包自动热投递专区】")
                        appendLine("1. 将任意符合规范的中文汉化压缩包（.zip / .7z）放入本目录，或解压后的汉化文件夹放入本目录；")
                        appendLine("2. 在「边狱公司启动器」主界面的汉化卡片中，可点击「切换汉化包」自由选择要生效的汉化版本；")
                        appendLine("3. 软件内在线下载的汉化包也会默认下载到本目录。")
                    },
                    Charsets.UTF_8
                )
            }
        }
        return dir
    }

    /**
     * 列出热投递专区中所有可供选择的候选汉化包（包括未导入的和已标记的压缩包、以及解压文件夹）。
     */
    fun listDropInCandidates(context: Context): List<DropInCandidate> {
        val dropInDir = ensureDropInDirectory(context)
        val files = dropInDir.listFiles() ?: return emptyList()
        val list = mutableListOf<DropInCandidate>()

        for (file in files) {
            val name = file.name
            if (name == DROP_IN_README_NAME || name.startsWith(".")) continue

            val isZip = name.endsWith(".zip", ignoreCase = true) || name.endsWith(".zip.imported", ignoreCase = true)
            val is7z = name.endsWith(".7z", ignoreCase = true) || name.endsWith(".7z.imported", ignoreCase = true)

            if (file.isFile && (isZip || is7z)) {
                val cleanName = name.removeSuffix(".imported")
                val versionMatch = Regex("""(\d{8,12})""").find(cleanName)?.value.orEmpty()
                list.add(
                    DropInCandidate(
                        file = file,
                        isArchive = true,
                        name = cleanName,
                        sizeBytes = file.length(),
                        lastModified = file.lastModified(),
                        versionHint = versionMatch
                    )
                )
            } else if (file.isDirectory) {
                val versionJson = File(file, "Info/version.json")
                var ver = ""
                if (versionJson.isFile) {
                    ver = runCatching {
                        JSONObject(versionJson.readText(Charsets.UTF_8)).optString("version", "")
                    }.getOrDefault("")
                }
                list.add(
                    DropInCandidate(
                        file = file,
                        isArchive = false,
                        name = name,
                        sizeBytes = 0L,
                        lastModified = file.lastModified(),
                        versionHint = ver
                    )
                )
            }
        }
        return list.sortedWith(
            compareByDescending<DropInCandidate> { it.versionHint.toLongOrNull() ?: 0L }
                .thenByDescending { it.lastModified }
        )
    }

    /**
     * 描述当前生效的运行时中文字体状态。
     */
    fun describeActiveFont(): String {
        val custom = runtimeFontDir.resolve(CUSTOM_FONT_FILE_NAME)
        if (custom.isRegularFile()) {
            val sizeMb = Files.size(custom).toDouble() / (1024.0 * 1024.0)
            if (sizeMb > 0.1) {
                return String.format(Locale.US, "Context 主字体已就绪 (%.1f MB)", sizeMb)
            }
        }
        return "内置 Sarasa Bold/Regular 双字重已就绪"
    }

    /**
     * 从用户通过 SAF 选择的 `.zip` 或 `.7z` 压缩包 URI 导入汉化包。
     */
    fun importFromArchiveUri(
        context: Context,
        uri: Uri,
        sourceLabel: String = "本地压缩包导入"
    ): LocalImportResult {
        val displayName = queryDisplayName(context, uri).orEmpty()
        val tempArchive = cacheRoot.resolve("temp-archive-${System.nanoTime()}").toFile()
        cacheRoot.createDirectories()
        try {
            context.contentResolver.openInputStream(uri)?.use { input ->
                tempArchive.outputStream().buffered().use { output ->
                    copyBounded(input, output, MAX_ARCHIVE_BYTES, "汉化压缩包")
                }
            } ?: error("无法打开所选压缩包文件")
            return importFromArchiveFile(tempArchive, displayName, sourceLabel)
        } finally {
            tempArchive.delete()
        }
    }

    /**
     * 从本地 `.zip` 或 `.7z` 文件导入汉化包。
     */
    fun importFromArchiveFile(
        archiveFile: File,
        originalNameHint: String = archiveFile.name,
        sourceLabel: String = "本地压缩包导入",
        allowIncrementalAutoMerge: Boolean = true
    ): LocalImportResult {
        require(archiveFile.isFile) { "压缩包不存在: ${archiveFile.absolutePath}" }
        TaskReporter.stage(ProgressPhase.Digest)
        val archiveSha256 = sha256(archiveFile.toPath())
        resetDirectory(stagingRoot)
        try {
            if (isSevenZArchive(archiveFile, originalNameHint)) {
                extractSevenZToDirectory(archiveFile, stagingRoot)
            } else {
                extractZipToDirectory(archiveFile, stagingRoot)
            }
            return importFromLocalDirectory(
                sourceDir = stagingRoot,
                sourceLabel = sourceLabel,
                overrideArchiveSha256 = archiveSha256,
                nameHint = originalNameHint,
                allowIncrementalAutoMerge = allowIncrementalAutoMerge
            )
        } finally {
            deleteQuietly(stagingRoot)
        }
    }

    /**
     * 将增量补丁压缩包（`.zip` / `.7z`）原地合并到指定全量底包目录中：
     * 仅整文件覆盖或追加增量包包含的本地化 JSON，不动原底包字体及其他未涉及文件，
     * 并同步替换 `Info/version.json`、重算摘要与同步目录版本号。
     */
    fun applyIncrementalPatchArchive(
        archiveFile: File,
        basePatchDir: Path,
        originalNameHint: String = archiveFile.name,
        fallbackVersion: String? = null,
        fallbackNotice: String? = null,
        sourceLabel: String = "MEOWPHISTO 增量补丁"
    ): LocalImportResult {
        require(archiveFile.isFile) { "增量补丁压缩包不存在: ${archiveFile.absolutePath}" }
        resetDirectory(stagingRoot)
        try {
            if (isSevenZArchive(archiveFile, originalNameHint)) {
                extractSevenZToDirectory(archiveFile, stagingRoot)
            } else {
                extractZipToDirectory(archiveFile, stagingRoot)
            }
            return mergeStrippedIncrementalFiles(
                strippedFiles = collectStrippedFiles(stagingRoot),
                archiveHash = sha256(archiveFile.toPath()),
                basePatchDir = basePatchDir,
                fallbackVersion = fallbackVersion,
                fallbackNotice = fallbackNotice,
                sourceLabel = sourceLabel
            )
        } finally {
            deleteQuietly(stagingRoot)
        }
    }

    /**
     * 将已解压的增量补丁目录原地合并到指定底包目录。
     */
    fun applyIncrementalPatchDirectory(
        sourceDir: Path,
        basePatchDir: Path,
        fallbackVersion: String? = null,
        fallbackNotice: String? = null,
        sourceLabel: String = "增量汉化补丁"
    ): LocalImportResult {
        require(sourceDir.isDirectory()) { "增量补丁源目录不存在: $sourceDir" }
        require(basePatchDir.isDirectory()) { "请先导入全量汉化底包后再叠加增量更新" }
        val baseManifestFile = basePatchDir.resolve(TranslationArchiveExtractor.MANIFEST_FILE)
        require(baseManifestFile.isRegularFile()) { "当前汉化底包缺少 manifest.json，请先重新导入全量底包" }

        val strippedFiles = collectStrippedFiles(sourceDir)
        if (strippedFiles.isEmpty()) {
            throw ArchiveValidationException("所选增量补丁包为空")
        }
        return mergeStrippedIncrementalFiles(
            strippedFiles = strippedFiles,
            basePatchDir = basePatchDir,
            fallbackVersion = fallbackVersion,
            fallbackNotice = fallbackNotice,
            sourceLabel = sourceLabel
        )
    }

    /**
     * 从用户通过 SAF `OpenDocumentTree` 选择的文件夹导入汉化包。
     */
    fun importFromDirectoryUri(
        context: Context,
        treeUri: Uri,
        sourceLabel: String = "本地文件夹导入"
    ): LocalImportResult {
        val rootDoc = DocumentFile.fromTreeUri(context, treeUri)
            ?: error("无法访问所选文件夹")
        resetDirectory(stagingRoot)
        try {
            var totalBytes = 0L
            var fileCount = 0
            TaskReporter.files(ProgressPhase.ReadLocal, 0)
            fun copyTree(doc: DocumentFile, relativePrefix: String) {
                for (child in doc.listFiles()) {
                    val name = child.name ?: continue
                    if (name.startsWith(".") && name != ".nomedia") continue
                    val rel = if (relativePrefix.isEmpty()) name else "$relativePrefix/$name"
                    if (child.isDirectory) {
                        if (!name.equals("__MACOSX", ignoreCase = true)) {
                            copyTree(child, rel)
                        }
                    } else if (child.isFile) {
                        val lower = name.lowercase(Locale.ROOT)
                        if (!lower.endsWith(".json") && !lower.endsWith(".ttf") && !lower.equals("license", true)) {
                            continue
                        }
                        fileCount += 1
                        if (fileCount > MAX_ARCHIVE_FILES) {
                            error("文件夹内文件数量超过安全上限 ($MAX_ARCHIVE_FILES)")
                        }
                        val safeRel = normalizeSafeRelativePath(rel)
                            ?: error("不安全的相对路径: $rel")
                        val target = stagingRoot.resolve(safeRel)
                        target.parent.createDirectories()
                        val maxSingle = if (lower.endsWith(".ttf")) MAX_FONT_FILE_BYTES else MAX_JSON_FILE_BYTES
                        context.contentResolver.openInputStream(child.uri)?.use { input ->
                            BufferedOutputStream(target.outputStream()).use { output ->
                                totalBytes += copyBounded(input, output, maxSingle, safeRel)
                            }
                        }
                        if (totalBytes > MAX_TOTAL_UNCOMPRESSED_BYTES) {
                            error("汉化文件夹总大小超过安全上限")
                        }
                        TaskReporter.files(ProgressPhase.ReadLocal, fileCount)
                    }
                }
            }
            copyTree(rootDoc, "")
            return importFromLocalDirectory(
                sourceDir = stagingRoot,
                sourceLabel = sourceLabel,
                nameHint = rootDoc.name.orEmpty()
            )
        } finally {
            deleteQuietly(stagingRoot)
        }
    }

    /**
     * 自动扫描固定热投递目录 `DropIn_Lang_Pack` 以及 v1.0.0 旧版缓存目录。
     * 若发现新放入的压缩包/文件夹或待迁移旧缓存，自动导入并返回结果；否则返回 `null`。
     */
    fun scanAutoImportSources(context: Context): LocalImportResult? {
        val dropInDir = ensureDropInDirectory(context)
        val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

        // 1. 优先扫描 DropIn_Lang_Pack 中的新 .zip / .7z 归档
        val archives = dropInDir.listFiles()
            ?.filter { file ->
                file.isFile && (
                    file.name.endsWith(".zip", ignoreCase = true) ||
                        file.name.endsWith(".7z", ignoreCase = true)
                    )
            }
            ?.sortedByDescending { it.lastModified() }
            .orEmpty()

        for (archive in archives) {
            val importedResult = runCatching {
                importFromArchiveFile(
                    archiveFile = archive,
                    originalNameHint = archive.name,
                    sourceLabel = "DropIn 热投递压缩包 (${archive.name})"
                )
            }.getOrNull()
            if (importedResult != null) {
                val marker = File(archive.parentFile, "${archive.name}.imported")
                if (marker.exists()) marker.delete()
                archive.renameTo(marker)
                return importedResult
            }
        }

        // 2. 扫描 DropIn_Lang_Pack 下的汉化文件夹（如 DropIn_Lang_Pack/GEMINI_zh-CN）
        val candidateDirs = buildList {
            dropInDir.listFiles()?.filter { it.isDirectory }?.sortedByDescending { it.lastModified() }?.let(::addAll)
            if (File(dropInDir, "Info/version.json").isFile || File(dropInDir, "StoryData").isDirectory) {
                add(dropInDir)
            }
        }
        for (dir in candidateDirs) {
            val signature = computeDirectoryQuickSignature(dir) ?: continue
            val lastImportedSig = prefs.getString(KEY_LAST_DROPIN_DIR_SIG, null)
            val hasAnyCachedPatch = hasAnyCachedPatch()
            if (signature != lastImportedSig || !hasAnyCachedPatch) {
                val imported = runCatching {
                    importFromLocalDirectory(
                        sourceDir = dir.toPath(),
                        sourceLabel = "DropIn 热投递目录 (${dir.name})",
                        nameHint = dir.name
                    )
                }.getOrNull()
                if (imported != null) {
                    prefs.edit().putString(KEY_LAST_DROPIN_DIR_SIG, signature).apply()
                    return imported
                }
            }
        }

        // 3. 无缝继承 v1.0.0 已导入在 externalFilesDir/virtual_storage/lang_workspace/Raw_Lang_Pack 的汉化包
        if (!hasAnyCachedPatch()) {
            val externalBase = context.getExternalFilesDir(null)
            if (externalBase != null) {
                val legacyDir = File(externalBase, "virtual_storage/lang_workspace/Raw_Lang_Pack")
                if (legacyDir.isDirectory) {
                    val migrated = runCatching {
                        importFromLocalDirectory(
                            sourceDir = legacyDir.toPath(),
                            sourceLabel = "自动继承已导入汉化包"
                        )
                    }.getOrNull()
                    if (migrated != null) {
                        return migrated
                    }
                }
            }
        }

        return null
    }

    /**
     * 核心目录导入实现：剥离任意外层包裹目录，解析 `Info/version.json`，部署 `ChineseFont.ttf`，
     * 并将全部本地化 JSON 转换为 `ContainerPatchInstaller` 标准 `PatchManifest` 缓存结构。
     */
    fun importFromLocalDirectory(
        sourceDir: Path,
        sourceLabel: String = "本地目录导入",
        overrideArchiveSha256: String? = null,
        nameHint: String = "",
        allowIncrementalAutoMerge: Boolean = true
    ): LocalImportResult {
        require(sourceDir.isDirectory()) { "汉化源目录不存在: $sourceDir" }
        val strippedFiles = collectStrippedFiles(sourceDir)
        if (strippedFiles.isEmpty()) {
            throw ArchiveValidationException("所选汉化包为空")
        }

        val candidateJsonCount = strippedFiles.keys.count { rel ->
            rel.endsWith(".json", ignoreCase = true) &&
                !rel.startsWith("Info/", ignoreCase = true) &&
                !rel.startsWith("Font/", ignoreCase = true)
        }
        val hasFontEntry = selectBestFontEntry(strippedFiles) != null
        if (allowIncrementalAutoMerge) {
            val activeBaseDir = resolveActiveBasePatchDirectory()
            val explicitPatch = isExplicitIncrementalPatch(nameHint, strippedFiles)
            val heuristicPatch = !explicitPatch &&
                !hasFontEntry &&
                candidateJsonCount in 1 until HEURISTIC_PATCH_MAX_JSON_COUNT &&
                activeBaseDir != null &&
                readCachedEntryCount(activeBaseDir) >= HEURISTIC_FULL_BASE_MIN_JSON_COUNT
            if (explicitPatch || heuristicPatch) {
                if (activeBaseDir == null) {
                    throw ArchiveValidationException(
                        "检测到增量补丁包（仅含 $candidateJsonCount 个本地化文件），请先导入全量汉化底包后再叠加增量更新"
                    )
                }
                return mergeStrippedIncrementalFiles(
                    strippedFiles = strippedFiles,
                    basePatchDir = activeBaseDir,
                    fallbackVersion = extractVersionHintFromName(nameHint),
                    archiveHash = overrideArchiveSha256,
                    fallbackNotice = null,
                    sourceLabel = "$sourceLabel（增量叠加）"
                )
            }
        }

        // 1. 解析 Info/version.json（忽略大小写）
        val versionEntry = strippedFiles.entries.firstOrNull { (k, _) ->
            k.equals("Info/version.json", ignoreCase = true)
        }
        val parsedInfo = versionEntry?.let { parseVersionJsonFile(it.value) }
        val parsedVersionLong: Long? = parsedInfo?.versionLong
        val parsedVersionStr: String? = parsedInfo?.versionString
        val noticeText = parsedInfo?.notice.orEmpty()
        val effectiveVersion = parsedVersionStr
            ?: SimpleDateFormat("yyyyMMddHH", Locale.US).format(Date())

        // 2. 检测并安装中文字体（优先 Font/Context/*.ttf，其次任意 Font/**/*.ttf 或根级 *.ttf）
        val fontEntry = selectBestFontEntry(strippedFiles)
        var customFontInstalled = false
        var customFontName = ""
        if (fontEntry != null) {
            val fontSize = Files.size(fontEntry.value)
            if (fontSize > 100 * 1024L) {
                runtimeFontDir.createDirectories()
                val tmpFont = runtimeFontDir.resolve("$CUSTOM_FONT_FILE_NAME.tmp")
                val finalFont = runtimeFontDir.resolve(CUSTOM_FONT_FILE_NAME)
                Files.copy(fontEntry.value, tmpFont, StandardCopyOption.REPLACE_EXISTING)
                Files.move(tmpFont, finalFont, StandardCopyOption.REPLACE_EXISTING)
                customFontInstalled = true
                customFontName = fontEntry.key
            }
        }

        // 3. 收集并规范化全部本地化 JSON 文件
        patchCacheRoot.createDirectories()
        val tempPatchDir = patchCacheRoot.resolve("$effectiveVersion.tmp")
        val finalPatchDir = patchCacheRoot.resolve(effectiveVersion)
        resetDirectory(tempPatchDir)

        try {
            if (versionEntry != null) {
                val infoDest = tempPatchDir.resolve("info/version.json")
                infoDest.parent.createDirectories()
                Files.copy(versionEntry.value, infoDest, StandardCopyOption.REPLACE_EXISTING)
            }

            val entries = mutableListOf<PatchFileEntry>()
            val combinedDigest = MessageDigest.getInstance("SHA-256")

            var processed = 0
            for ((rel, file) in strippedFiles) {
                TaskReporter.files(ProgressPhase.Organize, processed++, strippedFiles.size)
                if (!rel.endsWith(".json", ignoreCase = true)) continue
                if (rel.startsWith("Info/", ignoreCase = true) || rel.startsWith("Font/", ignoreCase = true)) {
                    continue
                }
                val cleanRel = stripLanguageFolderAndFilePrefix(rel)
                if (cleanRel.isBlank()) continue
                val enRel = withEnglishPrefix(cleanRel)
                val cachePath = "files/en/$enRel"
                val targetPath = "en/$enRel"

                val dest = tempPatchDir.resolve(cachePath)
                dest.parent.createDirectories()
                Files.copy(file, dest, StandardCopyOption.REPLACE_EXISTING)

                val fileSha = sha256(dest)
                val fileSize = Files.size(dest)
                combinedDigest.update("$targetPath:$fileSha\n".toByteArray(Charsets.UTF_8))

                entries += PatchFileEntry(
                    sourcePath = rel,
                    cachePath = cachePath,
                    targetPath = targetPath,
                    size = fileSize,
                    sha256 = fileSha
                )
            }

            if (entries.isEmpty()) {
                throw ArchiveValidationException("未在所选包中检测到有效的本地化 JSON 文件（请确认选择了标准的中文汉化包）")
            }

            val archiveSha = overrideArchiveSha256
                ?: combinedDigest.digest().joinToString("") { "%02x".format(it) }

            TaskReporter.files(ProgressPhase.Organize, processed, strippedFiles.size)
            val sortedEntries = entries.sortedBy { it.targetPath }
            val manifest = PatchManifest(
                requestedVersion = effectiveVersion,
                archiveVersion = parsedVersionLong,
                archiveSha256 = archiveSha,
                archiveFileCount = strippedFiles.size,
                extractedFileCount = sortedEntries.size,
                entries = sortedEntries
            )
            Files.write(
                tempPatchDir.resolve(TranslationArchiveExtractor.MANIFEST_FILE),
                manifest.toJson().toByteArray(Charsets.UTF_8)
            )

            // 保存本地包扩展元数据（公告、来源、自定义字体名）
            val metaProps = Properties().apply {
                setProperty("version", effectiveVersion)
                setProperty("notice", noticeText)
                setProperty("sourceLabel", sourceLabel)
                setProperty("customFontName", customFontName)
            }
            tempPatchDir.resolve(ContainerPatchInstaller.LOCAL_PACK_META_FILE).outputStream().use { out ->
                metaProps.store(out, "Limbus local pack metadata")
            }
            // The fallback yyyyMMddHH cache name is the import time, not the pack's release date.
            IncrementalHistory(parsedVersionStr ?: extractVersionHintFromName(nameHint).orEmpty(), sourceLabel)
                .save(tempPatchDir)

            if (finalPatchDir.exists()) {
                deleteQuietly(finalPatchDir)
            }
            Files.move(tempPatchDir, finalPatchDir, StandardCopyOption.REPLACE_EXISTING)
            Files.write(cacheRoot.resolve(PINNED_PATCH_FILE), effectiveVersion.toByteArray())

            val extraction = ExtractionResult(outputDirectory = finalPatchDir, manifest = manifest)
            return LocalImportResult(
                extraction = extraction,
                version = effectiveVersion,
                notice = noticeText,
                customFontInstalled = customFontInstalled,
                customFontName = customFontName,
                sourceLabel = sourceLabel
            )
        } catch (error: Throwable) {
            deleteQuietly(tempPatchDir)
            throw error
        }
    }

    private data class ParsedVersionInfo(
        val versionLong: Long?,
        val versionString: String?,
        val notice: String
    )

    private fun collectStrippedFiles(sourceDir: Path): LinkedHashMap<String, Path> {
        TaskReporter.stage(ProgressPhase.Scan)
        val normalizedRoot = sourceDir.toAbsolutePath().normalize()
        val allFiles = Files.walk(normalizedRoot).use { stream ->
            stream.filter { it.isRegularFile() }.collect(Collectors.toList())
        }
        if (allFiles.isEmpty()) {
            return linkedMapOf()
        }
        val relMap = linkedMapOf<String, Path>()
        for (file in allFiles) {
            val rel = normalizedRoot.relativize(file).toString().replace('\\', '/')
            if (rel.startsWith("__MACOSX/", ignoreCase = true)) continue
            relMap[rel] = file
        }
        val packPrefix = detectPackRootPrefix(relMap.keys)
        val strippedFiles = linkedMapOf<String, Path>()
        for ((rel, file) in relMap) {
            if (packPrefix.isNotEmpty() && !rel.startsWith(packPrefix)) continue
            val sub = rel.removePrefix(packPrefix).trimStart('/')
            if (sub.isNotEmpty()) {
                strippedFiles[sub] = file
            }
        }
        return strippedFiles
    }

    private fun parseVersionJsonFile(path: Path): ParsedVersionInfo? = runCatching {
        val raw = String(Files.readAllBytes(path), Charsets.UTF_8).removePrefix("\uFEFF")
        val obj = JSONObject(raw)
        var versionLong: Long? = null
        var versionString: String? = null
        when (val vOpt = obj.opt("version")) {
            is Number -> {
                versionLong = vOpt.toLong()
                versionString = versionLong.toString()
            }
            is String -> {
                val trimmed = vOpt.trim()
                if (trimmed.isNotEmpty()) {
                    versionLong = trimmed.toLongOrNull()
                    versionString = sanitizeVersionSegment(trimmed)
                }
            }
        }
        val notice = obj.optString("notice", "").trim()
        ParsedVersionInfo(versionLong = versionLong, versionString = versionString, notice = notice)
    }.getOrNull()

    private fun isExplicitIncrementalPatch(nameHint: String, strippedFiles: Map<String, Path>): Boolean {
        if (nameHint.contains("_Patch_", ignoreCase = true)) return true
        return strippedFiles.keys.any { it.equals("Info/patch.json", ignoreCase = true) }
    }

    private fun extractVersionHintFromName(nameHint: String): String? {
        if (nameHint.isBlank()) return null
        val match = Regex("""[vV]?(\d{8,12})""").find(nameHint) ?: return null
        return sanitizeVersionSegment(match.groupValues[1])
    }

    private fun resolveActiveBasePatchDirectory(): Path? {
        IncrementalCommit.recover(cacheRoot)
        if (!patchCacheRoot.isDirectory()) return null
        val pinFile = cacheRoot.resolve(PINNED_PATCH_FILE)
        if (pinFile.isRegularFile()) {
            val pinned = runCatching { String(Files.readAllBytes(pinFile), Charsets.UTF_8).trim() }.getOrNull()
            if (!pinned.isNullOrBlank()) {
                val pinnedDir = patchCacheRoot.resolve(pinned)
                if (pinnedDir.isDirectory() && pinnedDir.resolve(TranslationArchiveExtractor.MANIFEST_FILE).isRegularFile()) {
                    return pinnedDir
                }
            }
        }
        return Files.list(patchCacheRoot).use { paths ->
            paths
                .filter { it.isDirectory() && it.resolve(TranslationArchiveExtractor.MANIFEST_FILE).isRegularFile() }
                .sorted { left, right ->
                    val timeCmp = Files.getLastModifiedTime(right).compareTo(Files.getLastModifiedTime(left))
                    if (timeCmp != 0) timeCmp else right.name.compareTo(left.name)
                }
                .findFirst()
                .orElse(null)
        }
    }

    private fun readCachedEntryCount(patchDir: Path): Int {
        val manifestFile = patchDir.resolve(TranslationArchiveExtractor.MANIFEST_FILE).toFile()
        if (!manifestFile.isFile) return 0
        return runCatching {
            manifestFile.bufferedReader(Charsets.UTF_8).useLines { lines ->
                for (line in lines) {
                    val m = Regex(""""extractedFileCount"\s*:\s*(\d+)""").find(line)
                    if (m != null) return@useLines m.groupValues[1].toIntOrNull() ?: 0
                    if (line.contains(""""entries"""")) break
                }
                0
            }
        }.getOrDefault(0)
    }

    private fun mergeStrippedIncrementalFiles(
        strippedFiles: Map<String, Path>,
        basePatchDir: Path,
        fallbackVersion: String?,
        fallbackNotice: String?,
        sourceLabel: String,
        archiveHash: String? = null
    ): LocalImportResult = stagedMerge(basePatchDir) { staged ->
        mergeOne(strippedFiles, staged, fallbackVersion, fallbackNotice, sourceLabel, archiveHash)
    }

    private fun mergeOne(
        strippedFiles: Map<String, Path>,
        basePatchDir: Path,
        fallbackVersion: String?,
        fallbackNotice: String?,
        sourceLabel: String,
        archiveHash: String?,
        previous: PatchManifest? = null,
        last: Boolean = true
    ): LocalImportResult {
        val baseManifestFile = basePatchDir.resolve(TranslationArchiveExtractor.MANIFEST_FILE)
        val baseManifest = previous ?: PatchManifest.fromJson(
            String(Files.readAllBytes(baseManifestFile), Charsets.UTF_8)
        )
        require(baseManifest.entries.isNotEmpty() && baseManifest.entries.size == baseManifest.extractedFileCount) {
            "当前底包清单不完整，请重新导入全量包"
        }
        val oldVersion = baseManifest.requestedVersion
        val history = readHistory(basePatchDir, oldVersion)

        val existingMetaFile = basePatchDir.resolve(ContainerPatchInstaller.LOCAL_PACK_META_FILE)
        val existingMeta = Properties().apply {
            if (existingMetaFile.isRegularFile()) {
                runCatching { existingMetaFile.inputStream().use(::load) }
            }
        }
        val preservedFontName = existingMeta.getProperty("customFontName").orEmpty()
        val existingNotice = existingMeta.getProperty("notice").orEmpty()

        val entryMap = linkedMapOf<String, PatchFileEntry>()
        baseManifest.entries.forEach { entry ->
            entryMap[entry.targetPath.lowercase(Locale.ROOT)] = entry
        }

        var mergedCount = 0
        var processed = 0
        for ((rel, file) in strippedFiles) {
            TaskReporter.files(ProgressPhase.Merge, processed++, strippedFiles.size)
            if (!rel.endsWith(".json", ignoreCase = true)) continue
            if (rel.startsWith("Info/", ignoreCase = true) || rel.startsWith("Font/", ignoreCase = true)) {
                continue
            }
            val cleanRel = stripLanguageFolderAndFilePrefix(rel)
            if (cleanRel.isBlank()) continue
            val enRel = withEnglishPrefix(cleanRel)
            val cachePath = "files/en/$enRel"
            val targetPath = "en/$enRel"
            val key = targetPath.lowercase(Locale.ROOT)

            val previousEntry = entryMap[key]
            if (previousEntry != null && previousEntry.cachePath != cachePath) {
                runCatching { Files.deleteIfExists(basePatchDir.resolve(previousEntry.cachePath)) }
            }

            val dest = basePatchDir.resolve(cachePath)
            dest.parent.createDirectories()
            val tmpDest = dest.resolveSibling("${dest.fileName}.tmp")
            Files.copy(file, tmpDest, StandardCopyOption.REPLACE_EXISTING)
            Files.move(tmpDest, dest, StandardCopyOption.REPLACE_EXISTING)

            val fileSha = sha256(dest)
            val fileSize = Files.size(dest)
            entryMap[key] = PatchFileEntry(
                sourcePath = rel,
                cachePath = cachePath,
                targetPath = targetPath,
                size = fileSize,
                sha256 = fileSha
            )
            mergedCount += 1
        }

        TaskReporter.files(ProgressPhase.Merge, processed, strippedFiles.size)
        if (mergedCount == 0) {
            throw ArchiveValidationException("增量补丁包中未检测到有效的本地化 JSON 文件")
        }

        // 替换或同步更新底包 Info/version.json，使 MEOWPHISTO 用户持续追增量时版本信息与公告同步步进
        val versionEntry = strippedFiles.entries.firstOrNull { (k, _) ->
            k.equals("Info/version.json", ignoreCase = true)
        }
        val parsedInfo = versionEntry?.let { parseVersionJsonFile(it.value) }
        val sanitizedFallbackVer = fallbackVersion?.trim()?.takeIf { it.isNotEmpty() }?.let(::sanitizeVersionSegment)
        val effectiveVersion = parsedInfo?.versionString ?: sanitizedFallbackVer ?: oldVersion
        val effectiveVersionLong = parsedInfo?.versionLong ?: effectiveVersion.toLongOrNull()
        val effectiveNotice = when {
            !parsedInfo?.notice.isNullOrBlank() -> parsedInfo!!.notice
            !fallbackNotice.isNullOrBlank() -> fallbackNotice.trim()
            else -> existingNotice
        }

        val infoDest = basePatchDir.resolve("info/version.json")
        infoDest.parent.createDirectories()
        if (versionEntry != null) {
            val tmpInfo = infoDest.resolveSibling("version.json.tmp")
            Files.copy(versionEntry.value, tmpInfo, StandardCopyOption.REPLACE_EXISTING)
            Files.move(tmpInfo, infoDest, StandardCopyOption.REPLACE_EXISTING)
        } else if (sanitizedFallbackVer != null) {
            val infoJson = JSONObject().apply {
                if (effectiveVersionLong != null) {
                    put("version", effectiveVersionLong)
                } else {
                    put("version", effectiveVersion)
                }
                if (effectiveNotice.isNotEmpty()) {
                    put("notice", effectiveNotice)
                }
            }
            val tmpInfo = infoDest.resolveSibling("version.json.tmp")
            Files.write(tmpInfo, infoJson.toString(2).toByteArray(Charsets.UTF_8))
            Files.move(tmpInfo, infoDest, StandardCopyOption.REPLACE_EXISTING)
        }

        TaskReporter.stage(ProgressPhase.PatchManifest)
        val sortedEntries = if (last) entryMap.values.sortedBy { it.targetPath } else entryMap.values.toList()
        val newArchiveSha = if (!last) "" else MessageDigest.getInstance("SHA-256").run {
            sortedEntries.forEach { entry ->
                update("${entry.targetPath}:${entry.sha256}\n".toByteArray(Charsets.UTF_8))
            }
            digest().joinToString("") { "%02x".format(it) }
        }

        val updatedManifest = PatchManifest(
            requestedVersion = effectiveVersion,
            archiveVersion = effectiveVersionLong,
            archiveSha256 = newArchiveSha,
            archiveFileCount = maxOf(baseManifest.archiveFileCount, sortedEntries.size),
            extractedFileCount = sortedEntries.size,
            entries = sortedEntries
        )
        if (last) Files.write(baseManifestFile, updatedManifest.toJson().toByteArray(Charsets.UTF_8))

        val updatedMeta = Properties().apply {
            setProperty("version", effectiveVersion)
            setProperty("notice", effectiveNotice)
            setProperty("sourceLabel", sourceLabel)
            setProperty("customFontName", preservedFontName)
        }
        val tmpMeta = existingMetaFile.resolveSibling("${ContainerPatchInstaller.LOCAL_PACK_META_FILE}.tmp")
        tmpMeta.outputStream().use { out ->
            updatedMeta.store(out, "Limbus local pack metadata")
        }
        Files.move(tmpMeta, existingMetaFile, StandardCopyOption.REPLACE_EXISTING)

        val digest = archiveHash ?: MessageDigest.getInstance("SHA-256").run {
            strippedFiles.toSortedMap().forEach { (name, file) -> update("$name:${sha256(file)}\n".toByteArray()) }
            digest().joinToString("") { "%02x".format(it) }
        }
        val stamp = patchStamp(effectiveVersion)
        val existing = history.applied.filterNot { it.version == effectiveVersion }
        // A manual out-of-order import invalidates subsequent overlays even if their hashes match.
        val retained = if (stamp == null) emptyList() else existing.filter { (patchStamp(it.version) ?: 0) < stamp }
        history.copy(applied = retained + AppliedPatch(effectiveVersion, digest, sourceLabel)).save(basePatchDir)

        return LocalImportResult(
            extraction = ExtractionResult(outputDirectory = basePatchDir, manifest = updatedManifest),
            version = effectiveVersion,
            notice = effectiveNotice,
            customFontInstalled = false,
            customFontName = preservedFontName,
            sourceLabel = sourceLabel,
            isIncrementalMerge = true,
            mergedJsonCount = mergedCount,
            previousVersion = oldVersion
        )
    }

    private fun readHistory(dir: Path, version: String): IncrementalHistory {
        val meta = dir.resolve(ContainerPatchInstaller.LOCAL_PACK_META_FILE)
        val props = Properties()
        if (meta.isRegularFile()) meta.inputStream().use(props::load)
        return IncrementalHistory.read(dir, version, props.getProperty("sourceLabel", "零协会汉化"))
    }

    internal fun catchUp(
        base: Path,
        catalog: IncrementalCatalog,
        client: MultiSourceGitHubClient
    ): LocalImportResult {
        val original = PatchManifest.fromJson(String(Files.readAllBytes(base.resolve("manifest.json")), Charsets.UTF_8))
        val plan = catalog.plan(readHistory(base, original.requestedVersion), original.requestedVersion)
        require(plan.canApply) { plan.description }
        val target = patchCacheRoot.resolve(catalog.latest.normalizedVersion)
        require(base == target || !target.exists()) { "已缓存同版本的其他底包，请先在汉化包管理中切换或移除该包" }
        val count = plan.pending.size
        val downloads = cacheRoot.resolve("incremental-downloads")
        val files = plan.pending.mapIndexed { index, release ->
            TaskReporter.patchStep(ProgressPhase.Download, index, count) {
                val file = client.downloadAsset(release, downloads.resolve(release.normalizedVersion)).file
                val digest = sha256(file)
                require(release.sha256 == null || digest == release.sha256) { "增量包摘要校验失败" }
                require(release.sizeBytes == null || Files.size(file) == release.sizeBytes) { "增量包大小不符" }
                file.toFile() to digest
            }
        }
        TaskReporter.stage(ProgressPhase.Verify)
        return stagedMerge(base) { staged ->
            var total = 0
            var result: LocalImportResult? = null
            val unpack = cacheRoot.resolve("incremental-unpack")
            try {
                plan.pending.forEachIndexed { index, release ->
                    val (file, digest) = files[index]
                    val merged = TaskReporter.patchStep(ProgressPhase.Merge, index, count) {
                        resetDirectory(unpack)
                        if (isSevenZArchive(file, release.assetName)) extractSevenZToDirectory(file, unpack)
                        else extractZipToDirectory(file, unpack)
                        val entries = collectStrippedFiles(unpack)
                        val info = entries.entries.firstOrNull { it.key.equals("Info/version.json", true) }
                        if (info != null) {
                            val version = parseVersionJsonFile(info.value)?.versionString
                            require(version == release.normalizedVersion) { "增量包内版本与 ${release.tagName} 不符，请重新检查" }
                        }
                        mergeOne(entries, staged, release.normalizedVersion, null,
                            "MEOWPHISTO 增量补丁 (${release.tagName})", digest,
                            previous = result?.extraction?.manifest ?: original, last = index == count - 1)
                    }
                    total += merged.mergedJsonCount
                    result = merged
                }
            } finally {
                deleteQuietly(unpack)
            }
            checkNotNull(result).copy(previousVersion = original.requestedVersion, mergedJsonCount = total)
        }
    }

    private fun stagedMerge(base: Path, work: (Path) -> LocalImportResult): LocalImportResult {
        IncrementalCommit.recover(cacheRoot)
        require(base.parent == patchCacheRoot && base.resolve("manifest.json").isRegularFile()) {
            "请选择已导入的全量汉化底包"
        }
        val staged = cacheRoot.resolve("incremental-staging")
        resetDirectory(staged)
        try {
            // JSON files are only ever replaced by rename. Link the unchanged data when supported,
            // but always copy writable metadata so an aborted batch cannot affect the live pack.
            var linkSupported = true
            Files.walk(base).use { paths ->
                paths.forEach { src ->
                    val dst = staged.resolve(base.relativize(src))
                    if (src.isDirectory()) {
                        dst.createDirectories()
                    } else {
                        if (linkSupported && src.startsWith(base.resolve("files"))) {
                            if (runCatching { Files.createLink(dst, src) }.isSuccess) return@forEach
                            linkSupported = false
                        }
                        Files.copy(src, dst)
                    }
                }
            }
            val result = work(staged)
            val manifest = result.extraction.manifest
            manifest.entries.forEachIndexed { index, entry ->
                TaskReporter.files(ProgressPhase.PatchManifest, index, manifest.entries.size)
                val file = staged.resolve(entry.cachePath).normalize()
                require(file.startsWith(staged) && file.isRegularFile() && Files.size(file) == entry.size &&
                    sha256(file) == entry.sha256) { "汉化文件校验失败：${entry.targetPath}，请重新导入全量包" }
            }
            TaskReporter.files(ProgressPhase.PatchManifest, manifest.entries.size, manifest.entries.size)
            val dest = IncrementalCommit.publish(cacheRoot, base, staged, result.version)
            return result.copy(extraction = ExtractionResult(dest, manifest))
        } finally {
            deleteQuietly(staged)
        }
    }

    private fun hasAnyCachedPatch(): Boolean {
        if (!patchCacheRoot.isDirectory()) return false
        return Files.list(patchCacheRoot).use { stream ->
            stream.anyMatch { it.isDirectory() && it.resolve("manifest.json").isRegularFile() }
        }
    }

    private fun computeDirectoryQuickSignature(dir: File): String? {
        val versionFile = File(dir, "Info/version.json").takeIf { it.isFile }
            ?: dir.listFiles()?.firstOrNull { it.isDirectory }?.let { File(it, "Info/version.json") }?.takeIf { it.isFile }
        var jsonCount = 0
        var maxMtime = 0L
        dir.walkTopDown().maxDepth(4).forEach { f ->
            if (f.isFile && f.name.endsWith(".json", ignoreCase = true)) {
                jsonCount += 1
                if (f.lastModified() > maxMtime) maxMtime = f.lastModified()
            }
        }
        if (jsonCount == 0) return null
        val verText = versionFile?.let { runCatching { it.readText(Charsets.UTF_8).trim() }.getOrNull() }.orEmpty()
        return "${verText.hashCode()}:$jsonCount:$maxMtime"
    }

    private fun extractZipToDirectory(archiveFile: File, targetRoot: Path) {
        var totalBytes = 0L
        var count = 0
        // Track entries consumed, including skipped metadata. Keep the streaming
        // reader and its validation even when the central directory is unavailable.
        val totalEntries = runCatching { java.util.zip.ZipFile(archiveFile).use { it.size() } }.getOrDefault(0)
        TaskReporter.files(ProgressPhase.Extract, 0, totalEntries)
        var processed = 0
        ZipInputStream(BufferedInputStream(archiveFile.inputStream())).use { zis ->
            while (true) {
                val entry = zis.nextEntry ?: break
                TaskReporter.files(ProgressPhase.Extract, processed++, totalEntries)
                if (entry.isDirectory) continue
                val rawName = entry.name.replace('\\', '/')
                if (rawName.startsWith("__MACOSX/", ignoreCase = true)) continue
                val safeRel = normalizeSafeRelativePath(rawName)
                    ?: throw ArchiveValidationException("压缩包含有不安全路径: $rawName")
                val lower = safeRel.lowercase(Locale.ROOT)
                if (!lower.endsWith(".json") && !lower.endsWith(".ttf") && !lower.endsWith("license")) {
                    continue
                }
                count += 1
                if (count > MAX_ARCHIVE_FILES) {
                    throw ArchiveValidationException("压缩包文件数量超过上限 ($MAX_ARCHIVE_FILES)")
                }
                val dest = targetRoot.resolve(safeRel)
                dest.parent.createDirectories()
                val maxSingle = if (lower.endsWith(".ttf")) MAX_FONT_FILE_BYTES else MAX_JSON_FILE_BYTES
                BufferedOutputStream(dest.outputStream()).use { output ->
                    totalBytes += copyBounded(zis, output, maxSingle, safeRel)
                }
                if (totalBytes > MAX_TOTAL_UNCOMPRESSED_BYTES) {
                    throw ArchiveValidationException("解压总大小超过上限")
                }
            }
            TaskReporter.files(ProgressPhase.Extract, processed, totalEntries)
        }
    }

    private fun extractSevenZToDirectory(archiveFile: File, targetRoot: Path) {
        var totalBytes = 0L
        var count = 0
        val buffer = ByteArray(64 * 1024)
        SevenZFile.builder().setFile(archiveFile).get().use { sevenZ ->
            val totalEntries = sevenZ.entries.count()
            var processed = 0
            TaskReporter.files(ProgressPhase.Extract, 0, totalEntries)
            while (true) {
                val entry = sevenZ.nextEntry ?: break
                TaskReporter.files(ProgressPhase.Extract, processed++, totalEntries)
                if (entry.isDirectory) continue
                val rawName = entry.name.replace('\\', '/')
                if (rawName.startsWith("__MACOSX/", ignoreCase = true)) continue
                val safeRel = normalizeSafeRelativePath(rawName)
                    ?: throw ArchiveValidationException("7z 压缩包含有不安全路径: $rawName")
                val lower = safeRel.lowercase(Locale.ROOT)
                if (!lower.endsWith(".json") && !lower.endsWith(".ttf") && !lower.endsWith("license")) {
                    continue
                }
                count += 1
                if (count > MAX_ARCHIVE_FILES) {
                    throw ArchiveValidationException("7z 压缩包文件数量超过上限 ($MAX_ARCHIVE_FILES)")
                }
                val maxSingle = if (lower.endsWith(".ttf")) MAX_FONT_FILE_BYTES else MAX_JSON_FILE_BYTES
                val dest = targetRoot.resolve(safeRel)
                dest.parent.createDirectories()
                var written = 0L
                BufferedOutputStream(dest.outputStream()).use { output ->
                    while (true) {
                        val r = sevenZ.read(buffer)
                        if (r <= 0) break
                        written += r
                        if (written > maxSingle) {
                            throw ArchiveValidationException("单个文件超过大小限制: $safeRel")
                        }
                        output.write(buffer, 0, r)
                    }
                }
                totalBytes += written
                if (totalBytes > MAX_TOTAL_UNCOMPRESSED_BYTES) {
                    throw ArchiveValidationException("7z 解压总大小超过上限")
                }
            }
            TaskReporter.files(ProgressPhase.Extract, processed, totalEntries)
        }
    }

    private fun isSevenZArchive(file: File, nameHint: String): Boolean {
        if (nameHint.endsWith(".7z", ignoreCase = true)) return true
        val header = ByteArray(6)
        val read = runCatching {
            file.inputStream().use { it.read(header) }
        }.getOrDefault(0)
        return read == 6 &&
            header[0] == 0x37.toByte() &&
            header[1] == 0x7A.toByte() &&
            header[2] == 0xBC.toByte() &&
            header[3] == 0xAF.toByte() &&
            header[4] == 0x27.toByte() &&
            header[5] == 0x1C.toByte()
    }

    private fun detectPackRootPrefix(paths: Collection<String>): String {
        // 1. 优先以 Info/version.json 定位根前缀
        for (p in paths) {
            val lower = p.lowercase(Locale.ROOT)
            if (lower == "info/version.json") return ""
            if (lower.endsWith("/info/version.json")) {
                return p.substring(0, p.length - "Info/version.json".length)
            }
        }
        // 2. 其次以典型子目录或核心表 Skills.json 定位根前缀
        val markers = listOf(
            "storydata/",
            "personalityvoicedlg/",
            "egovoicedig/",
            "battleannouncerdlg/",
            "bgmlyrics/",
            "rpgsystem/",
            "skills.json"
        )
        for (p in paths) {
            val lower = p.lowercase(Locale.ROOT)
            for (marker in markers) {
                if (lower.startsWith(marker)) return ""
                val idx = lower.indexOf("/$marker")
                if (idx >= 0) {
                    return p.substring(0, idx + 1)
                }
            }
        }
        return ""
    }

    private fun selectBestFontEntry(files: Map<String, Path>): Map.Entry<String, Path>? {
        val ttfEntries = files.entries.filter { it.key.endsWith(".ttf", ignoreCase = true) }
        if (ttfEntries.isEmpty()) return null
        return ttfEntries.firstOrNull {
            it.key.replace('\\', '/').lowercase(Locale.ROOT).startsWith("font/context/")
        } ?: ttfEntries.firstOrNull {
            it.key.replace('\\', '/').lowercase(Locale.ROOT).startsWith("font/")
        } ?: ttfEntries.first()
    }

    private fun stripLanguageFolderAndFilePrefix(relPath: String): String {
        var cleaned = relPath.replace('\\', '/').trimStart('/')
        val lower = cleaned.lowercase(Locale.ROOT)
        for (folderPrefix in listOf("localize/en/", "localize/jp/", "localize/kr/", "en/", "jp/", "kr/")) {
            if (lower.startsWith(folderPrefix)) {
                cleaned = cleaned.substring(folderPrefix.length)
                break
            }
        }
        val slash = cleaned.lastIndexOf('/')
        val dir = if (slash >= 0) cleaned.substring(0, slash + 1) else ""
        val name = if (slash >= 0) cleaned.substring(slash + 1) else cleaned
        val baseName = LANG_FILE_PREFIX_REGEX.replace(name, "")
        return dir + baseName
    }

    private fun withEnglishPrefix(cleanRelPath: String): String {
        val slash = cleanRelPath.lastIndexOf('/')
        val dir = if (slash >= 0) cleanRelPath.substring(0, slash + 1) else ""
        val name = if (slash >= 0) cleanRelPath.substring(slash + 1) else cleanRelPath
        return dir + if (name.startsWith("EN_")) name else "EN_$name"
    }

    private fun normalizeSafeRelativePath(path: String): String? {
        if (path.startsWith("/") || path.startsWith("\\") || path.contains('\u0000')) {
            return null
        }
        val parts = mutableListOf<String>()
        path.replace('\\', '/').split('/').forEach { part ->
            when (part) {
                "", "." -> Unit
                ".." -> {
                    if (parts.isEmpty()) return null
                    parts.removeAt(parts.lastIndex)
                }
                else -> parts += part
            }
        }
        return parts.takeIf { it.isNotEmpty() }?.joinToString("/")
    }

    private fun sanitizeVersionSegment(raw: String): String =
        raw.replace(Regex("[^a-zA-Z0-9._-]"), "_").take(64).takeUnless { it.isBlank() || it == "." || it == ".." } ?: "local"

    private fun copyBounded(
        input: InputStream,
        output: java.io.OutputStream,
        maxBytes: Long,
        label: String
    ): Long {
        val buffer = ByteArray(64 * 1024)
        var total = 0L
        while (true) {
            val r = input.read(buffer)
            if (r < 0) break
            total += r
            if (total > maxBytes) {
                throw ArchiveValidationException("$label 超过允许大小上限")
            }
            output.write(buffer, 0, r)
        }
        return total
    }

    private fun queryDisplayName(context: Context, uri: Uri): String? =
        runCatching {
            context.contentResolver.query(uri, arrayOf(android.provider.OpenableColumns.DISPLAY_NAME), null, null, null)
                ?.use { cursor ->
                    if (cursor.moveToFirst()) cursor.getString(0) else null
                }
        }.getOrNull()

    private fun sha256(path: Path): String {
        val digest = MessageDigest.getInstance("SHA-256")
        path.inputStream().use { input ->
            val buf = ByteArray(64 * 1024)
            while (true) {
                val r = input.read(buf)
                if (r < 0) break
                digest.update(buf, 0, r)
            }
        }
        val hex = "0123456789abcdef"
        return buildString(64) {
            for (byte in digest.digest()) {
                append(hex[(byte.toInt() and 255) ushr 4])
                append(hex[byte.toInt() and 15])
            }
        }
    }

    private fun resetDirectory(path: Path) {
        deleteQuietly(path)
        path.createDirectories()
    }

    @OptIn(ExperimentalPathApi::class)
    private fun deleteQuietly(path: Path) {
        runCatching {
            if (path.exists()) {
                path.deleteRecursively()
            }
        }
    }

    companion object {
        const val DROP_IN_PUBLIC_SUBDIR = "LimbusLocalizer"
        const val DROP_IN_DIR_NAME = "DropIn_Lang_Pack"
        const val CUSTOM_FONT_FILE_NAME = "CustomChineseFont.ttf"
        private const val DROP_IN_README_NAME = "使用说明_将汉化包ZIP或7Z放入此处即可选择导入.txt"
        private const val PREFS_NAME = "limbuspe_local_pack"
        private const val KEY_LAST_DROPIN_DIR_SIG = "last_dropin_dir_sig"
        private const val PINNED_PATCH_FILE = "pinned_patch.name"
        private const val HEURISTIC_FULL_BASE_MIN_JSON_COUNT = 500
        private const val HEURISTIC_PATCH_MAX_JSON_COUNT = 200
        private const val MAX_ARCHIVE_FILES = 6_000
        private const val MAX_JSON_FILE_BYTES = 16L * 1024L * 1024L
        private const val MAX_FONT_FILE_BYTES = 64L * 1024L * 1024L
        private const val MAX_ARCHIVE_BYTES = 256L * 1024L * 1024L
        private const val MAX_TOTAL_UNCOMPRESSED_BYTES = 256L * 1024L * 1024L
        // 仅剥离官方全大写语言前缀，避免误剥 `kr_settings-ui-donttranslate.json` 中的小写 `kr_`。
        private val LANG_FILE_PREFIX_REGEX = Regex("^(EN|JP|KR)_")
    }
}
