package com.example.limbuszhcn

import java.util.Locale
import kotlin.math.ceil

internal data class TaskProgress(
    val stage: String,
    val completed: Long = 0,
    val total: Long = 0,
    val unit: String = "",
    val bytesPerSecond: Long = 0,
    val launchStep: Int = 0,
    val phase: ProgressPhase = ProgressPhase.Prepare
) {
    // A measured phase fraction. The overall progress is calculated separately.
    val fraction: Float? get() = if (total > 0 && completed in 0..total) {
        completed.toFloat() / total
    } else null

    fun detail(): String = buildString {
        if (unit.isEmpty()) return@buildString
        fun size(n: Long): String = when {
            n >= 1048576 -> String.format(Locale.ROOT, "%.1f MiB", n / 1048576.0)
            n >= 1024 -> String.format(Locale.ROOT, "%.1f KiB", n / 1024.0)
            else -> "$n B"
        }
        val known = fraction != null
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

    fun stage(name: String, step: Int) {
        current.get()?.report(name, step = step, phase = ProgressPhase.LaunchStep)
    }

    fun stage(phase: ProgressPhase, label: String = phase.title) {
        current.get()?.report(label, phase = phase)
    }

    fun files(phase: ProgressPhase, done: Int, total: Int = 0) {
        current.get()?.report(phase.title, done.toLong(), total.toLong(), "项", phase = phase)
    }

    fun download(done: Long, total: Long) {
        current.get()?.report(ProgressPhase.Download.title, done, total, "B", phase = ProgressPhase.Download)
    }

    /** Map nested archive operations to one continuous interval on the existing button. */
    fun <T> patchStep(phase: ProgressPhase, index: Int, count: Int, work: () -> T): T {
        val outer = current.get() ?: return work()
        val downloading = phase == ProgressPhase.Download
        val name = (if (downloading) "正在下载增量包" else "正在叠加增量包") + " ${index + 1}/$count"
        fun report(part: Float) {
            outer.report(name, index * 1000L + (part * 1000).toLong(), count * 1000L, phase = phase)
        }
        report(0f)
        return observe({ update ->
            val fraction = update.fraction ?: 0f
            when {
                downloading && update.phase == ProgressPhase.Download -> report(fraction * .98f)
                !downloading && update.phase == ProgressPhase.Extract -> report(fraction * .4f)
                !downloading && update.phase == ProgressPhase.Merge -> report(.4f + fraction * .6f)
            }
        }, work).also { report(1f) }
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

        fun report(
            name: String, done: Long = 0, total: Long = 0, unit: String = "",
            step: Int? = null, phase: ProgressPhase = ProgressPhase.Prepare
        ) {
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
            pending = TaskProgress(name, done, total, unit, speed, stepNumber, phase)
            if (starting || done == total || now - lastUpdate >= 120) {
                lastUpdate = now
                flush()
            }
        }
    }
}
