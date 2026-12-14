package com.example.limbuszhcn.container

import com.lody.virtual.client.hook.proxies.clipboard.ClipBoardStub
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 验证 ClipBoardStub 对荣耀 MagicOS（hasHnPrimaryClip）等厂商私有剪贴板接口的
 * 包名精确替换与 SecurityException 返回值安全兜底逻辑。
 */
class ClipBoardStubCompatTest {

    @Test
    fun `rewrites virtual callingPackage while preserving attributionTag`() {
        val args = arrayOf<Any?>(
            "com.ProjectMoon.LimbusCompany",
            "unity_soft_input",
            0,
            0
        )
        val modified = ClipBoardStub.sanitizeClipboardArgs(
            args,
            "com.ProjectMoon.LimbusCompany",
            "io.limbuspe.box",
            10472
        )
        assertTrue(modified)
        assertEquals("io.limbuspe.box", args[0])
        assertEquals("unity_soft_input", args[1])
        assertEquals(0, args[2])
    }

    @Test
    fun `leaves unrelated strings untouched`() {
        val args = arrayOf<Any?>("other.package", "tag", 0)
        val modified = ClipBoardStub.sanitizeClipboardArgs(
            args,
            "com.ProjectMoon.LimbusCompany",
            "io.limbuspe.box",
            10472
        )
        assertFalse(modified)
        assertEquals("other.package", args[0])
        assertEquals("tag", args[1])
    }

    @Test
    fun `returns safe default fallback values for clipboard return types`() {
        assertEquals(false, ClipBoardStub.fallbackValueForReturnType(Boolean::class.javaPrimitiveType))
        assertEquals(false, ClipBoardStub.fallbackValueForReturnType(Boolean::class.javaObjectType))
        assertEquals(0, ClipBoardStub.fallbackValueForReturnType(Int::class.javaPrimitiveType))
        assertNull(ClipBoardStub.fallbackValueForReturnType(Void.TYPE))
        assertNull(ClipBoardStub.fallbackValueForReturnType(String::class.java))
    }
}
