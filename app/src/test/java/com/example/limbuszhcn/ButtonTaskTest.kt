package com.example.limbuszhcn

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ButtonTaskTest {
    @Test fun restartOwnsTheSecondButtonThroughProcessStopAndResult() {
        for (running in listOf(true, false)) {
            val task = ButtonTask(TaskKind.Restart, running)
            assertTrue(task.useRestartButton)
            assertTrue(task.showBoth)
            for (result in TaskOutcome.values()) {
                assertTrue(task.copy(outcome = result).showBoth)
            }
        }
    }

    @Test fun otherTasksUsePrimaryAndKeepInitialLayout() {
        for (kind in TaskKind.values().filterNot { it == TaskKind.Restart }) {
            for (running in listOf(true, false)) {
                val task = ButtonTask(kind, running)
                assertFalse(task.useRestartButton)
                assertEquals(running, task.showBoth)
                assertEquals(running, task.copy(outcome = TaskOutcome.Success).showBoth)
            }
        }
    }

    @Test fun downloadShowsOverallPercentAndKeepsMeasuredSpeedAboveIt() {
        val update = TaskProgress("下载", 1024, 4096, "B", 512)
        for (kind in listOf(TaskKind.Full, TaskKind.Incremental)) {
            val task = ButtonTask(kind, true)
            assertTrue(task.label(update, 20).contains(kind.title))
            assertTrue(task.label(update, 20).contains("20%"))
            val hint = task.hint(update, "", 20)
            assertTrue(hint.contains("512 B/s"))
            assertTrue(hint.contains("剩余 6 秒"))
            assertFalse(hint.contains('\n') || hint.contains('%'))
            assertTrue(task.label(update.copy(total = -1), 17).contains("17%"))
            assertFalse(task.hint(update.copy(total = -1), "", 17).contains("剩余"))
        }
    }

    @Test fun compilationAndLaunchUseTheOverallPercentageOnce() {
        val compiling = TaskProgress("正在编译汉化索引")
        assertEquals("正在编译汉化索引  96%", ButtonTask(TaskKind.Incremental, true).label(compiling, 96))
        val matching = TaskProgress("正在匹配汉化索引", 10, 20, "项", launchStep = 3)
        val task = ButtonTask(TaskKind.Restart, true)
        assertFalse(task.label(matching, 70).contains('%'))
        assertEquals("重启游戏 · 70% · 10 / 20 项", task.hint(matching, "", 70))
    }

    @Test fun outcomeOverridesLastMeasuredProgressAndKeepsRestartHint() {
        val update = TaskProgress("下载", 10, 10, "B")
        val task = ButtonTask(TaskKind.Full, true)
        val done = task.copy(outcome = TaskOutcome.Success)
        assertEquals("汉化更新完成", done.label(update, 100))
        assertEquals("重启后生效", done.hint(update, "重启后生效", 100))
        assertEquals("处理失败", task.copy(outcome = TaskOutcome.Failed).label(update, 99))
        assertEquals("已取消", task.copy(outcome = TaskOutcome.Cancelled).label(update, 99))
    }

    @Test fun completionFillsThenDrawsThenRestores() {
        val motion = CompletionMotion.Full
        assertEquals(1100, motion.durationMs)
        assertEquals(0f, motion.fill(0f), 0f)
        assertEquals(.5f, motion.fill(100f), .001f)
        assertEquals(1f, motion.fill(200f), 0f)
        assertEquals(0f, motion.stageAlpha(200f), 0f)
        assertEquals(0f, motion.check(200f), 0f)
        assertEquals(.5f, motion.check(300f), .001f)
        assertEquals(1f, motion.check(400f), 0f)
        assertEquals(0f, motion.restore(900f), 0f)
        assertEquals(.5f, motion.restore(1000f), .001f)
        assertEquals(1f, motion.restore(1100f), 0f)
    }

    @Test fun quickSuccessSkipsFillAndCheckButKeepsResult() {
        val task = ButtonTask(TaskKind.Other, true, startedAtMs = 1000)
        val quick = task.completed(TaskOutcome.Success, 1349)
        assertEquals(CompletionMotion.Quick, quick.motion)
        assertEquals(CompletionMotion.Full, task.completed(TaskOutcome.Success, 1350).motion)
        assertEquals("已停用汉化 v123", quick.resultHint("已停用汉化 v123（缓存已保留）", false))
        assertEquals(220, quick.motion.durationMs)
        for (ms in 0..220) {
            assertEquals(0f, quick.motion.check(ms.toFloat()), 0f)
            assertEquals(0f, quick.motion.fill(ms.toFloat()), 0f)
        }
        assertEquals(1f, quick.motion.restore(220f), 0f)
    }

    @Test fun restoredControlsAndHintsMatchTaskKind() {
        for (kind in listOf(TaskKind.Full, TaskKind.Incremental)) {
            val task = ButtonTask(kind, true).completed(TaskOutcome.Success, 2000)
            assertFalse(task.useRestartButton)
            assertTrue(task.showBoth)
            assertEquals("汉化已更新，重新启动后生效", task.resultHint("已更新", true))
            assertEquals("已更新", task.resultHint("已更新；详细信息", false))
        }
        val restart = ButtonTask(TaskKind.Restart, true).completed(TaskOutcome.Success, 1000)
        assertTrue(restart.useRestartButton)
        assertEquals("已重新启动", restart.resultHint("校验完成", false))
    }
}
