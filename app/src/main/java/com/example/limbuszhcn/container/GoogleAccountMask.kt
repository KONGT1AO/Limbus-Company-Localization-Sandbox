package com.example.limbuszhcn.container

private val emailPattern = Regex("[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+[.][A-Za-z]{2,}")

/** 非标准标识完全隐藏，企业或学校的自定义域名也不展示。 */
internal fun maskGoogleAccount(name: String): String {
    if (!emailPattern.matches(name)) return "***"
    val local = name.substringBefore('@').substringBefore('+')
    val domain = when (val value = name.substringAfter('@').lowercase()) {
        "gmail.com", "googlemail.com" -> value
        else -> "***"
    }
    val label = when {
        local.length >= 6 -> "${local.take(2)}***${local.last()}"
        local.length >= 3 -> "${local.first()}***"
        else -> "***"
    }
    return "$label@$domain"
}

enum class AccountGuard { STOPPED, BUSY, UNKNOWN }

class SandboxAccount internal constructor(val id: String, val label: String, val ambiguous: Boolean)

class SandboxAccounts internal constructor(val rows: List<SandboxAccount>, val guard: AccountGuard) {
    // Always compare a new snapshot. Never identify an account by its label or position.
    internal fun canTarget(id: String, previous: SandboxAccounts): Boolean =
        guard == AccountGuard.STOPPED && previous.guard == AccountGuard.STOPPED &&
            rows.map { it.id }.toSet() == previous.rows.map { it.id }.toSet() &&
            rows.any { current ->
                current.id == id && !current.ambiguous &&
                    previous.rows.any { it.id == id && !it.ambiguous && it.label == current.label }
            }
}

enum class AccountRemovalResult(val message: String) {
    REMOVED("已移除沙盒 Google 账号。\n如需重新登录，请在游戏标题页点击「切换账号」。"),
    CHANGED("账号列表已变化，请重新核对要移除的账号。"),
    BUSY("游戏或登录流程尚未结束，或无法确认运行状态。请完全退出后刷新。"),
    UNAVAILABLE("暂时无法核对沙盒账号信息，未移除账号。请稍后刷新。"),
    SAVE_FAILED("账号配置保存失败，已撤销本次移除。请检查可用空间。"),
    UNCERTAIN("无法确认移除结果，请刷新账号列表后核对。")
}

internal fun removeConfirmedAccount(
    id: String,
    confirmed: SandboxAccounts,
    read: () -> SandboxAccounts?,
    request: (String, Array<String>) -> String?
): AccountRemovalResult {
    val current = read() ?: return AccountRemovalResult.UNAVAILABLE
    if (current.guard != AccountGuard.STOPPED) return AccountRemovalResult.BUSY
    if (!current.canTarget(id, confirmed)) return AccountRemovalResult.CHANGED
    val ids = current.rows.map { it.id }
    val reply = request(id, ids.toTypedArray())
    val result = AccountRemovalResult.values().firstOrNull { it.name == reply }
        ?: return AccountRemovalResult.UNCERTAIN
    if (result != AccountRemovalResult.REMOVED) return result
    val after = read() ?: return AccountRemovalResult.UNCERTAIN
    return if (after.rows.map { it.id }.toSet() == ids.toSet() - id) result
    else AccountRemovalResult.UNCERTAIN
}

internal fun maskedSnapshot(ids: List<String>, names: List<String>, guard: AccountGuard): SandboxAccounts {
    require(ids.size == names.size && ids.none { it.isBlank() } && ids.distinct().size == ids.size)
    val masks = names.map(::maskGoogleAccount)
    val counts = masks.groupingBy { it }.eachCount()
    val labels = masks.mapIndexed { index, mask ->
        val local = names[index].substringBefore('@').substringBefore('+')
        // Reveal at most one additional character and always hide at least three.
        if (counts[mask] == 1 || mask == "***" || local.length < 7) mask
        else local.take(3) + mask.drop(2)
    }
    val repeats = labels.groupingBy { it }.eachCount()
    return SandboxAccounts(labels.mapIndexed { index, label ->
        SandboxAccount(ids[index], label, repeats[label] != 1 || label.startsWith("***"))
    }, guard)
}

internal fun accountGuard(
    gamePids: Set<Int>?, microgPids: Set<Int>?, stubPids: Set<Int>?, authBusy: Boolean?
): AccountGuard = when {
    authBusy == true || !gamePids.isNullOrEmpty() -> AccountGuard.BUSY
    gamePids == null || authBusy == null || stubPids == null || microgPids == null -> AccountGuard.UNKNOWN
    stubPids != microgPids -> AccountGuard.UNKNOWN
    else -> AccountGuard.STOPPED
}
