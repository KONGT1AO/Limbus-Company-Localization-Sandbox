package com.example.limbuszhcn.container

/**
 * 统一管理可进入运行时汉化索引的显示文本字段与文本质量规则。
 *
 * 编译器和补丁收集器共用该策略，避免一端已收集字段、另一端却没有生成术语或索引。
 * native 运行时保留同名白名单，用于反射处理 `TextData_*` 对象字段。
 */
internal object TranslationTextPolicy {
    /**
     * 已确认只承载玩家可见文本的 JSON 字段。
     *
     * 标识符、模型、语音、图标和颜色等元数据不得加入该集合。
     */
    val DISPLAY_FIELDS: Set<String> = setOf(
        "content", "dialog", "dlg", "teller", "speaker", "displayName", "statText",
        "goalDescription1", "goalDescription2", "goalDescription3", "goalDescription4",
        "goalDescription5", "goalDescription6", "goalDescription7", "goalDescription8",
        "name", "nameWithTitle", "nickName", "longName", "specialName",
        "shortName", "abName", "abnormalityName", "panicName", "skinItemTitle",
        "desc", "description", "simpleDesc", "summary", "flavor", "rawDesc", "behaveDesc",
        "eventDesc", "prevDesc", "subDesc", "successDesc", "failureDesc",
        "message", "messageDesc", "result", "panicDescription",
        "lowMoraleDescription", "skinItemDesc", "acquisitionMethod",
        "title", "oneLineTitle", "place", "codeName", "clue", "sentence",
        "text", "subText", "mainText", "story",
        "openCondition", "openConditionNumber", "relatedChapterText", "askLevelUp",
        "company", "area", "chapter", "chapterNumber", "chaptertitle", "parttitle",
        "timeline", "teacher", "add", "min", "variation", "variation2"
    )

    /**
     * 允许生成上下文无关短术语的字段。
     *
     * 剧情和长描述只能走完整文本映射，避免其中偶然出现的短句污染其他页面。
     */
    private val TERM_FIELDS: Set<String> = setOf(
        "content", "name", "shortName", "abName", "title", "summary"
    )

    /**
     * 允许从逐行结构中派生“命中时、使用时”等前置条件的说明字段。
     *
     * 派生结果仍来自同一条日中配对记录，不维护独立译名表。
     */
    private val STRUCTURED_DESCRIPTION_FIELDS: Set<String> = setOf(
        "desc", "description", "simpleDesc", "rawDesc", "behaveDesc",
        "eventDesc", "subDesc", "successDesc", "failureDesc"
    )

    /** 这些目录承载对白、歌词或语音正文，其中的短句只保留完整文本映射。 */
    private val NARRATIVE_DIRECTORIES: Set<String> = setOf(
        "storydata", "bgmlyrics", "personalityvoicedlg", "egovoicedig",
        "battleannouncerdlg", "battlespeechbubbledlg"
    )

    /** 同类资源也可能位于语言根目录；按资源族识别，避免误伤 StoryDungeonUI 等界面表。 */
    private val NARRATIVE_FILE_PREFIXES: Set<String> = setOf(
        "bgmlyrics_", "voice_", "egovoice", "personalityvoicedlg",
        "battleannouncerdlg", "battlespeechbubbledlg"
    )

    /**
     * 这些表把普通词用作局部评级或状态值，不能提升成跨页面短术语。
     * 例如 ProjectGS 的“最高”表示课程评级，而战斗文本中的“最高”表示数值最高。
     */
    private val NON_TERM_FILE_PREFIXES: Set<String> = setOf("projectgs")

    /**
     * 无假名纯汉字的技能、被动与 E.G.O 饰品 `name` 字段常含“集中”“回避”“切断”等中日同形词，
     * 仅应参与全文/上下文精确映射，不得整串提升为跨页面嵌入短术语（仅允许派生其中的 `[...]` 标签）。
     * 含日文假名的实体名称与中文语料零碰撞，仍允许进入嵌入术语以支持事件饰品等动态拼接文案。
     */
    private val NON_EMBEDDED_ENTITY_NAME_PREFIXES: Set<String> = setOf(
        "skills", "passives", "egogift"
    )

