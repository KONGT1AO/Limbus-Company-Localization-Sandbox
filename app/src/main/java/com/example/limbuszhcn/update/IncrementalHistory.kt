package com.example.limbuszhcn.update

import org.json.JSONArray
import org.json.JSONObject
import java.nio.file.Files
import java.nio.file.Path
import java.time.LocalDate
import java.time.format.DateTimeFormatter
import java.util.Locale

// 一律比较日历日期与同日序号。八位日期没有序号，排在同日 01 前。
internal fun patchStamp(raw: String): Long? {
    val value = TranslationSourceUpdatePolicy.normalizeVersion(raw)
    if (value.length !in 8..12 || !value.startsWith("20") || !value.all { it in '0'..'9' }) return null
    val day = value.take(8)
    if (runCatching { LocalDate.parse(day, DateTimeFormatter.BASIC_ISO_DATE) }.isFailure) return null
    return day.toLong() * 10000 + (value.drop(8).toIntOrNull() ?: 0)
}

data class AppliedPatch(val version: String, val sha256: String, val source: String)

/** Stored with this pack, never shared between packs or inferred from the active game index. */
data class IncrementalHistory(
    val baseVersion: String,
    val baseSource: String,
    val applied: List<AppliedPatch> = emptyList(),
    val incomplete: Boolean = false
) {
    internal fun save(dir: Path) {
        val patches = JSONArray()
        applied.forEach {
            patches.put(JSONObject().put("version", it.version).put("sha256", it.sha256).put("source", it.source))
        }
        val json = JSONObject().put("baseVersion", baseVersion).put("baseSource", baseSource)
            .put("incomplete", incomplete).put("applied", patches)
        Files.write(dir.resolve(FILE), json.toString().toByteArray())
    }

    companion object {
        private const val FILE = "incremental-history.json"

        internal fun read(dir: Path, version: String, source: String): IncrementalHistory {
            val path = dir.resolve(FILE)
            if (!Files.exists(path)) {
                val legacy = source.contains("增量")
                return IncrementalHistory(version, if (legacy) "旧版底包来源未知" else source, incomplete = legacy)
            }
            try {
                val obj = JSONObject(String(Files.readAllBytes(path), Charsets.UTF_8))
                val array = obj.getJSONArray("applied")
                val patches = (0 until array.length()).map {
                    val item = array.getJSONObject(it)
                    AppliedPatch(item.getString("version"), item.getString("sha256"), item.getString("source"))
                }
                return IncrementalHistory(obj.getString("baseVersion"), obj.getString("baseSource"),
                    patches, obj.getBoolean("incomplete"))
            } catch (e: Exception) {
                throw ArchiveValidationException("增量记录读取失败，请重新导入全量底包")
            }
        }
    }
}

data class IncrementalPlan(
    val pending: List<GitHubPackReleaseInfo>,
    val description: String,
    val blocked: Boolean = false
) {
    val canApply get() = !blocked && pending.isNotEmpty()
}

data class IncrementalCatalog(
    val patches: List<GitHubPackReleaseInfo>,
    val missing: Set<String> = emptySet(),
    val fullSize: Long? = null
) {
    val latest get() = patches.last()

    fun plan(history: IncrementalHistory, current: String): IncrementalPlan {
        val floor = patchStamp(history.baseVersion) ?: history.applied.firstOrNull()?.let { patchStamp(it.version) }
        val currentStamp = patchStamp(current)
        val target = checkNotNull(patchStamp(latest.normalizedVersion))
        val warning = when {
            history.incomplete -> "旧版叠加记录不完整，仅补齐已知起点之后的补丁。建议重新导入全量包校准。"
            floor == null -> "底包缺少可比较的日期，仅可手动叠加最新一期。"
            else -> ""
        }
        fun blocked(reason: String) = IncrementalPlan(emptyList(), reason, true)
        if (floor != null && missing.any { (patchStamp(it) ?: Long.MAX_VALUE) > floor }) {
            return blocked("历史补丁缺失，请刷新或重新导入最新全量包。")
        }
        val recorded = history.applied.associateBy { patchStamp(it.version) }
        val eligible = if (floor == null) listOf(latest) else patches.filter {
            checkNotNull(patchStamp(it.normalizedVersion)) > floor
        }
        // 从第一个缺口起重放后续补丁，防止旧文件覆盖已单独导入的新版文件。
        val pending = eligible.dropWhile { release ->
            val installed = recorded[patchStamp(release.normalizedVersion)]
            installed != null && (release.sha256?.let { installed.sha256 == it }
                ?: (installed.source == "MEOWPHISTO 增量补丁 (${release.tagName})"))
        }
        if (currentStamp != null && currentStamp > target && floor != null) {
            return blocked("当前底包已高于可用补丁版本，无需降级。$warning")
        }
        val description = if (pending.isEmpty()) {
            "暂无待补齐的增量包。"
        } else {
            val size = pending.takeIf { list -> list.all { it.sizeBytes != null } }?.sumOf { it.sizeBytes!! }
            val estimate = if (size == null) "" else String.format(Locale.ROOT, "，约 %.1f KiB", size / 1024.0)
            val suggest = if (size != null && fullSize != null && size >= fullSize) "建议直接更新全量包。" else ""
            "待叠加 ${pending.size} 期$estimate。$suggest"
        }
        return IncrementalPlan(pending, description + warning)
    }
}
