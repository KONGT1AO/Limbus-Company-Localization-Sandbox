package com.example.limbuszhcn.update

import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardCopyOption.REPLACE_EXISTING

/** Only fully checked packs enter patch-cache. The small transaction file survives process death. */
internal object IncrementalCommit {
    private const val JOURNAL = "incremental-commit"
    private const val PIN = "pinned_patch.name"
    private const val BACKUP = "incremental-previous"

    private fun target(root: Path, name: String): Path {
        val cache = root.resolve("patch-cache")
        require(name.isNotBlank() && name !in listOf(".", "..") && '/' !in name && '\\' !in name)
        return cache.resolve(name)
    }

    @Synchronized
    fun publish(root: Path, base: Path, staged: Path, version: String): Path {
        recover(root)
        val previous = base.fileName.toString()
        require(target(root, previous) == base && Files.isDirectory(base)) { "底包已切换，请重新检查" }
        val dest = target(root, version)
        require(dest == base || !Files.exists(dest)) { "已缓存同版本的其他底包，请先在汉化包管理中切换或移除该包" }
        val journal = root.resolve(JOURNAL)
        for (name in listOf(BACKUP, "incremental-discard")) {
            val dir = root.resolve(name)
            check(!Files.exists(dir) || dir.toFile().deleteRecursively()) { "无法清理上次叠加的临时目录" }
        }
        val tmp = root.resolve("$JOURNAL.tmp")
        val pin = root.resolve("$PIN.tmp")
        Files.write(pin, version.toByteArray())
        Files.write(tmp, listOf(previous, version), Charsets.UTF_8)
        Files.move(tmp, journal, ATOMIC_MOVE)
        try {
            if (dest == base) Files.move(base, root.resolve(BACKUP), ATOMIC_MOVE)
            Files.move(staged, dest, ATOMIC_MOVE)
            Files.move(pin, root.resolve(PIN), ATOMIC_MOVE, REPLACE_EXISTING)
        } finally {
            recover(root)
        }
        return dest
    }

    @Synchronized
    fun recover(root: Path) {
        val journal = root.resolve(JOURNAL)
        if (!Files.isRegularFile(journal)) return
        val (old, next) = Files.readAllLines(journal, Charsets.UTF_8)
        val base = target(root, old)
        val dest = target(root, next)
        val backup = root.resolve(BACKUP)
        val pin = root.resolve(PIN)
        val committed = Files.isRegularFile(dest.resolve("manifest.json")) &&
            Files.isRegularFile(pin) && String(Files.readAllBytes(pin), Charsets.UTF_8).trim() == next
        if (committed) {
            if (base != dest && Files.exists(base)) Files.move(base, backup, ATOMIC_MOVE)
        } else if (base != dest || Files.exists(backup)) {
            if (Files.exists(dest)) Files.move(dest, root.resolve("incremental-discard"), ATOMIC_MOVE)
            if (Files.exists(backup)) Files.move(backup, base, ATOMIC_MOVE)
        }
        Files.delete(journal)
        backup.toFile().deleteRecursively()
        root.resolve("incremental-discard").toFile().deleteRecursively()
    }
}
