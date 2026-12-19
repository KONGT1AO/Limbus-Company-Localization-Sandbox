package com.example.limbuszhcn

import java.util.Locale
import kotlin.math.ceil

internal data class TaskProgress(
    val stage: String,
    val completed: Long = 0,
    val total: Long = 0,
    val unit: String = "",
    val bytesPerSecond: Long = 0,
    val launchStep: Int = 0
) {
    // A launch step identifies the running operation, not a measured percentage.
    val fraction: Float? get() = when {
        launchStep > 0 -> (launchStep - 1) / 4f
        total > 0 && completed <= total -> completed.toFloat() / total
        else -> null
    }

    val percent: Int? get() = if (launchStep == 0 && total > 0 && completed in 0..total) {
        (completed * 100 / total).toInt()
    } else null

    fun detail(): String = buildString {
        if (unit.isEmpty()) return@buildString
        fun size(n: Long): String = when {
            n >= 1048576 -> String.format(Locale.ROOT, "%.1f MiB", n / 1048576.0)
            n >= 1024 -> String.format(Locale.ROOT, "%.1f KiB", n / 1024.0)
            else -> "$n B"
        }
        val known = total > 0 && completed <= total
        if (unit == "B") {
            append(size(completed))
            if (known) append(" / " + size(total))
        } else {
            append(completed)
            if (known) append(" / $total")
            append(" $unit")
        }
        if (bytesPerSecond > 0 && (!known || completed < total)) {
            append(" · ${size(bytesPerSecond)}/s")
            if (known) {
                val seconds = ceil((total - completed).toDouble() / bytesPerSecond).toLong()
                append(" · 剩余 ")
                if (seconds >= 60) append("${seconds / 60}分")
                append("${seconds % 60} 秒")
            }
        }
    }
}

/** Only the synchronous foreground worker reports. Silent update checks never own the dialog. */
internal object TaskReporter {
    private val current = ThreadLocal<Session>()

    fun <T> observe(emit: (TaskProgress) -> Unit, work: () -> T): T {
        val previous = current.get()
        val session = Session(emit)
        current.set(session)
        return try {
            work().also { session.flush() }
        } finally {
            if (previous == null) current.remove() else current.set(previous)
        }
    }

    fun stage(name: String, step: Int? = null) {
        current.get()?.report(name, step = step)
    }

    fun files(name: String, done: Int, total: Int = 0) {
        current.get()?.report(name, done.toLong(), total.toLong(), "项")
    }

    fun download(done: Long, total: Long) {
        current.get()?.report("正在下载汉化文件", done, total, "B")
    }

    internal class Session(
        private val emit: (TaskProgress) -> Unit,
        private val clockMillis: () -> Long = { System.nanoTime() / 1_000_000 }
    ) {
        private var stage = ""
        private var stepNumber = 0
        private var started = 0L
        private var lastUpdate = 0L
        private var pending: TaskProgress? = null

        // A short stream may reach EOF before the first throttled tick.
        fun flush() {
            pending?.let(emit)
            pending = null
        }

        fun report(name: String, done: Long = 0, total: Long = 0, unit: String = "", step: Int? = null) {
            val now = clockMillis()
            if (step != null) stepNumber = step
            val starting = name != stage || done == 0L
            if (starting) {
                if (name != stage) flush()
                started = now
                stage = name
            }
            val elapsed = now - started
            val speed = if (unit == "B" && elapsed >= 500) done * 1000 / elapsed else 0
            pending = TaskProgress(name, done, total, unit, speed, stepNumber)
            if (starting || done == total || now - lastUpdate >= 120) {
                lastUpdate = now
                flush()
            }
        }
    }
}