    private val RICH_TEXT_TAG = Regex("<[^>]+>")

    /**
     * 判断字段能否作为玩家可见文本进入运行时索引。
     *
     * @param field JSON 字段名。
     * @return 字段已通过显式显示文本审查时返回 `true`。
     */
    fun isDisplayField(field: String): Boolean = field in DISPLAY_FIELDS

    /**
     * 判断字段是否适合派生可跨页面使用的短术语。
     *
     * @param field JSON 字段名。
     * @return 字段同时属于显示文本与受控术语来源时返回 `true`。
     */
    fun isTermField(field: String): Boolean = field in TERM_FIELDS && isDisplayField(field)

    /**
     * 判断字段及其资源来源是否允许派生跨页面的短术语。
     *
     * 剧情、歌词和语音也使用 `content`，但其中的“子。”等对白不能当成通用术语，
     * 否则会改写其他译文中的同形片段。限制只影响短术语，完整文本仍正常收集。
     *
     * @param path 日文源资源的相对或绝对路径，兼容正斜杠和反斜杠。
     * @param field 已收集的显示字段名。
     * @return 字段适合短术语且不属于叙述正文时返回 `true`。
     */
    fun isTermSource(path: String, field: String): Boolean {
        if (!isTermField(field)) return false
        if (field != "content") return true
        val segments = path.replace('\\', '/').lowercase().split('/')
        val narrativeDirectory = segments.dropLast(1).any { it in NARRATIVE_DIRECTORIES }
        val fileName = segments.last().removePrefix("jp_")
        return !narrativeDirectory &&
            NARRATIVE_FILE_PREFIXES.none { prefix -> fileName.startsWith(prefix) } &&
            NON_TERM_FILE_PREFIXES.none { prefix -> fileName.startsWith(prefix) }
    }

    /**
     * 判断文本在剥离富文本控制标签后是否包含日文平假名或片假名。
     *
     * @param value 待检测字符串。
     * @return 包含日文假名字符时返回 `true`。
     */
    fun containsJapaneseKana(value: String): Boolean {
        val visible = RICH_TEXT_TAG.replace(value, "")
        return visible.any { character ->
            character in '\u3040'..'\u30ff' ||
                character in '\u31f0'..'\u31ff' ||
                character in '\uff66'..'\uff9f'
        }
    }

    /**
     * 判断该记录的 `name` 字段是否应仅作为实体精确/上下文名称处理，只允许派生内部 `[...]` 标签，
     * 不允许把整个实体名称放入全局子串短术语表。
     *
     * 分类表（如 `egogiftcategory`）及包含日文假名的实体名称不在拦截之列。
     */
    fun isEntityNameOnlySource(path: String, field: String, source: String = ""): Boolean {
        if (field != "name") return false
        val fileName = path.replace('\\', '/')
            .substringAfterLast('/')
            .lowercase()
            .removePrefix("jp_")
            .removePrefix("en_")
            .removePrefix("kr_")
        if (fileName.startsWith("egogiftcategory")) return false
        if (NON_EMBEDDED_ENTITY_NAME_PREFIXES.none { prefix -> fileName.startsWith(prefix) }) {
            return false
        }
        if (source.isNotEmpty() && containsJapaneseKana(source)) return false
        return true
    }

