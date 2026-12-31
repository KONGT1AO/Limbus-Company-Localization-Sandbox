package com.example.limbuszhcn.update

/** Extract only the game changes before imposing any display length limit on a Release. */
internal object IncrementalReleaseNotes {
    private val heading = Regex("""^#{1,6}\s+(.+)$""")
    private val bullet = Regex("""^(?:[-*+]|\d+\.)\s+""")
    private val filename = Regex("""`[^`\n]+?\.json`""", RegexOption.IGNORE_CASE)
    private val fileList = Regex("""^(?:`[^`]+\.json`[、， ]*)+(?:及\s*\d+\s*个\S*文件)?(?:（([^）]*)）)?[：:]\s*""")
    private val entryNumber = Regex("""^`#[\d ~#-]+`\s*""")
    private val emptyGroup = Regex("""（[、，\s]*）""")
    private val spaces = Regex(""" {2,}""")
    private val internalId = Regex("""(?:\(|（)`(?:#?\d+|P\d+)`(?:\)|）)""")
    private val counter = Regex("""^(?:新增\s*)?\d+\s*条[：:]\s*""")
    private val technical = Regex("""^(?:新增\s*)?(?:`[^`]+\.json`(?:\s*[、与和]\s*)?)+(?:\s*新增\s*\d+\s*条)?\s*""")
    private val excluded = Regex("""安装教程|安装方法|安装说明|全量包|全量汉化包|存量精修|回炉精修|全库重译|历史重译|重译进度""")

    fun extract(body: String): String {
        val sections = linkedMapOf<String, MutableList<String>>()
        var current: String? = null
        for (raw in body.lineSequence()) {
            val line = raw.trim()
            if (line.isEmpty() || line.startsWith('>')) continue
            val title = heading.matchEntire(line)?.groupValues?.get(1)
            if (title != null) {
                val key = title.removeSurrounding("**").substringBefore('（').substringBefore('(').trim()
                current = when (key) {
                    "本次更新内容", "本次更新", "本期更新", "增量更新内容", "增量更新" -> "本次更新内容"
                    "本次官方资源更新新增内容", "新增内容", "本次新增内容" -> "本次新增内容"
                    "官方存量机制与文案同步", "存量机制与条目同步", "机制与文案修订" -> "机制与文案修订"
                    else -> null
                }
                continue
            }
            if (current == null) continue
            val item = line.replaceFirst(bullet, "")
            if (line == "---" || excluded.containsMatchIn(item.substringBefore('：').removePrefix("**").take(32))) {
                current = null
                continue
            }
            val text = conciseItem(item)
            if (text.isBlank()) continue
            val lines = sections.getOrPut(current) { mutableListOf() }
            if (current == "机制与文案修订" && text.contains('；')) {
                text.split('；').filter { it.isNotBlank() }.forEach { lines.add("- " + it.trim()) }
            } else {
                lines.add("- $text")
            }
        }
        return sections.entries.joinToString("\n\n") { (label, lines) ->
            "### $label\n" + lines.joinToString("\n")
        }
    }

    private fun conciseItem(item: String): String {
        // Keep player-facing mechanics and values even when their bullet starts with filenames.
        val clean = item.replace(internalId, "")
        // A colon inside a quoted E.G.O or event name is part of the title.
        val separator = if (clean.startsWith("**")) clean.indexOf("**：", 2) else -1
        val label = if (separator >= 0) clean.substring(2, separator) else ""
        var detail = if (separator >= 0) clean.substring(separator + 3) else clean
        val filePrefix = fileList.find(detail)
        if (filePrefix != null) {
            val subject = filePrefix.groupValues[1].replaceFirst(entryNumber, "").trim()
            val prefix = if (subject.any { it.isLetter() } && !subject.endsWith("条")) "$subject：" else ""
            detail = prefix + detail.drop(filePrefix.value.length)
        }
        detail = detail.replace("**", "").trim()
        val fromTable = technical.containsMatchIn(detail)
        detail = detail.replaceFirst(technical, "").replace(filename, "").replace(emptyGroup, "")
            .replace(spaces, " ").trim()
        if (fromTable && detail.startsWith("（") && detail.removeSuffix("。").endsWith("）")) {
            detail = detail.removeSuffix("。").removeSurrounding("（", "）").replaceFirst(counter, "")
            if (label.isNotEmpty() && " / " in detail) return label
        }
        if (label.isBlank()) return detail
        if (detail.isBlank() || detail == "。") return label
        // Long enumerations of skills, voices and IDs stay in the full Release.
        if (detail.length > 64 && label.length >= 6 && !label.contains("机制") && !label.contains("修订")) return label
        return "$label：$detail"
    }

    fun forCard(latest: GitHubPackReleaseInfo, pending: List<GitHubPackReleaseInfo>): String {
        if (pending.size <= 1) return (pending.firstOrNull() ?: latest).releaseNotes
        return pending.filter { it.releaseNotes.isNotBlank() }.joinToString("\n\n") { release ->
            "## ${release.tagName}\n${release.releaseNotes}"
        }
    }
}
