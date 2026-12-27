package com.example.limbuszhcn

/** Reporting stages are stable identifiers. Labels can change independently of the weights. */
internal enum class ProgressPhase(val title: String = "") {
    Prepare, LaunchStep,
    Cache("正在检查本地缓存"), Connect("正在连接下载源"), Retry,
    Download("正在下载汉化文件"), Verify("正在校验下载文件"),
    Digest("正在计算汉化包摘要"), Validate("正在校验汉化包"),
    ReadLocal("正在读取本地汉化文件"), Extract("正在解压汉化文件"),
    Scan("正在扫描汉化文件"), Organize("正在整理汉化文件"),
    Merge("正在合并增量补丁"), Manifest("正在写入汉化清单"), PatchManifest("正在更新增量清单"),
    Fingerprint("检查汉化索引状态"), Find("正在查找日文资源"),
    Match("正在匹配汉化索引"), Compile("正在编译汉化索引"), Activate("正在写入并激活索引"),
    Export, Import, MergeResources,
    ApkPrepare, ApkCache("正在校验已缓存的安装包"), ApkBase("正在校验当前版本"),
    ApkDelta("正在下载增量包"), ApkPatchCheck("正在校验增量包"),
    ApkBuild("正在合成安装包"), ApkFull("正在下载完整安装包"),
    ApkFallback("增量不可用，正在下载完整包"), ApkVerify("正在校验完整安装包与签名")
}

// One scale for the whole task. 100 belongs exclusively to the success transition.
internal data class ProgressBand(val start: Int, val end: Int) {
    init { require(start in 0 until end && end <= 99) }
}

internal fun TaskProgress.band(kind: TaskKind): ProgressBand {
    val online = kind == TaskKind.Full || kind == TaskKind.Incremental
    val launch = kind == TaskKind.Launch || kind == TaskKind.Restart
    if (launch) return when (launchStep) {
        1 -> ProgressBand(0, 15)
        2 -> when (phase) {
            ProgressPhase.Extract -> ProgressBand(17, 21)
            ProgressPhase.Organize, ProgressPhase.Merge -> ProgressBand(21, 25)
            else -> ProgressBand(15, 18)
        }
        3 -> when (phase) {
            ProgressPhase.Fingerprint -> ProgressBand(29, 60)
            ProgressPhase.Find -> ProgressBand(60, 63)
            ProgressPhase.Match -> ProgressBand(63, 77)
            ProgressPhase.Compile -> ProgressBand(77, 82)
            ProgressPhase.Activate -> ProgressBand(82, 85)
            else -> ProgressBand(25, 36)
        }
        4 -> ProgressBand(85, 99)
        else -> ProgressBand(0, 4)
    }
    return when (phase) {
        ProgressPhase.Prepare, ProgressPhase.LaunchStep -> when {
            online -> ProgressBand(0, 4)
            kind == TaskKind.Transfer -> ProgressBand(0, 8)
            else -> ProgressBand(0, 65)
        }
        ProgressPhase.Cache, ProgressPhase.Connect, ProgressPhase.Retry -> ProgressBand(2, 5)
        ProgressPhase.Download -> ProgressBand(5, 65)
        ProgressPhase.Verify -> ProgressBand(65, 67)
        ProgressPhase.Digest, ProgressPhase.Validate -> if (online) ProgressBand(67, 69) else ProgressBand(1, 8)
        ProgressPhase.ReadLocal -> ProgressBand(1, 35)
        ProgressPhase.Extract -> if (online) ProgressBand(69, 77) else ProgressBand(8, 35)
        ProgressPhase.Scan -> if (online) ProgressBand(77, 78) else ProgressBand(35, 38)
        ProgressPhase.Organize, ProgressPhase.Merge -> if (online) ProgressBand(78, 85) else ProgressBand(38, 63)
        ProgressPhase.Manifest, ProgressPhase.PatchManifest -> if (online) ProgressBand(85, 86) else ProgressBand(63, 65)
        ProgressPhase.Find, ProgressPhase.Fingerprint -> if (online) ProgressBand(86, 88) else ProgressBand(65, 69)
        ProgressPhase.Match -> if (online) ProgressBand(88, 95) else ProgressBand(69, 90)
        ProgressPhase.Compile -> if (online) ProgressBand(95, 97) else ProgressBand(90, 96)
        ProgressPhase.Activate -> ProgressBand(97, 99)
        ProgressPhase.Export -> ProgressBand(8, 99)
        ProgressPhase.Import -> ProgressBand(8, 88)
        ProgressPhase.MergeResources -> ProgressBand(88, 99)
        ProgressPhase.ApkPrepare, ProgressPhase.ApkCache -> ProgressBand(0, 4)
        ProgressPhase.ApkBase -> ProgressBand(4, 9)
        ProgressPhase.ApkDelta -> ProgressBand(9, 60)
        ProgressPhase.ApkPatchCheck -> ProgressBand(60, 64)
        ProgressPhase.ApkBuild -> ProgressBand(64, 91)
        ProgressPhase.ApkFull, ProgressPhase.ApkFallback -> ProgressBand(4, 94)
        ProgressPhase.ApkVerify -> ProgressBand(94, 99)
    }
}

/** Allocate retries and fallbacks the remaining space, without losing earlier progress. */
internal class ProgressPlan {
    private var previous: ProgressBand? = null
    private var lastFraction: Float? = null
    private var origin = 0f
    private var limit = 0f

    fun target(band: ProgressBand, fraction: Float?, shown: Float): Float {
        val restart = fraction != null && fraction < (lastFraction ?: Float.POSITIVE_INFINITY)
        if (band != previous || restart) {
            origin = maxOf(shown, band.start / 100f)
            limit = band.end / 100f
            // A failed checksum can send us back to download after its original
            // budget is spent. Allocate a portion of the remaining distance.
            if (fraction != null && shown > band.start / 100f && limit - origin < .025f) {
                limit = maxOf(limit, origin + (.99f - origin) * .4f)
            }
        }
        previous = band
        lastFraction = fraction
        val next = if (fraction == null) limit else origin + (limit - origin) * fraction
        return next.coerceIn(shown, .99f)
    }
}
