package com.example.limbuszhcn.container

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.file.Files

/** 验证图形兼容模式（强制 OpenGL ES）的标记文件持久化与 Unity 启动参数合并逻辑。 */
class GraphicsCompatPolicyTest {
    @Test
    fun togglesFlagFileAtomicallyInsideNoBackupDirectory() {
        val dir = Files.createTempDirectory("limbus-gles-flag-test")
        assertFalse(GraphicsCompatPolicy.isForceOpenGlEsEnabled(dir))

        assertTrue(GraphicsCompatPolicy.setForceOpenGlEsEnabled(dir, true))
        assertTrue(GraphicsCompatPolicy.isForceOpenGlEsEnabled(dir))
        assertTrue(Files.isRegularFile(dir.resolve(GraphicsCompatPolicy.FLAG_FILE_NAME)))

        assertFalse(GraphicsCompatPolicy.setForceOpenGlEsEnabled(dir, false))
        assertFalse(GraphicsCompatPolicy.isForceOpenGlEsEnabled(dir))
        assertFalse(Files.exists(dir.resolve(GraphicsCompatPolicy.FLAG_FILE_NAME)))
    }

    @Test
    fun mergesUnityForceGlesArgumentWithoutDuplication() {
        assertNull(GraphicsCompatPolicy.mergeUnityCommandLine(null, forceOpenGlEs = false))
        assertNull(GraphicsCompatPolicy.mergeUnityCommandLine("   ", forceOpenGlEs = false))
        assertEquals(
            "-logFile -",
            GraphicsCompatPolicy.mergeUnityCommandLine(" -logFile - ", forceOpenGlEs = false)
        )
        assertEquals(
            "-force-gles",
            GraphicsCompatPolicy.mergeUnityCommandLine(null, forceOpenGlEs = true)
        )
        assertEquals(
            "-logFile - -force-gles",
            GraphicsCompatPolicy.mergeUnityCommandLine("-logFile -", forceOpenGlEs = true)
        )
        assertEquals(
            "-force-gles -logFile -",
            GraphicsCompatPolicy.mergeUnityCommandLine("-force-gles -logFile -", forceOpenGlEs = true)
        )
    }
}
