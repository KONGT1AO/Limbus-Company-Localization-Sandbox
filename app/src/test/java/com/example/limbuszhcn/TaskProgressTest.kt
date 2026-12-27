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
        assertEquals(.25f, events.last().fraction)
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
            TaskReporter.files(ProgressPhase.Match, 1, 4)
            TaskReporter.stage("启动", 4)
        }
        assertEquals(listOf(1, 3, 3, 4), events.map { it.launchStep })
        assertEquals(listOf(null, null, .25f, null), events.map { it.fraction })
        assertEquals("启动游戏 · 85%", ButtonTask(TaskKind.Launch, false).hint(events.last(), "", 85))
    }

    @Test fun shortStreamsSendLastCountBeforeNextPhaseAndOnReturn() {
        val events = mutableListOf<TaskProgress>()
        TaskReporter.observe({ events.add(it) }) {
            TaskReporter.download(0, -1)
            TaskReporter.download(73, -1)
            TaskReporter.files(ProgressPhase.Extract, 0)
            TaskReporter.files(ProgressPhase.Extract, 2)
        }
        assertEquals(listOf(0L, 73L, 0L, 2L), events.map { it.completed })
        assertTrue(events.all { it.fraction == null })
    }

    @Test fun failedWorkerDetachesAndSilentThreadsDoNotReport() {
        val events = mutableListOf<TaskProgress>()
        val outcome = runCatching {
            TaskReporter.observe({ events.add(it) }) {
                Thread { TaskReporter.stage(ProgressPhase.Verify, "后台") }.apply { start() }.join()
                TaskReporter.stage(ProgressPhase.Verify, "校验")
                error("模拟校验失败")
            }
        }
        TaskReporter.stage(ProgressPhase.Verify, "后续任务")
        assertTrue(outcome.isFailure)
        assertEquals(listOf("校验"), events.map { it.stage })
        assertNull(events.single().fraction)
    }
}
