package com.example.limbuszhcn.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

internal enum class MarkdownCalloutKind(val label: String) {
    IMPORTANT("重要提示"),
    WARNING("注意事项"),
    CAUTION("警告"),
    NOTE("说明"),
    TIP("小贴士"),
    QUOTE("")
}

internal sealed class MarkdownBlock {
    data class Heading(val level: Int, val text: String) : MarkdownBlock()
    data class BulletItem(val marker: String, val text: String) : MarkdownBlock()
    data class Callout(val kind: MarkdownCalloutKind, val children: List<MarkdownBlock>) : MarkdownBlock()
    data class Paragraph(val text: String) : MarkdownBlock()
    data object Divider : MarkdownBlock()
}

internal sealed class MarkdownInlineSegment {
    data class Plain(val text: String) : MarkdownInlineSegment()
    data class Bold(val text: String) : MarkdownInlineSegment()
    data class Code(val text: String) : MarkdownInlineSegment()
    data class Link(val label: String, val url: String) : MarkdownInlineSegment()
    data class Strike(val text: String) : MarkdownInlineSegment()
}

private val HEADING_REGEX = Regex("^(#{1,6})\\s+(.+)$")
private val UNORDERED_BULLET_REGEX = Regex("^[-*+]\\s+(.+)$")
private val ORDERED_BULLET_REGEX = Regex("^(\\d+\\.)\\s+(.+)$")
private val DIVIDER_REGEX = Regex("^(-{3,}|\\*{3,}|_{3,})$")
private val CALLOUT_TAG_REGEX = Regex("^\\[!(IMPORTANT|NOTE|TIP|WARNING|CAUTION)]\\s*$", RegexOption.IGNORE_CASE)
private val INLINE_TOKEN_REGEX = Regex(
    """`([^`\n]+)`|\*\*([^*\n]+)\*\*|__([^_\n]+)__|~~([^~\n]+)~~|\[([^\]\n]+)]\((https?://[^)\s]+)\)"""
)

/**
 * 将 GitHub Release 常见 Markdown 文本解析为结构化块列表（标题、引用/Callout、列表、分隔线、段落）。
 */
internal fun parseReleaseNotesMarkdown(raw: String): List<MarkdownBlock> {
    val lines = raw.replace("\r\n", "\n").replace('\r', '\n').lines()
    return parseMarkdownLines(lines)
}

private fun parseMarkdownLines(lines: List<String>): List<MarkdownBlock> {
    val blocks = mutableListOf<MarkdownBlock>()
    val paragraphBuffer = mutableListOf<String>()

    fun flushParagraph() {
        if (paragraphBuffer.isNotEmpty()) {
            blocks += MarkdownBlock.Paragraph(paragraphBuffer.joinToString("\n"))
            paragraphBuffer.clear()
        }
    }

    var index = 0
    while (index < lines.size) {
        val trimmed = lines[index].trim()
        if (trimmed.isEmpty()) {
            flushParagraph()
            index += 1
            continue
        }

        // 收集连续以 > 开头的引用/Callout 块
        if (trimmed.startsWith(">")) {
            flushParagraph()
            val quoteLines = mutableListOf<String>()
            while (index < lines.size) {
                val q = lines[index].trim()
                if (!q.startsWith(">")) break
                quoteLines += q.removePrefix(">").removePrefix(" ")
                index += 1
            }
            var kind = MarkdownCalloutKind.QUOTE
            val contentLines = if (quoteLines.isNotEmpty()) {
                val tagMatch = CALLOUT_TAG_REGEX.matchEntire(quoteLines.first().trim())
                if (tagMatch != null) {
                    kind = when (tagMatch.groupValues[1].uppercase()) {
                        "IMPORTANT" -> MarkdownCalloutKind.IMPORTANT
                        "WARNING" -> MarkdownCalloutKind.WARNING
                        "CAUTION" -> MarkdownCalloutKind.CAUTION
                        "NOTE" -> MarkdownCalloutKind.NOTE
                        "TIP" -> MarkdownCalloutKind.TIP
                        else -> MarkdownCalloutKind.QUOTE
                    }
                    quoteLines.drop(1)
                } else {
                    quoteLines
                }
            } else {
                emptyList()
            }
            val children = parseMarkdownLines(contentLines)
            if (children.isNotEmpty()) {
                blocks += MarkdownBlock.Callout(kind = kind, children = children)
            }
            continue
        }

        if (DIVIDER_REGEX.matches(trimmed)) {
            flushParagraph()
            blocks += MarkdownBlock.Divider
            index += 1
            continue
        }

        val headingMatch = HEADING_REGEX.matchEntire(trimmed)
        if (headingMatch != null) {
            flushParagraph()
            blocks += MarkdownBlock.Heading(
                level = headingMatch.groupValues[1].length,
                text = headingMatch.groupValues[2].trim()
            )
            index += 1
            continue
        }

        val unorderedMatch = UNORDERED_BULLET_REGEX.matchEntire(trimmed)
        if (unorderedMatch != null) {
            flushParagraph()
            blocks += MarkdownBlock.BulletItem(
                marker = "•",
                text = unorderedMatch.groupValues[1].trim()
            )
            index += 1
            continue
        }

        val orderedMatch = ORDERED_BULLET_REGEX.matchEntire(trimmed)
        if (orderedMatch != null) {
            flushParagraph()
            blocks += MarkdownBlock.BulletItem(
                marker = orderedMatch.groupValues[1],
                text = orderedMatch.groupValues[2].trim()
            )
            index += 1
            continue
        }

        paragraphBuffer += trimmed
        index += 1
    }

    flushParagraph()
    return blocks
}

