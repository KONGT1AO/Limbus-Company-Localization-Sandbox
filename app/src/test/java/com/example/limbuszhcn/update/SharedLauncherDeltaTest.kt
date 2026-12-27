package com.example.limbuszhcn.update

import java.io.DataOutputStream
import java.io.File
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class SharedLauncherDeltaTest {
    @get:Rule val dir = TemporaryFolder()
    private val common = ByteArray(90000) { (it % 251).toByte() }
    private val tail = byteArrayOf(9, 8, 7)
    private val inputs by lazy {
        (1..6).map { n -> dir.newFile("$n.apk").apply { writeBytes(ByteArray(n) + common) } }
    }
    private val result by lazy { dir.newFile("target.apk").apply { writeBytes(common + tail) } }
    private val artifact by lazy { dir.newFile("LimbusLocalizer-v1.1.2.delta") }
    private val output get() = File(dir.root, "out.apk")
    private val release by lazy {
        LauncherUpdateRelease("v1.1.2", "1.1.2", 331, "LimbusLocalizer-v1.1.2-arm64-v8a.apk",
            "", result.length(), LauncherDelta.digest(result), "")
    }

    private fun shared(count: Int = 5, badOffset: Boolean = false, extra: Boolean = false): JSONObject {
        fun DataOutputStream.hash(file: File) {
            LauncherDelta.digest(file).chunked(2).forEach { writeByte(it.toInt(16)) }
        }
        val bases = JSONArray()
        DataOutputStream(artifact.outputStream()).use { out ->
            out.writeInt(0x4c4c4432)
            out.writeInt(331)
            out.writeInt(result.length().toInt())
            out.hash(result)
            out.writeInt(count)
            inputs.take(count).forEachIndexed { i, file ->
                out.writeInt(325 + i)
                out.writeInt(file.length().toInt())
                out.hash(file)
                bases.put(JSONObject().put("from", 325 + i).put("size", file.length())
                    .put("baseSha256", LauncherDelta.digest(file)))
            }
            out.writeInt(common.size)
            repeat(count) { i -> out.writeInt(if (badOffset && i == 0) -1 else i + 1) }
            out.writeInt(-tail.size)
            out.write(tail)
            if (extra) out.writeByte(0)
        }
        return JSONObject().put("format", 2).put("package", "io.limbuspe.box")
            .put("apk", release.assetName).put("versionName", "1.1.2").put("versionCode", 331)
            .put("size", result.length()).put("sha256", release.sha256).put("bases", bases)
            .put("patch", JSONObject().put("file", artifact.name).put("size", artifact.length())
                .put("sha256", LauncherDelta.digest(artifact)))
    }

    private fun select(doc: JSONObject, from: Long = 329) = LauncherDelta.select(release, from, doc.toString())

    @Test fun allColumnsRestoreSameTargetFromOneFile() {
        for (count in 1..6) {
            val doc = shared(count)
            inputs.take(count).forEachIndexed { index, file ->
                val delta = requireNotNull(select(doc, 325L + index))
                assertEquals(artifact.name, delta.name)
                delta.checkBase(file) {}
                delta.apply(file, artifact, output, {}) {}
                assertArrayEquals(result.readBytes(), output.readBytes())
                assertTrue(output.delete())
            }
        }
    }

    @Test fun invalidListsOrMissingBaseChooseFull() {
        val doc = shared()
        assertNull(select(doc, 324))
        assertNull(select(doc, 330))
        assertNull(select(doc.put("format", 3)))
        val repeat = shared()
        repeat.getJSONArray("bases").getJSONObject(2).put("from", 326)
        assertNull(select(repeat))
        // Seven distinct, sorted and otherwise valid bases must still be rejected.
        val seven = shared(6)
        val entries = seven.getJSONArray("bases")
        val tooMany = JSONArray().put(JSONObject(entries.getJSONObject(0).toString()).put("from", 324))
        for (i in 0 until entries.length()) tooMany.put(entries.get(i))
        assertNull(select(seven.put("bases", tooMany)))
        val unsafe = shared()
        unsafe.getJSONObject("patch").put("file", "../bad.delta")
        assertNull(select(unsafe))
    }

    @Test fun sixthBaseNeedsItsOwnExactApkAndMatchingHeader() {
        val doc = shared(6)
        val test = requireNotNull(select(doc, 330))
        assertTrue(runCatching { test.checkBase(inputs[4]) {} }.isFailure)
        test.checkBase(inputs.last()) {}
        doc.getJSONArray("bases").getJSONObject(5).put("baseSha256", "0".repeat(64))
        val official = requireNotNull(select(doc, 325))
        assertTrue(runCatching { official.apply(inputs.first(), artifact, output, {}) {} }.isFailure)
        assertFalse(output.exists())
    }

    @Test fun wrongBaseOrInconsistentHeaderCannotBeUsed() {
        val doc = shared()
        val delta = requireNotNull(select(doc))
        assertTrue(runCatching { delta.checkBase(inputs.first()) {} }.isFailure)
        doc.getJSONArray("bases").getJSONObject(0).put("baseSha256", "0".repeat(64))
        val altered = requireNotNull(select(doc))
        assertTrue(runCatching { altered.apply(inputs[4], artifact, output, {}) {} }.isFailure)
        assertFalse(output.exists())
    }

    @Test fun corruptionInOtherColumnOrTrailingDataFallsBack() {
        for (badOffset in listOf(true, false)) {
            val delta = requireNotNull(select(shared(6, badOffset = badOffset, extra = !badOffset), 330))
            val path = withFullFallback(delta, {}, {
                it.apply(inputs.last(), artifact, output, {}) {}
                "delta"
            }, { "full" })
            assertEquals("full", path)
            assertFalse(output.exists())
        }
    }
}
