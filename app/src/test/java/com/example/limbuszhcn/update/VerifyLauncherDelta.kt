package com.example.limbuszhcn.update

import org.json.JSONObject
import java.io.File
import java.nio.file.Files

/** Run against real signed artifacts using the same reader as the app, without installing them. */
object VerifyLauncherDelta {
    @JvmStatic fun main(args: Array<String>) {
        require(args.size == 4) { "baseVersionCode base.apk target.apk patchDirectory" }
        val current = args[0].toLong()
        val base = File(args[1])
        val target = File(args[2])
        val folder = File(args[3])
        val text = folder.resolve(LauncherDelta.MANIFEST).readText()
        val manifest = JSONObject(text)
        val version = manifest.getString("versionName")
        val release = LauncherUpdateRelease(
            "v$version", version, manifest.getLong("versionCode"), manifest.getString("apk"),
            "", target.length(), LauncherDelta.digest(target), ""
        )
        val delta = requireNotNull(LauncherDelta.select(release, current, text))
        val patch = folder.resolve(delta.name)
        val scratch = Files.createTempDirectory("launcher-delta-verify").toFile()
        val output = scratch.resolve("rebuilt.apk")
        try {
            delta.checkBase(base) {}
            delta.apply(base, patch, output, {}) {}
            check(LauncherDelta.digest(output) == release.sha256)
            target.inputStream().buffered().use { expected ->
                java.io.DataInputStream(output.inputStream().buffered()).use { actual ->
                    val a = ByteArray(65536)
                    val b = ByteArray(a.size)
                    while (true) {
                        val n = expected.read(a)
                        if (n < 0) break
                        actual.readFully(b, 0, n)
                        check((0 until n).all { a[it] == b[it] })
                    }
                    check(actual.read() == -1)
                }
            }
            println("Verified ${delta.from}->${delta.to}: ${patch.length()} bytes, target SHA256=${release.sha256}, exact=true")
        } finally {
            output.delete()
            scratch.delete()
        }
    }
}