/**
 * 解析单段文本中的行内 Markdown 语法（粗体、行内代码、链接、删除线）。
 */
internal fun parseInlineMarkdown(raw: String): List<MarkdownInlineSegment> {
    val text = decodeBasicHtmlEntities(raw)
    if (text.isEmpty()) return emptyList()
    val result = mutableListOf<MarkdownInlineSegment>()
    var cursor = 0
    for (match in INLINE_TOKEN_REGEX.findAll(text)) {
        if (match.range.first > cursor) {
            result += MarkdownInlineSegment.Plain(text.substring(cursor, match.range.first))
        }
        val code = match.groups[1]?.value
        val boldStar = match.groups[2]?.value
        val boldUnder = match.groups[3]?.value
        val strike = match.groups[4]?.value
        val linkLabel = match.groups[5]?.value
        val linkUrl = match.groups[6]?.value
        when {
            code != null -> result += MarkdownInlineSegment.Code(code)
            boldStar != null -> result += MarkdownInlineSegment.Bold(boldStar)
            boldUnder != null -> result += MarkdownInlineSegment.Bold(boldUnder)
            strike != null -> result += MarkdownInlineSegment.Strike(strike)
            linkLabel != null && linkUrl != null -> result += MarkdownInlineSegment.Link(linkLabel, linkUrl)
        }
        cursor = match.range.last + 1
    }
    if (cursor < text.length) {
        result += MarkdownInlineSegment.Plain(text.substring(cursor))
    }
    return result
}

private fun decodeBasicHtmlEntities(input: String): String = input
    .replace("&amp;", "&")
    .replace("&lt;", "<")
    .replace("&gt;", ">")
    .replace("&quot;", "\"")
    .replace("&#39;", "'")

/**
 * 以与「语言覆盖」公告条一致的暖金底色 + 精致边框风格渲染 GitHub Release Markdown 说明。
 */
@Composable
internal fun ReleaseNotesMarkdownBox(
    markdown: String,
    modifier: Modifier = Modifier
) {
    val blocks = remember(markdown) { parseReleaseNotesMarkdown(markdown) }
    val bodyColor = MaterialTheme.colorScheme.onSecondaryContainer
    val headingColor = MaterialTheme.colorScheme.secondary
    val boldColor = MaterialTheme.colorScheme.onSurface
    val codeTextColor = Color(0xFFF3DFBA)
    val codeBgColor = Color.Black.copy(alpha = 0.30f)
    val linkColor = MaterialTheme.colorScheme.secondary

    Surface(
        shape = RoundedCornerShape(6.dp),
        color = MaterialTheme.colorScheme.secondaryContainer.copy(alpha = 0.72f),
        border = BorderStroke(
            width = 1.dp,
            color = MaterialTheme.colorScheme.secondary.copy(alpha = 0.45f)
        ),
        modifier = modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 11.dp, vertical = 10.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            blocks.forEach { block ->
                RenderMarkdownBlock(
                    block = block,
                    bodyColor = bodyColor,
                    headingColor = headingColor,
                    boldColor = boldColor,
                    codeTextColor = codeTextColor,
                    codeBgColor = codeBgColor,
                    linkColor = linkColor
                )
            }
        }
    }
}