    /**
     * 判断资源是否为可提供稳定关键词 ID 的词典。
     *
     * 这些表同时包含 `id` 与 `name`，可在每次汉化包更新时自动生成
     * `id -> 中文名称` 映射，不依赖宿主维护固定词表。
     *
     * @param path 日文源资源的相对或绝对路径。
     * @return 属于战斗关键词或状态词典时返回 `true`。
     */
    fun isKeywordDictionarySource(path: String): Boolean {
        val fileName = path.replace('\\', '/').substringAfterLast('/')
            .lowercase()
            .removePrefix("en_")
            .removePrefix("jp_")
        return fileName.startsWith("bufs") || fileName.startsWith("battlekeywords")
    }

    /**
     * 判断字段是否适合按相同行号派生格式化后的前置条件术语。
     *
     * @param field JSON 字段名。
     * @return 字段属于结构化说明文本时返回 `true`。
     */
    fun isStructuredDescriptionField(field: String): Boolean =
        field in STRUCTURED_DESCRIPTION_FIELDS && isDisplayField(field)

    /**
     * 判断文本是否不存在可确定的编码损坏。
     *
     * 这里只拦截 Unicode 替换字符、DEL/C1 与除换行、回车、制表符之外的 C0 控制字符。
     * 不根据自然语言内容猜测错译，避免把剧情中的符号、箭头或故意乱码误删。
     *
     * @param value 待写入索引的日文原文或中文译文。
     * @return 文本可安全转换为 IL2CPP UTF-16 字符串时返回 `true`。
     */
    fun isUsableDisplayText(value: String): Boolean = value.none { character ->
        character == '\uFFFD' ||
            (character.code < 0x20 && character != '\n' && character != '\r' && character != '\t') ||
            character.code in 0x7F..0x9F
    }

    /**
     * 判断去标签后的文本是否为纯数字或纯数字编号（如 `"00"`、`"00-00-00"`、`"12:30"`）。
     *
     * 这类编号不得进入全局无上下文映射表，避免 `AbnormalityGuides` 的 `"00" -> "00-00-00"`
     * 误伤放映厅序章序号等界面数字；其精确上下文条目仍可保留在 `contextEntries` 中。
     */
    fun isNumericCodeOnlyText(value: String): Boolean {
        val visible = RICH_TEXT_TAG.replace(value, "").trim()
        if (visible.isEmpty()) return false
        var hasDigit = false
        for (character in visible) {
            when {
                character in '0'..'9' -> hasDigit = true
                character.isWhitespace() || character in NUMERIC_CODE_SEPARATORS -> Unit
                else -> return false
            }
        }
        return hasDigit
    }

    /**
     * 判断译文是否属于“日文原文不含韩文，但汉化包漏翻残留韩文谚文”的脏数据。
     *
     * 仅拦截译文去标签后含韩文且无中文汉字（如 `"늑대"`、`"버프 이름"`）或韩文字符数
     * 严格大于汉字数（如 `"[未使用] 여기까지..."`）的条目，从而 100% 保留包含
     * `"하나协会"` 等专有名词的正常中文句。
     */
    fun isUntranslatedHangulLeak(source: String, translation: String): Boolean {
        val visibleSource = RICH_TEXT_TAG.replace(source, "")
        if (visibleSource.any(::isHangul)) return false
        val visibleTranslation = RICH_TEXT_TAG.replace(translation, "")
        var hangulCount = 0
        var cjkCount = 0
        for (character in visibleTranslation) {
            when {
                isHangul(character) -> hangulCount += 1
                isCjkIdeograph(character) -> cjkCount += 1
            }
        }
        return hangulCount > 0 && (cjkCount == 0 || hangulCount > cjkCount)
    }

    private fun isHangul(character: Char): Boolean =
        character in '\uAC00'..'\uD7A3' ||
            character in '\u1100'..'\u11FF' ||
            character in '\u3130'..'\u318F'

    private fun isCjkIdeograph(character: Char): Boolean =
        character in '\u4E00'..'\u9FFF' || character in '\u3400'..'\u4DBF'

    private val NUMERIC_CODE_SEPARATORS: Set<Char> = setOf(
        '-', '_', '.', '/', ':', ',', '–', '—', '―'
    )
}
