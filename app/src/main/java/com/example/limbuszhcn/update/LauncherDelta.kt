package com.example.limbuszhcn.update

import org.json.JSONObject
import java.io.DataInputStream
import java.io.File
import java.io.RandomAccessFile
import java.security.MessageDigest

/** A patch can copy ranges from the installed base or supply literal bytes. No paths or code. */
internal data class LauncherDelta(
    val from: Long, val to: Long, val baseSha: String, val targetSha: String,
    val targetSize: Long, val size: Long, val sha: String,
    val name: String = "LimbusLocalizer-$from-$to.delta",
    val bases: List<Base> = emptyList()
) {
    data class Base(val code: Long, val size: Long, val hash: String)

    companion object {
        const val MANIFEST = "update-manifest.json"
        const val MAX_MANIFEST = 64 * 1024
        // Up to five published versions and the last internal build of this cycle.
        private const val MAX_SHARED_BASES = 6
        private val hex = Regex("[a-f0-9]{64}")

        // The APK digest must be known independently of the patch. Never take a URL from JSON.
        fun select(release: LauncherUpdateRelease, current: Long, text: String): LauncherDelta? {
            if (text.length > MAX_MANIFEST || release.sha256 == null) return null
            return runCatching {
                val doc = JSONObject(text)
                val format = doc.getInt("format")
                require(format == 1 || format == 2)
                require(doc.getString("package") == LauncherSelfUpdatePolicy.EXPECTED_PACKAGE_NAME)
                val to = doc.getLong("versionCode")
                val length = doc.getLong("size")
                require(to in (current + 1)..Int.MAX_VALUE.toLong())
                require(release.versionCodeHint == null || to == release.versionCodeHint)
                require(length in 1 until LauncherSelfUpdatePolicy.MAX_APK_BYTES)
                require(release.sizeBytes == null || release.sizeBytes == length)
                require(doc.getString("apk") == release.assetName && doc.getString("versionName") == release.versionName)
                require(release.sha256.matches(hex) && doc.getString("sha256") == release.sha256)
                if (format == 2) {
                    val list = doc.getJSONArray("bases")
                    require(list.length() in 1..MAX_SHARED_BASES)
                    val bases = (0 until list.length()).map { index ->
                        val item = list.getJSONObject(index)
                        Base(item.getLong("from"), item.getLong("size"), item.getString("baseSha256"))
                    }
                    require(bases.all { it.code in 1 until to && it.size in 1 until LauncherSelfUpdatePolicy.MAX_APK_BYTES && it.hash.matches(hex) })
                    require(bases.zipWithNext().all { (a, b) -> a.code < b.code })
                    val source = bases.single { it.code == current }
                    val item = doc.getJSONObject("patch")
                    val name = "LimbusLocalizer-v${release.versionName}.delta"
                    require(name == item.getString("file"))
                    val size = item.getLong("size")
                    val sha = item.getString("sha256")
                    require(size in (48L + 40L * bases.size + 8) until length && sha.matches(hex))
                    return@runCatching LauncherDelta(current, to, source.hash, release.sha256,
                        length, size, sha, name, bases)
                }
                // LLD1 manifests contain one file per base.
                val patches = doc.getJSONArray("patches")
                require(patches.length() in 1..64)
                val item = (0 until patches.length()).map { patches.getJSONObject(it) }
                    .single { it.getLong("from") == current }
                val delta = LauncherDelta(
                    current, to, item.getString("baseSha256"), release.sha256,
                    length, item.getLong("size"), item.getString("sha256")
                )
                require(delta.size in 88 until length && item.getString("file") == delta.name)
                require(delta.sha.matches(hex) && delta.baseSha.matches(hex))
                delta
            }.getOrNull()
        }

        fun digest(file: File, check: () -> Unit = {}): String {
            val hash = MessageDigest.getInstance("SHA-256")
            val buffer = ByteArray(65536)
            file.inputStream().use { input ->
                while (true) {
                    check()
                    val n = input.read(buffer)
                    if (n < 0) break
                    hash.update(buffer, 0, n)
                }
            }
            return hash.digest().hexString()
        }

        private fun ByteArray.hexString() = joinToString("") { "%02x".format(it) }
    }

    fun checkBase(base: File, check: () -> Unit) {
        if (bases.isNotEmpty()) require(base.length() == bases.single { it.code == from }.size)
        require(base.isFile && digest(base, check) == baseSha) { "当前安装包与增量基准不一致" }
    }

    private fun readHeader(input: DataInputStream, baseSize: Long): Int {
        fun readHash() = ByteArray(32).also { input.readFully(it) }.hexString()
        if (bases.isEmpty()) {
            require(input.readInt() == 0x4c4c4431 && input.readInt().toLong() == from)
            require(input.readInt().toLong() == to && input.readInt().toLong() == targetSize)
            require(readHash() == baseSha && readHash() == targetSha)
            return -1
        }
        require(input.readInt() == 0x4c4c4432)
        require(input.readInt().toLong() == to && input.readInt().toLong() == targetSize)
        require(readHash() == targetSha && input.readInt() == bases.size)
        for (base in bases) {
            require(input.readInt().toLong() == base.code && input.readInt().toLong() == base.size)
            require(readHash() == base.hash)
        }
        val column = bases.indexOfFirst { it.code == from }
        require(column >= 0 && bases[column].size == baseSize && bases[column].hash == baseSha)
        return column
    }

    // Only internal staging files are passed here. Validate every operation before seeking/writing.
    fun apply(base: File, patch: File, output: File, check: () -> Unit, progress: (Long) -> Unit) {
        require(patch.length() == size && digest(patch, check) == sha) { "增量包校验失败" }
        require(output.createNewFile()) { "无法创建临时安装包" }
        try {
            RandomAccessFile(base, "r").use { source ->
                val baseSize = source.length()
                DataInputStream(patch.inputStream().buffered()).use { input ->
                    val column = readHeader(input, baseSize)
                    val buffer = ByteArray(65536)
                    var written = 0L
                    var records = 0
                    output.outputStream().buffered().use { out ->
                        while (written < targetSize) {
                            check()
                            require(++records <= 65536)
                            var offset = -1L
                            var length: Long
                            if (column < 0) {
                                offset = input.readInt().toLong()
                                length = input.readInt().toLong()
                            } else {
                                // LLD2 stores each literal once and one source offset per base for copies.
                                val count = input.readInt().toLong()
                                length = kotlin.math.abs(count)
                                if (count > 0) {
                                    for (i in bases.indices) {
                                        val pos = input.readInt().toLong()
                                        require(pos >= 0 && pos + length <= bases[i].size)
                                        if (i == column) offset = pos
                                    }
                                }
                            }
                            require(length in 1..(targetSize - written))
                            if (offset != -1L) {
                                require(offset >= 0 && offset + length <= baseSize)
                                source.seek(offset)
                            }
                            while (length > 0) {
                                check()
                                val n = minOf(length, buffer.size.toLong()).toInt()
                                if (offset == -1L) input.readFully(buffer, 0, n)
                                else source.readFully(buffer, 0, n)
                                out.write(buffer, 0, n)
                                written += n
                                length -= n
                                progress(written)
                            }
                        }
                        require(input.read() == -1)
                    }
                }
            }
        } catch (error: Throwable) {
            output.delete()
            throw error
        }
    }
}

// User cancellation must never turn into a full APK download.
internal fun <T> withFullFallback(
    delta: LauncherDelta?, check: () -> Unit, incremental: (LauncherDelta) -> T,
    fallback: (Exception?) -> T
): T {
    check()
    if (delta == null) return fallback(null)
    return try {
        incremental(delta)
    } catch (error: Exception) {
        check()
        fallback(error)
    }
}