@Composable
private fun RenderMarkdownBlock(
    block: MarkdownBlock,
    bodyColor: Color,
    headingColor: Color,
    boldColor: Color,
    codeTextColor: Color,
    codeBgColor: Color,
    linkColor: Color
) {
    when (block) {
        is MarkdownBlock.Heading -> {
            Text(
                text = buildInlineAnnotatedString(
                    raw = block.text,
                    boldColor = headingColor,
                    codeTextColor = codeTextColor,
                    codeBgColor = codeBgColor,
                    linkColor = linkColor
                ),
                color = headingColor,
                style = if (block.level <= 2) {
                    MaterialTheme.typography.titleSmall
                } else {
                    MaterialTheme.typography.bodyMedium
                },
                fontWeight = FontWeight.Bold,
                modifier = Modifier.padding(top = 2.dp)
            )
        }

        is MarkdownBlock.BulletItem -> {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.Top
            ) {
                Text(
                    text = block.marker,
                    color = headingColor,
                    style = MaterialTheme.typography.bodySmall,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.padding(top = 0.dp)
                )
                Text(
                    text = buildInlineAnnotatedString(
                        raw = block.text,
                        boldColor = boldColor,
                        codeTextColor = codeTextColor,
                        codeBgColor = codeBgColor,
                        linkColor = linkColor
                    ),
                    color = bodyColor,
                    style = MaterialTheme.typography.bodySmall,
                    lineHeight = 18.sp,
                    modifier = Modifier.weight(1f)
                )
            }
        }

        is MarkdownBlock.Paragraph -> {
            Text(
                text = buildInlineAnnotatedString(
                    raw = block.text,
                    boldColor = boldColor,
                    codeTextColor = codeTextColor,
                    codeBgColor = codeBgColor,
                    linkColor = linkColor
                ),
                color = bodyColor,
                style = MaterialTheme.typography.bodySmall,
                lineHeight = 18.sp
            )
        }

        is MarkdownBlock.Divider -> {
            HorizontalDivider(
                color = headingColor.copy(alpha = 0.30f),
                modifier = Modifier.padding(vertical = 2.dp)
            )
        }

        is MarkdownBlock.Callout -> {
            val accentColor = when (block.kind) {
                MarkdownCalloutKind.IMPORTANT,
                MarkdownCalloutKind.WARNING,
                MarkdownCalloutKind.CAUTION -> MaterialTheme.colorScheme.primary

                MarkdownCalloutKind.NOTE,
                MarkdownCalloutKind.TIP,
                MarkdownCalloutKind.QUOTE -> headingColor
            }
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(IntrinsicSize.Min)
                    .clip(RoundedCornerShape(4.dp))
                    .background(Color.Black.copy(alpha = 0.22f))
            ) {
                Box(
                    modifier = Modifier
                        .width(3.dp)
                        .fillMaxHeight()
                        .background(accentColor)
                )
                Column(
                    modifier = Modifier
                        .weight(1f)
                        .padding(horizontal = 9.dp, vertical = 7.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp)
                ) {
                    if (block.kind.label.isNotEmpty()) {
                        Text(
                            text = block.kind.label,
                            color = accentColor,
                            style = MaterialTheme.typography.labelMedium,
                            fontWeight = FontWeight.Bold
                        )
                    }
                    block.children.forEach { child ->
                        RenderMarkdownBlock(
                            block = child,
                            bodyColor = bodyColor,
                            headingColor = headingColor,
                            boldColor = boldColor,
                            codeTextColor = codeTextColor,
                            codeBgColor = codeBgColor,
                            linkColor = linkColor
                        )
                    }
                }
            }
        }
    }
}

private fun buildInlineAnnotatedString(
    raw: String,
    boldColor: Color,
    codeTextColor: Color,
    codeBgColor: Color,
    linkColor: Color
): AnnotatedString {
    val segments = parseInlineMarkdown(raw)
    return buildAnnotatedString {
        segments.forEach { segment ->
            when (segment) {
                is MarkdownInlineSegment.Plain -> append(segment.text)
                is MarkdownInlineSegment.Bold -> {
                    pushStyle(SpanStyle(fontWeight = FontWeight.Bold, color = boldColor))
                    append(segment.text)
                    pop()
                }

                is MarkdownInlineSegment.Code -> {
                    pushStyle(
                        SpanStyle(
                            fontFamily = FontFamily.Monospace,
                            color = codeTextColor,
                            background = codeBgColor,
                            fontSize = 11.5.sp
                        )
                    )
                    append(" ${segment.text} ")
                    pop()
                }

                is MarkdownInlineSegment.Link -> {
                    pushStyle(
                        SpanStyle(
                            color = linkColor,
                            textDecoration = TextDecoration.Underline,
                            fontWeight = FontWeight.Medium
                        )
                    )
                    append(segment.label)
                    pop()
                }

                is MarkdownInlineSegment.Strike -> {
                    pushStyle(SpanStyle(textDecoration = TextDecoration.LineThrough))
                    append(segment.text)
                    pop()
                }
            }
        }
    }
}
