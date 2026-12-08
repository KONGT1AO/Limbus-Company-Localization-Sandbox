package com.example.limbuszhcn.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ReleaseNotesMarkdownTest {

    @Test
    fun `parses GitHub callout, headings, bullets and inline styles cleanly`() {
        val md = """
            > [!IMPORTANT]
            > 本次发布为 **增量补丁包**，仅包含 14 个文件。
            > - **PC 端**：覆盖至 `LimbusCompany_Data/Lang/`
            > - **手机端**：查看 [README](https://github.com/KONGT1AO/MEOWPHISTO-zh-CN)

            ### 本次更新内容（v2026120301）
            - **新增 UI 皮肤**：通行证皮肤（`UiSkin.json`、`SelectDUI.json`）
            - 存量机制同步
        """.trimIndent()

        val blocks = parseReleaseNotesMarkdown(md)
        assertEquals(4, blocks.size)

        val callout = blocks[0] as MarkdownBlock.Callout
        assertEquals(MarkdownCalloutKind.IMPORTANT, callout.kind)
        assertEquals(3, callout.children.size)
        assertTrue(callout.children[0] is MarkdownBlock.Paragraph)
        assertTrue(callout.children[1] is MarkdownBlock.BulletItem)
        assertTrue(callout.children[2] is MarkdownBlock.BulletItem)

        val heading = blocks[1] as MarkdownBlock.Heading
        assertEquals(3, heading.level)
        assertEquals("本次更新内容（v2026120301）", heading.text)

        val bullet1 = blocks[2] as MarkdownBlock.BulletItem
        assertEquals("•", bullet1.marker)
        val inline = parseInlineMarkdown(bullet1.text)
        assertTrue(inline.any { it == MarkdownInlineSegment.Bold("新增 UI 皮肤") })
        assertTrue(inline.any { it == MarkdownInlineSegment.Code("UiSkin.json") })
        assertTrue(inline.any { it == MarkdownInlineSegment.Code("SelectDUI.json") })

        val linkBullet = callout.children[2] as MarkdownBlock.BulletItem
        val linkInline = parseInlineMarkdown(linkBullet.text)
        assertTrue(
            linkInline.any {
                it == MarkdownInlineSegment.Link("README", "https://github.com/KONGT1AO/MEOWPHISTO-zh-CN")
            }
        )
    }
}
