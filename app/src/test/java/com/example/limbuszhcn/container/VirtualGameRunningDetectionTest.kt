package com.example.limbuszhcn.container

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 验证游戏存活状态判定不会把同容器内的 microG `:p{n}` 进程误判为游戏仍在运行，
 * 且在游戏被后台 Freezer 冻结时仍能通过精确会话 PID/槽位命中快速路径。
 */
class VirtualGameRunningDetectionTest {

    @Test
    fun `returns false when game crashed and only microG stub process remains alive`() {
        var serverQueried = false
        val running = evaluateVirtualGameRunning(
            liveStubProcesses = listOf(
                LiveStubProcess(pid = 2002, processName = "io.limbuspe.box:p1")
            ),
            hostPackageName = "io.limbuspe.box",
            sessionPid = 1001,
            sessionVpid = 0,
            serverReportsRunning = {
                serverQueried = true
                false
            }
        )
        assertTrue(serverQueried)
        assertFalse(running)
    }

    @Test
    fun `returns true via session fast path when exact game pid and slot are alive`() {
        var serverQueried = false
        val running = evaluateVirtualGameRunning(
            liveStubProcesses = listOf(
                LiveStubProcess(pid = 1001, processName = "io.limbuspe.box:p0"),
                LiveStubProcess(pid = 2002, processName = "io.limbuspe.box:p1")
            ),
            hostPackageName = "io.limbuspe.box",
            sessionPid = 1001,
            sessionVpid = 0,
            serverReportsRunning = {
                serverQueried = true
                false
            }
        )
        assertFalse(serverQueried)
        assertTrue(running)
    }

    @Test
    fun `does not match session fast path when pid matches different stub slot`() {
        val alive = isSessionStubProcessAlive(
            hostPackageName = "io.limbuspe.box",
            sessionPid = 1001,
            sessionVpid = 0,
            liveStubProcesses = listOf(
                LiveStubProcess(pid = 1001, processName = "io.limbuspe.box:p1")
            )
        )
        assertFalse(alive)
    }

    @Test
    fun `falls back to server query when session is missing during early launch`() {
        val running = evaluateVirtualGameRunning(
            liveStubProcesses = listOf(
                LiveStubProcess(pid = 3003, processName = "io.limbuspe.box:p0")
            ),
            hostPackageName = "io.limbuspe.box",
            sessionPid = null,
            sessionVpid = null,
            serverReportsRunning = { true }
        )
        assertTrue(running)
    }

    @Test
    fun `returns false instead of assuming running when server query throws`() {
        val running = evaluateVirtualGameRunning(
            liveStubProcesses = listOf(
                LiveStubProcess(pid = 2002, processName = "io.limbuspe.box:p1")
            ),
            hostPackageName = "io.limbuspe.box",
            sessionPid = null,
            sessionVpid = null,
            serverReportsRunning = { error("binder died") }
        )
        assertFalse(running)
    }

    @Test
    fun `returns false immediately when no stub processes exist`() {
        var serverQueried = false
        val running = evaluateVirtualGameRunning(
            liveStubProcesses = emptyList(),
            hostPackageName = "io.limbuspe.box",
            sessionPid = 1001,
            sessionVpid = 0,
            serverReportsRunning = {
                serverQueried = true
                true
            }
        )
        assertFalse(serverQueried)
        assertFalse(running)
    }
}
