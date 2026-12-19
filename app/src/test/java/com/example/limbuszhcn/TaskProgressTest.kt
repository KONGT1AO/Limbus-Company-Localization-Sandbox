package com.example.limbuszhcn

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TaskProgressTest {
    @Test fun unknownOrInconsistentLengthNeverShowsPercentOrEta() {
        for (total in listOf(-1L, 0L, 200L)) {
            val update = TaskProgress("下载", 1024, total, "B", 512)
            assertNull(update.fraction)
            assertTrue(update.detail().contains("1.0 KiB"))
            assertNull(update.percent)
            assertFalse(update.detail().contains("剩余"))
        }
    }

    @Test fun progressIsThrottledExceptForLastChunkAndResetsOnRetry() {
        var now = 0L
        val events = mutableListOf<TaskProgress>()
        val session = TaskReporter.Session({ events.add(it) }) { now }
        session.report("下载", 0, 4096, "B")
        now = 20
        session.report("下载", 128, 4096, "B")
        assertEquals(1, events.size)
        now = 1000
        session.report("下载", 1024, 4096, "B")
        assertEquals(1024L, events.last().bytesPerSecond)
        assertEquals(25, events.last().percent)
        assertTrue(events.last().detail().contains("剩余 3 秒"))
        now = 1010
        session.report("下载", 4096, 4096, "B")
        assertEquals(1f, events.last().fraction)
        session.report("下载", 0, 4096, "B")
        assertEquals(0L, events.last().bytesPerSecond)
        assertEquals(0f, events.last().fraction)
    }

    @Test fun launchSubtasksRetainStepWithoutInventingCompletion() {
        val events = mutableListOf<TaskProgress>()
        TaskReporter.observe({ events.add(it) }) {
            TaskReporter.stage("校验", 1)
            TaskReporter.stage("索引", 3)
            TaskReporter.files("匹配", 1, 4)
            TaskReporter.stage("启动", 4)
        }
        assertEquals(listOf(1, 3, 3, 4), events.map { it.launchStep })
        assertEquals(listOf(0f, .5f, .5f, .75f), events.map { it.fraction })
        assertTrue(events.all { it.percent == null })
        assertEquals("启动游戏 · 步骤 4/4", ButtonTask(TaskKind.Launch, false).hint(events.last(), ""))
    }

    @Test fun shortStreamsSendLastCountBeforeNextPhaseAndOnReturn() {
        val events = mutableListOf<TaskProgress>()
        TaskReporter.observe({ events.add(it) }) {
            TaskReporter.download(0, -1)
            TaskReporter.download(73, -1)
            TaskReporter.files("解压", 0)
            TaskReporter.files("解压", 2)
        }
        assertEquals(listOf(0L, 73L, 0L, 2L), events.map { it.completed })
        assertTrue(events.all { it.fraction == null })
    }

    @Test fun failedWorkerDetachesAndSilentThreadsDoNotReport() {
        val events = mutableListOf<TaskProgress>()
        val outcome = runCatching {
            TaskReporter.observe({ events.add(it) }) {
                Thread { TaskReporter.stage("后台") }.apply { start() }.join()
                TaskReporter.stage("校验")
                error("模拟校验失败")
            }
        }
        TaskReporter.stage("后续任务")
        assertTrue(outcome.isFailure)
        assertEquals(listOf("校验"), events.map { it.stage })
        assertNull(events.single().fraction)
    }
}
