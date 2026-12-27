package com.example.limbuszhcn

internal enum class TaskKind(val title: String, val success: String) {
    Launch("启动游戏", "已启动游戏"),
    Restart("重启游戏", "已重新启动"),
    Full("全量汉化", "汉化更新完成"),
    Incremental("增量补丁", "增量更新完成"),
    Transfer("资源迁移", "迁移完成"),
    Other("任务进行中", "处理完成")
}

internal enum class TaskOutcome { Success, Failed, Cancelled }

// Capture the row count at dispatch. Process checks can report a stopped game mid-restart.
internal data class ButtonTask(
    val kind: TaskKind,
    val runningAtStart: Boolean,
    val outcome: TaskOutcome? = null,
    val startedAtMs: Long = 0,
    val motion: CompletionMotion = CompletionMotion.Full
) {
    val launching get() = kind == TaskKind.Launch || kind == TaskKind.Restart
    val useRestartButton get() = kind == TaskKind.Restart
    val showBoth get() = runningAtStart || useRestartButton

    fun completed(outcome: TaskOutcome, nowMs: Long): ButtonTask = copy(
        outcome = outcome,
        motion = if (nowMs - startedAtMs < 350L) CompletionMotion.Quick else CompletionMotion.Full
    )

    fun resultHint(result: String, restartRequired: Boolean): String = when {
        restartRequired && (kind == TaskKind.Full || kind == TaskKind.Incremental) ->
            "汉化已更新，重新启动后生效"
        kind == TaskKind.Launch || kind == TaskKind.Restart -> kind.success
        else -> result.substringBefore('\n').substringBefore('；').substringBefore('（')
            .trim().ifBlank { kind.success }
    }

    fun label(update: TaskProgress, percent: Int): String {
        when (outcome) {
            TaskOutcome.Success -> return kind.success
            TaskOutcome.Failed -> return "处理失败"
            TaskOutcome.Cancelled -> return "已取消"
            null -> Unit
        }
        return stageLabel(update, percent)
    }

    fun stageLabel(update: TaskProgress, percent: Int): String {
        val stage = when {
            update.unit != "B" -> update.stage
            kind == TaskKind.Full -> "正在下载全量汉化"
            kind == TaskKind.Incremental -> "正在下载增量补丁"
            else -> update.stage
        }.removeSuffix("...")
        return if (launching) "$stage…" else "$stage  $percent%"
    }

    fun hint(update: TaskProgress, idleHint: String, percent: Int): String {
        when (outcome) {
            TaskOutcome.Success, TaskOutcome.Cancelled -> return idleHint
            TaskOutcome.Failed -> return "请查看页面中的错误提示"
            null -> Unit
        }
        val detail = update.detail()
        if (launching) {
            val step = "${kind.title} · $percent%"
            return if (detail.isEmpty()) step else "$step · $detail"
        }
        return detail.ifEmpty { kind.title }
    }
}

// All layers share a single Compose animation clock, including the last frame before input resumes.
internal enum class CompletionMotion(val durationMs: Int) {
    Full(1100), Quick(220);

    fun fill(ms: Float) = if (this == Quick) 0f else ramp(ms, 0, 200)
    fun stageAlpha(ms: Float) = if (this == Quick) 1f else 1f - ramp(ms, 50, 200)
    fun check(ms: Float) = if (this == Quick) 0f else ramp(ms, 200, 400)
    fun restore(ms: Float) = ramp(ms, if (this == Quick) 0 else 900, durationMs)

    private fun ramp(ms: Float, from: Int, to: Int): Float {
        val t = ((ms - from) / (to - from)).coerceIn(0f, 1f)
        return t * t * (3f - 2f * t)
    }
}
