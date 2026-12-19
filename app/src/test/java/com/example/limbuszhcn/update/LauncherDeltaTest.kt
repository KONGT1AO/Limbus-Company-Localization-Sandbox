package com.example.limbuszhcn.update

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.DataOutputStream
import java.io.File
import java.io.IOException

class LauncherDeltaTest {
    @get:Rule val folder = TemporaryFolder()
    private val src by lazy { folder.newFile("base").apply { writeBytes(ByteArray(180000) { it.toByte() }) } }
    private val dst by lazy { folder.newFile("target").apply { writeBytes(src.readBytes() + byteArrayOf(1, 7)) } }
    private val patch by lazy { folder.newFile("patch") }
    private val output get() = File(folder.root, "result.apk")
    private fun create(off: Int = 0, length: Int = 180000, trailer: Boolean = false): LauncherDelta {
        DataOutputStream(patch.outputStream()).use { out ->
            listOf(0x4c4c4431, 328, 329, dst.length().toInt()).forEach(out::writeInt)
            for (file in listOf(src, dst)) {
                LauncherDelta.digest(file).chunked(2).forEach { out.writeByte(it.toInt(16)) }
            }
            out.writeInt(off)
            out.writeInt(length)
            out.writeInt(-1)
            out.writeInt(2)
            out.writeShort(0x0107)
            if (trailer) out.writeByte(0)
        }
        return LauncherDelta(328, 329, LauncherDelta.digest(src), LauncherDelta.digest(dst),
            dst.length(), patch.length(), LauncherDelta.digest(patch))
    }
    private fun release(delta: LauncherDelta) = LauncherUpdateRelease(
        "v1.1.1", "1.1.1", 329, "LimbusLocalizer-v1.1.1-arm64-v8a.apk", "", delta.targetSize, delta.targetSha, ""
    )
    private fun manifest(d: LauncherDelta) = JSONObject()
        .put("format", 1).put("package", "io.limbuspe.box").put("versionCode", d.to).put("versionName", "1.1.1")
        .put("apk", release(d).assetName).put("size", d.targetSize).put("sha256", d.targetSha)
        .put("patches", JSONArray().put(JSONObject().put("file", d.name).put("from", d.from)
            .put("size", d.size).put("baseSha256", d.baseSha).put("sha256", d.sha)))

    @Test fun matchesExactBaseAndTargetOnly() {
        val d = create()
        val r = release(d)
        val doc = manifest(d)
        assertEquals(d, LauncherDelta.select(r, 328, doc.toString()))
        assertNull(LauncherDelta.select(r, 327, doc.toString()))
        assertNull(LauncherDelta.select(r.copy(sha256 = null), 328, doc.toString()))
        assertNull(LauncherDelta.select(r.copy(sha256 = d.sha), 328, doc.toString()))
        assertNull(LauncherDelta.select(r.copy(versionCodeHint = 330), 328, doc.toString()))
        assertNull(LauncherDelta.select(r, 328, "{"))
        doc.getJSONArray("patches").getJSONObject(0).put("file", "../x.delta")
        assertNull(LauncherDelta.select(r, 328, doc.toString()))
    }

    @Test fun copyAndLiteralAcrossChunks() {
        val d = create()
        d.checkBase(src) {}
        val ticks = mutableListOf<Long>()
        d.apply(src, patch, output, {}) { ticks.add(it) }
        assertEquals(d.targetSize, ticks.last())
        assertArrayEquals(dst.readBytes(), output.readBytes())
    }

    @Test fun badBaseOrPatchCannotBeUsed() {
        val d = create()
        src.appendBytes(byteArrayOf(1))
        assertTrue(runCatching { d.checkBase(src) {} }.isFailure)
        patch.writeBytes(ByteArray(d.size.toInt()))
        assertTrue(runCatching { d.apply(src, patch, output, {}) {} }.isFailure)
        assertFalse(output.exists())
    }

    @Test fun boundsAndTrailingBytesRejectAndCleanUp() {
        for (generate in listOf({ create(100) }, { create(-2) }, { create(length = 0) },
            { create(length = Int.MAX_VALUE) }, { create(trailer = true) })) {
            val d = generate()
            assertTrue(runCatching { d.apply(src, patch, output, {}) {} }.isFailure)
            assertFalse(output.exists())
        }
    }

    @Test fun cancellationRemovesPartialFileWithoutFullDownload() {
        var cancelled = false
        var full = false
        val check = { if (cancelled) throw IOException("cancel") else Unit }
        val err = runCatching {
            withFullFallback(create(), check, { d ->
                d.apply(src, patch, output, check) { cancelled = true }
            }, { full = true })
        }
        assertEquals("cancel", err.exceptionOrNull()?.message)
        assertFalse(full)
        assertFalse(output.exists())
    }

    @Test fun failureFallsBackExactlyOnceAndValidPatchSkipsFull() {
        val d = create()
        var full = 0
        fun run(candidate: LauncherDelta?) = withFullFallback(candidate, {}, {
            it.checkBase(src) {}
            "delta"
        }, { full++; "full" })
        assertEquals("delta", run(d))
        assertEquals(0, full)
        assertEquals("full", run(d.copy(baseSha = d.sha)))
        assertEquals(1, full)
        assertEquals("full", run(null))
        assertEquals(2, full)
    }
}
