package com.example.limbuszhcn

import com.lody.virtual.client.hook.delegate.LimbusOrientationManager

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.Crossfade
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.LinearOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.CutCornerShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.limbuszhcn.container.CachedPatchMetadata
import com.example.limbuszhcn.container.ContainerStatus
import com.example.limbuszhcn.container.SandboxAccounts
import com.example.limbuszhcn.container.AccountGuard
import com.example.limbuszhcn.container.SandboxAccount
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import com.example.limbuszhcn.gamefs.PatchInstallSummary
import com.example.limbuszhcn.ui.ReleaseNotesMarkdownBox
import com.example.limbuszhcn.ui.theme.LimbusSuccess
import com.example.limbuszhcn.update.GitHubPackReleaseInfo
import com.example.limbuszhcn.update.IncrementalPatchUiState
import com.example.limbuszhcn.update.LauncherUpdateRelease
import com.example.limbuszhcn.update.LauncherUpdateState
import com.example.limbuszhcn.update.TranslationSource
import com.example.limbuszhcn.update.TranslationSourceCheckState
import com.example.limbuszhcn.update.TranslationSourceKind
import com.example.limbuszhcn.update.TranslationSourceStore
import java.io.File
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

private enum class HostTab(val index: String, val label: String) {
    Launch("01", "启程"),
    Translation("02", "汉化"),
    Maintenance("03", "维护")
}

private val PanelShape = CutCornerShape(
    topStart = 4.dp,
    topEnd = 22.dp,
    bottomEnd = 4.dp,
    bottomStart = 14.dp
)

private val ControlShape = CutCornerShape(
    topStart = 4.dp,
    topEnd = 12.dp,
    bottomEnd = 4.dp,
    bottomStart = 12.dp
)

@Composable
internal fun LimbusPeScreenRedesign(
    containerStatus: ContainerStatus,
    accountRefresh: Int = 0,
    readGoogleAccounts: () -> SandboxAccounts? = { null },
    onRemoveGoogleAccount: (String, SandboxAccounts) -> Unit = { _, _ -> },
    lastInstall: PatchInstallSummary?,
    cachedMeta: CachedPatchMetadata?,
    fontStatus: String,
    dropInPath: String,
    translationEnabled: Boolean,
    compatibilityReport: DeviceCompatibilityReport,
    translationSources: List<TranslationSource> = TranslationSourceStore.BUILTIN_SOURCES,
    selectedTranslationSource: TranslationSource = TranslationSourceStore.DEFAULT_SOURCE,
    translationSourceCheckState: TranslationSourceCheckState = TranslationSourceCheckState.Idle,
    showTranslationUpdateBadge: Boolean = false,
    autoCheckTranslationSourceEnabled: Boolean = false,
    onToggleAutoCheckTranslationSource: (Boolean) -> Unit = {},
    forceOpenGlEsEnabled: Boolean = false,
    onToggleForceOpenGlEs: (Boolean) -> Unit = {},
    onOpenTranslationTab: () -> Unit = {},
    onCheckTranslationSourceUpdateClick: () -> Unit = {},
    incrementalPatchState: IncrementalPatchUiState = IncrementalPatchUiState.Idle,
    buttonTask: ButtonTask?,
    showIndexRestartHint: Boolean,
    gameRunning: Boolean,
    message: String,
    onCancelTask: (() -> Unit)?,
    onToggleTranslationEnabled: (Boolean) -> Unit,
    onManagePacksClick: () -> Unit = {},
    onImportArchiveClick: () -> Unit,
    onImportFolderClick: () -> Unit,
    onScanDropInAndRefreshClick: () -> Unit,
    onLaunchGameClick: () -> Unit,
    onRestartGameClick: () -> Unit,
    onRequestBatteryOptimization: () -> Unit,
    onOpenCompatibilitySettings: () -> Unit,
    onSyncInstalledGame: () -> Unit,
    onSelectTranslationSource: (String) -> Unit = {},
    onAddTranslationSource: (name: String, url: String) -> String? = { _, _ -> null },
    onUpdateTranslationSource: (id: String, name: String, url: String) -> String? = { _, _, _ -> null },
    onDeleteTranslationSource: (String) -> Unit = {},
    onPullFromGithubClick: () -> Unit,
    onCheckIncrementalPatchClick: () -> Unit = {},
    onApplyIncrementalPatchClick: (GitHubPackReleaseInfo) -> Unit = {},
    onExportResources: () -> Unit,
    onImportResources: () -> Unit,
    onExportDebugLogs: () -> Unit,
    hasDropInAccess: Boolean = true,
    onRequestDropInAccessClick: () -> Unit = {},
    selectedAppIcon: AppIconPreset = AppIconPreset.defaultPreset,
    onSelectAppIcon: (AppIconPreset) -> Unit = {},
    screenOrientationMode: Int = LimbusOrientationManager.MODE_AUTO_SENSOR,
    onScreenOrientationModeChange: (Int) -> Unit = {},
    launcherUpdateState: LauncherUpdateState = LauncherUpdateState.Idle,
    showUpdateBadge: Boolean = false,
    onOpenSettingsClick: () -> Unit = {},
    onCheckLauncherUpdateClick: () -> Unit = {},
    onDownloadLauncherUpdateClick: (LauncherUpdateRelease) -> Unit = {},
    onCancelLauncherUpdateDownloadClick: () -> Unit = {},
    onInstallLauncherUpdateClick: (File) -> Unit = {},
    onDismissLauncherUpdateClick: (LauncherUpdateRelease) -> Unit = {},
    taskProgress: () -> TaskProgress = { TaskProgress("") },
    completionMillis: () -> Float = { 0f },
    resultHint: String? = null
) {
    var selectedTab by remember { mutableStateOf(HostTab.Launch) }
    var showSettings by remember { mutableStateOf(false) }

    // The update keeps running when the user leaves Settings.
    val download = launcherUpdateState as? LauncherUpdateState.Downloading
    val ready = launcherUpdateState as? LauncherUpdateState.ReadyToInstall
    val apkProgress = rememberProgress(
        (download?.release ?: ready?.release)?.updateKey,
        TaskKind.Other, download?.progress, complete = ready != null
    )
    val busy = buttonTask != null
    BackHandler(enabled = showSettings || busy) {
        showSettings = false
    }

    val launchHint = when {
        gameRunning && translationEnabled && showIndexRestartHint -> "汉化已更新，重新启动后生效"
        gameRunning -> "游戏进程仍在运行，可直接返回，无需重新检查环境"
        !translationEnabled -> "当前以纯净官方原版模式启动"
        lastInstall?.indexActivated == true -> "汉化 v${lastInstall.version} 已挂载"
        cachedMeta != null -> "登录并下载资源后将自动启用汉化"
        else -> "同步宿主机正版游戏后进入"
    }

    Scaffold(
        modifier = Modifier.fillMaxSize(),
        containerColor = MaterialTheme.colorScheme.background,
        topBar = {
            TerminalTopBar(
                iconRes = selectedAppIcon.iconRes,
                inSettings = showSettings,
                showUpdateBadge = showUpdateBadge,
                onSettingsToggle = {
                    if (showSettings) {
                        showSettings = false
                    } else {
                        showSettings = true
                        onOpenSettingsClick()
                    }
                }
            )
        },
        bottomBar = {
            TerminalBottomBar(
                selectedTab = selectedTab,
                launchHint = launchHint,
                task = buttonTask,
                completionMillis = completionMillis,
                resultHint = resultHint,
                progress = taskProgress,
                onCancelTask = onCancelTask,
                gameRunning = gameRunning,
                showTranslationUpdateBadge = showTranslationUpdateBadge &&
                    (showSettings || selectedTab != HostTab.Translation),
                onTabSelected = { tab ->
                    showSettings = false
                    selectedTab = tab
                    if (tab == HostTab.Translation) {
                        onOpenTranslationTab()
                    }
                },
                onLaunchGameClick = onLaunchGameClick,
                onRestartGameClick = onRestartGameClick
            )
        }
    ) { innerPadding ->
        val currentPage = if (showSettings) null else selectedTab
        AnimatedContent(
            targetState = currentPage,
            modifier = Modifier.fillMaxSize().padding(innerPadding),
            transitionSpec = {
                val settings = initialState == null || targetState == null
                val direction = if ((targetState?.ordinal ?: Int.MAX_VALUE) >
                    (initialState?.ordinal ?: Int.MAX_VALUE)) 1 else -1
                val distance = if (settings) 4 else 10
                (slideInHorizontally(tween(230)) { direction * it / distance } +
                    fadeIn(tween(185, 35))) togetherWith
                    (slideOutHorizontally(tween(180)) { -direction * it / distance } +
                        fadeOut(tween(120)))
            },
            label = "Host page"
        ) { page ->
            Box(if (page == currentPage) Modifier else Modifier.blockInput()) {
                if (page == null) {
                    SettingsPage(
                        busy = busy,
                        gameRunning = gameRunning,
                        message = message,
                        selectedAppIcon = selectedAppIcon,
                        onSelectAppIcon = onSelectAppIcon,
                        screenOrientationMode = screenOrientationMode,
                        onScreenOrientationModeChange = onScreenOrientationModeChange,
                        autoCheckTranslationSourceEnabled = autoCheckTranslationSourceEnabled,
                        onToggleAutoCheckTranslationSource = onToggleAutoCheckTranslationSource,
                        forceOpenGlEsEnabled = forceOpenGlEsEnabled,
                        onToggleForceOpenGlEs = onToggleForceOpenGlEs,
                        launcherUpdateState = launcherUpdateState,
                        apkProgress = apkProgress,
                        onCheckLauncherUpdateClick = onCheckLauncherUpdateClick,
                        onDownloadLauncherUpdateClick = onDownloadLauncherUpdateClick,
                        onCancelLauncherUpdateDownloadClick = onCancelLauncherUpdateDownloadClick,
                        onInstallLauncherUpdateClick = onInstallLauncherUpdateClick,
                        onDismissLauncherUpdateClick = onDismissLauncherUpdateClick
                    )
                } else {
                    when (page) {
                        HostTab.Launch -> LaunchPage(
                            busy = busy,
                            containerStatus = containerStatus,
                            lastInstall = lastInstall,
                            fontStatus = fontStatus,
                            translationEnabled = translationEnabled,
                            compatibilityReport = compatibilityReport,
                            message = message,
                            iconRes = selectedAppIcon.iconRes,
                            onRequestBatteryOptimization = onRequestBatteryOptimization,
                            onOpenCompatibilitySettings = onOpenCompatibilitySettings
                        )

                        HostTab.Translation -> TranslationPage(
                            lastInstall = lastInstall,
                            cachedMeta = cachedMeta,
                            fontStatus = fontStatus,
                            dropInPath = dropInPath,
                            translationEnabled = translationEnabled,
                            busy = busy,
                            message = message,
                            hasDropInAccess = hasDropInAccess,
                            translationSources = translationSources,
                            selectedTranslationSource = selectedTranslationSource,
                            translationSourceCheckState = translationSourceCheckState,
                            incrementalPatchState = incrementalPatchState,
                            onToggleTranslationEnabled = onToggleTranslationEnabled,
                            onSelectTranslationSource = onSelectTranslationSource,
                            onAddTranslationSource = onAddTranslationSource,
                            onUpdateTranslationSource = onUpdateTranslationSource,
                            onDeleteTranslationSource = onDeleteTranslationSource,
                            onPullFromGithubClick = onPullFromGithubClick,
                            onCheckTranslationSourceUpdateClick = onCheckTranslationSourceUpdateClick,
                            onCheckIncrementalPatchClick = onCheckIncrementalPatchClick,
                            onApplyIncrementalPatchClick = onApplyIncrementalPatchClick,
                            onManagePacksClick = onManagePacksClick,
                            onImportArchiveClick = onImportArchiveClick,
                            onImportFolderClick = onImportFolderClick,
                            onScanDropInAndRefreshClick = onScanDropInAndRefreshClick,
                            onRequestDropInAccessClick = onRequestDropInAccessClick
                        )

                        HostTab.Maintenance -> MaintenancePage(
                            containerStatus = containerStatus,
                            accountRefresh = accountRefresh,
                            readGoogleAccounts = readGoogleAccounts,
                            onRemoveGoogleAccount = onRemoveGoogleAccount,
                            gameRunning = gameRunning,
                            busy = busy,
                            message = message,
                            onSyncInstalledGame = onSyncInstalledGame,
                            onExportResources = onExportResources,
                            onImportResources = onImportResources,
                            onExportDebugLogs = onExportDebugLogs
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun TerminalTopBar(
    iconRes: Int = AppIconPreset.defaultPreset.iconRes,
    inSettings: Boolean = false,
    showUpdateBadge: Boolean = false,
    onSettingsToggle: () -> Unit = {}
) {
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .background(
                Brush.verticalGradient(
                    listOf(
                        MaterialTheme.colorScheme.surface,
                        MaterialTheme.colorScheme.background
                    )
                )
            )
            .statusBarsPadding()
            .padding(horizontal = 18.dp, vertical = 14.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .width(3.dp)
                    .height(42.dp)
                    .background(MaterialTheme.colorScheme.primary)
            )
            Spacer(modifier = Modifier.width(12.dp))
            Image(
                painter = painterResource(iconRes),
                contentDescription = null,
                contentScale = ContentScale.Crop,
                modifier = Modifier
                    .size(42.dp)
                    .clip(RoundedCornerShape(8.dp))
            )
            Spacer(modifier = Modifier.width(12.dp))
            Column(verticalArrangement = Arrangement.spacedBy(1.dp)) {
                Text(
                    text = "LIMBUS COMPANY",
                    color = MaterialTheme.colorScheme.onSurface,
                    style = MaterialTheme.typography.titleLarge,
                    fontWeight = FontWeight.Black,
                    fontSize = 18.sp,
                    letterSpacing = 0.4.sp,
                    maxLines = 1,
                    softWrap = false
                )
                Text(
                    text = "汉化终端 // v${BuildConfig.VERSION_NAME}",
                    color = MaterialTheme.colorScheme.secondary,
                    style = MaterialTheme.typography.labelSmall,
                    fontFamily = FontFamily.Monospace,
                    letterSpacing = 0.3.sp,
                    maxLines = 1,
                    softWrap = false
                )
            }
            Spacer(modifier = Modifier.weight(1f))
            if (inSettings) {
                Surface(
                    onClick = onSettingsToggle,
                    shape = ControlShape,
                    color = MaterialTheme.colorScheme.primaryContainer,
                    border = BorderStroke(1.dp, MaterialTheme.colorScheme.primary.copy(alpha = 0.45f)),
                    modifier = Modifier
                        .height(42.dp)
                        .semantics { contentDescription = "返回主界面" }
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier.padding(horizontal = 12.dp)
                    ) {
                        TerminalBackArrowIcon(
                            color = MaterialTheme.colorScheme.onPrimaryContainer,
                            modifier = Modifier.size(16.dp)
                        )
                        Text(
                            text = "返回",
                            color = MaterialTheme.colorScheme.onPrimaryContainer,
                            style = MaterialTheme.typography.labelMedium,
                            fontWeight = FontWeight.Bold,
                            maxLines = 1,
                            softWrap = false
                        )
                    }
                }
            } else {
                Box(modifier = Modifier.size(42.dp)) {
                    Surface(
                        onClick = onSettingsToggle,
                        shape = ControlShape,
                        color = MaterialTheme.colorScheme.primaryContainer,
                        border = BorderStroke(
                            1.dp,
                            if (showUpdateBadge) MaterialTheme.colorScheme.primary.copy(alpha = 0.7f)
                            else MaterialTheme.colorScheme.outline.copy(alpha = 0.35f)
                        ),
                        modifier = Modifier
                            .fillMaxSize()
                            .semantics { contentDescription = "终端设置" }
                    ) {
                        Box(contentAlignment = Alignment.Center) {
                            TerminalGearIcon(
                                color = MaterialTheme.colorScheme.onPrimaryContainer,
                                modifier = Modifier.size(21.dp)
                            )
                        }
                    }
                    if (showUpdateBadge) {
                        Box(
                            modifier = Modifier
                                .align(Alignment.TopEnd)
                                .offset(x = 2.dp, y = (-2).dp)
                                .size(9.dp)
                                .clip(CircleShape)
                                .background(MaterialTheme.colorScheme.primary)
                                .border(1.5.dp, MaterialTheme.colorScheme.background, CircleShape)
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun TerminalGearIcon(color: Color, modifier: Modifier = Modifier) {
    Canvas(modifier = modifier) {
        val cx = size.width / 2f
        val cy = size.height / 2f
        val rOuter = size.minDimension * 0.46f
        val rInner = size.minDimension * 0.33f
        val rHole = size.minDimension * 0.16f
        val teeth = 8
        val path = Path()
        val step = (2.0 * PI) / (teeth * 4)
        for (i in 0 until teeth * 4) {
            val angle = i * step - PI / 2.0
            val r = if (i % 4 == 0 || i % 4 == 1) rOuter else rInner
            val x = cx + (r * cos(angle)).toFloat()
            val y = cy + (r * sin(angle)).toFloat()
            if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
        }
        path.close()
        drawPath(path = path, color = color, style = Stroke(width = size.minDimension * 0.095f, join = StrokeJoin.Round))
        drawCircle(
            color = color,
            radius = rHole,
            center = Offset(cx, cy),
            style = Stroke(width = size.minDimension * 0.095f)
        )
    }
}

@Composable
private fun TerminalBackArrowIcon(color: Color, modifier: Modifier = Modifier) {
    Canvas(modifier = modifier) {
        val w = size.width
        val h = size.height
        val stroke = Stroke(width = size.minDimension * 0.14f, cap = StrokeCap.Round, join = StrokeJoin.Round)
        val path = Path().apply {
            moveTo(w * 0.58f, h * 0.20f)
            lineTo(w * 0.24f, h * 0.50f)
            lineTo(w * 0.58f, h * 0.80f)
        }
        drawPath(path = path, color = color, style = stroke)
        drawLine(
            color = color,
            start = Offset(w * 0.28f, h * 0.50f),
            end = Offset(w * 0.84f, h * 0.50f),
            strokeWidth = stroke.width,
            cap = StrokeCap.Round
        )
    }
}

@Composable
private fun TerminalBottomBar(
    selectedTab: HostTab,
    launchHint: String,
    task: ButtonTask?,
    completionMillis: () -> Float,
    resultHint: String?,
    progress: () -> TaskProgress,
    onCancelTask: (() -> Unit)?,
    gameRunning: Boolean,
    showTranslationUpdateBadge: Boolean = false,
    onTabSelected: (HostTab) -> Unit,
    onLaunchGameClick: () -> Unit,
    onRestartGameClick: () -> Unit
) {
    val busy = task != null
    val showBoth = task?.showBoth ?: gameRunning
    val update = progress()
    val overall = rememberProgress(task?.startedAtMs, task?.kind ?: TaskKind.Other,
        update.takeIf { task != null && task.outcome == null })
    Surface(
        color = MaterialTheme.colorScheme.background,
        tonalElevation = 0.dp,
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier
                .navigationBarsPadding()
                .padding(horizontal = 14.dp, vertical = 10.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            val hintColor by animateColorAsState(
                if (resultHint != null) LimbusSuccess else MaterialTheme.colorScheme.onSurfaceVariant,
                tween(180), label = "Task result"
            )
            Text(
                text = resultHint ?: task?.hint(update, launchHint, overall.percent) ?: launchHint,
                modifier = Modifier.fillMaxWidth(),
                maxLines = if (busy || resultHint != null) 1 else Int.MAX_VALUE,
                overflow = TextOverflow.Ellipsis,
                color = hintColor,
                style = MaterialTheme.typography.labelSmall,
                textAlign = TextAlign.Center
            )
            TaskButtonSlot(task?.takeUnless { it.useRestartButton }, update, overall, completionMillis, onCancelTask) {
                MotionButton(
                    onClick = { if (!busy) onLaunchGameClick() },
                    enabled = !busy || task?.outcome == TaskOutcome.Success && !task.useRestartButton,
                    shape = ControlShape,
                    colors = ButtonDefaults.buttonColors(
                        containerColor = MaterialTheme.colorScheme.primary,
                        contentColor = MaterialTheme.colorScheme.onPrimary
                    ),
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(54.dp)
                ) {
                    Text(
                        text = if (showBoth) "返回游戏" else "进入《边狱公司》",
                        style = MaterialTheme.typography.titleMedium,
                        fontWeight = FontWeight.Black,
                        letterSpacing = 0.8.sp
                    )
                }
            }
            if (showBoth) {
                TaskButtonSlot(task?.takeIf { it.useRestartButton }, update, overall, completionMillis) {
                    MotionOutlinedButton(
                        onClick = { if (!busy) onRestartGameClick() },
                        enabled = !busy || task?.outcome == TaskOutcome.Success && task.useRestartButton,
                        shape = ControlShape,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(44.dp)
                    ) {
                        Text(
                            text = "重新启动并校验",
                            style = MaterialTheme.typography.titleSmall,
                            fontWeight = FontWeight.SemiBold
                        )
                    }
                }
            }
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(ControlShape)
                    .background(MaterialTheme.colorScheme.surface)
                    .padding(4.dp)
            ) {
                HostTab.values().forEach { tab ->
                    val selected = tab == selectedTab
                    val tabColor by animateColorAsState(
                        if (selected) MaterialTheme.colorScheme.surfaceVariant else Color.Transparent,
                        tween(160), label = "Tab highlight"
                    )
                    val showDot = tab == HostTab.Translation && showTranslationUpdateBadge
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .clip(RoundedCornerShape(6.dp))
                            .background(tabColor)
                            .clickable { onTabSelected(tab) }
                            .padding(vertical = 8.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Column(
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.spacedBy(1.dp)
                        ) {
                            Text(
                                text = tab.index,
                                color = if (selected) MaterialTheme.colorScheme.primary
                                else MaterialTheme.colorScheme.onSurfaceVariant,
                                style = MaterialTheme.typography.labelSmall,
                                fontFamily = FontFamily.Monospace
                            )
                            Text(
                                text = tab.label,
                                color = if (selected) MaterialTheme.colorScheme.onSurface
                                else MaterialTheme.colorScheme.onSurfaceVariant,
                                style = MaterialTheme.typography.labelLarge,
                                fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium
                            )
                        }
                        if (showDot) {
                            Box(
                                modifier = Modifier
                                    .align(Alignment.TopEnd)
                                    .padding(top = 4.dp, end = 12.dp)
                                    .size(8.dp)
                                    .clip(CircleShape)
                                    .background(MaterialTheme.colorScheme.primary)
                                    .border(1.5.dp, MaterialTheme.colorScheme.surface, CircleShape)
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun LaunchPage(
    busy: Boolean,
    containerStatus: ContainerStatus,
    lastInstall: PatchInstallSummary?,
    fontStatus: String,
    translationEnabled: Boolean,
    compatibilityReport: DeviceCompatibilityReport,
    message: String,
    iconRes: Int = AppIconPreset.defaultPreset.iconRes,
    onRequestBatteryOptimization: () -> Unit,
    onOpenCompatibilitySettings: () -> Unit
) {
    PageColumn {
        PageHeading(
            index = "01",
            title = "启动台",
            subtitle = "先确认运行环境，再继续进入公司。"
        )
        MissionPanel(
            containerStatus = containerStatus,
            lastInstall = lastInstall,
            fontStatus = fontStatus,
            translationEnabled = translationEnabled,
            iconRes = iconRes
        )
        SystemMessage(message)
        SectionCard(
            title = "运行保障",
            badge = compatibilityReport.statusLabel
        ) {
            StatusLine(
                label = "设备",
                value = "${compatibilityReport.deviceLabel} · ${compatibilityReport.androidLabel}"
            )
            StatusLine(
                label = "ABI",
                value = compatibilityReport.abiLabel
            )
            StatusLine(
                label = "电池优化",
                value = compatibilityReport.batteryOptimizationStatus
            )
            Text(
                text = "Google 登录跨进程跳转或认证返回游戏时，国产系统可能拦截界面或清理后台。建议允许本应用的“自启动”“后台高耗电”“关联启动”与“后台弹出界面”。",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall
            )
            MotionButton(
                onClick = onRequestBatteryOptimization,
                enabled = !busy && !compatibilityReport.isIgnoringBatteryOptimizations,
                shape = ControlShape,
                modifier = Modifier.fillMaxWidth()
            ) {
                Text(
                    if (compatibilityReport.isIgnoringBatteryOptimizations) {
                        "后台省电限制已放行"
                    } else {
                        "一键允许后台运行"
                    }
                )
            }
            MotionOutlinedButton(
                onClick = onOpenCompatibilitySettings,
                enabled = !busy,
                shape = ControlShape,
                modifier = Modifier.fillMaxWidth()
            ) {
                Text("检查后台运行与自启动设置")
            }
        }
        Spacer(modifier = Modifier.height(4.dp))
    }
}

@Composable
private fun MissionPanel(
    containerStatus: ContainerStatus,
    lastInstall: PatchInstallSummary?,
    fontStatus: String,
    translationEnabled: Boolean,
    iconRes: Int = AppIconPreset.defaultPreset.iconRes
) {
    val translationReady = translationEnabled && lastInstall?.indexActivated == true
    val translationValue = when {
        !translationEnabled -> "原版模式"
        translationReady -> "v${lastInstall?.version}"
        else -> "待导入"
    }
    val gameValue = if (containerStatus.gameImported) {
        "已同步 · ${containerStatus.importedSplits} split"
    } else {
        "待同步"
    }

    Surface(
        shape = PanelShape,
        color = MaterialTheme.colorScheme.surface,
        border = BorderStroke(
            1.dp,
            MaterialTheme.colorScheme.outline.copy(alpha = 0.55f)
        ),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier
                .background(
                    Brush.linearGradient(
                        listOf(
                            MaterialTheme.colorScheme.primaryContainer.copy(alpha = 0.72f),
                            MaterialTheme.colorScheme.surface,
                            MaterialTheme.colorScheme.surface
                        )
                    )
                )
                .padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Image(
                    painter = painterResource(iconRes),
                    contentDescription = null,
                    contentScale = ContentScale.Crop,
                    modifier = Modifier
                        .size(58.dp)
                        .clip(ControlShape)
                )
                Spacer(modifier = Modifier.width(12.dp))
                Column(
                    modifier = Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(2.dp)
                ) {
                    Text(
                        text = "边狱公司",
                        style = MaterialTheme.typography.headlineSmall,
                        fontWeight = FontWeight.Black
                    )
                    Text(
                        text = "PROJECT MOON // VM",
                        color = MaterialTheme.colorScheme.secondary,
                        style = MaterialTheme.typography.labelSmall,
                        fontFamily = FontFamily.Monospace,
                        maxLines = 1,
                        softWrap = false
                    )
                }
                Surface(
                    shape = ControlShape,
                    color = if (translationReady || !translationEnabled) {
                        MaterialTheme.colorScheme.secondaryContainer
                    } else {
                        MaterialTheme.colorScheme.primaryContainer
                    }
                ) {
                    Text(
                        text = when {
                            !translationEnabled -> "原版"
                            translationReady -> "汉化就绪"
                            else -> "待配置"
                        },
                        modifier = Modifier.padding(horizontal = 9.dp, vertical = 5.dp),
                        color = MaterialTheme.colorScheme.onSecondaryContainer,
                        style = MaterialTheme.typography.labelSmall,
                        fontWeight = FontWeight.Bold
                    )
                }
            }
            HorizontalDivider(
                color = MaterialTheme.colorScheme.outline.copy(alpha = 0.45f)
            )
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Column(
                    modifier = Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    StatusTile(
                        label = "VIRTUALAPP",
                        value = if (containerStatus.available) "引擎已就绪" else "不可用",
                        ready = containerStatus.available,
                        modifier = Modifier.fillMaxWidth()
                    )
                    StatusTile(
                        label = "TRANSLATION",
                        value = translationValue,
                        ready = translationReady || !translationEnabled,
                        modifier = Modifier.fillMaxWidth()
                    )
                }
                Column(
                    modifier = Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    StatusTile(
                        label = "OFFICIAL GAME",
                        value = gameValue,
                        ready = containerStatus.gameImported,
                        modifier = Modifier.fillMaxWidth()
                    )
                    StatusTile(
                        label = "GOOGLE LOGIN",
                        value = "microG / FakeStore",
                        ready = containerStatus.available,
                        modifier = Modifier.fillMaxWidth()
                    )
                }
            }
            StatusLine(
                label = "中文字体",
                value = fontStatus
            )
        }
    }
}

@Composable
private fun TranslationPage(
    lastInstall: PatchInstallSummary?,
    cachedMeta: CachedPatchMetadata?,
    fontStatus: String,
    dropInPath: String,
    translationEnabled: Boolean,
    busy: Boolean,
    message: String,
    hasDropInAccess: Boolean = true,
    translationSources: List<TranslationSource>,
    selectedTranslationSource: TranslationSource,
    translationSourceCheckState: TranslationSourceCheckState,
    incrementalPatchState: IncrementalPatchUiState,
    onToggleTranslationEnabled: (Boolean) -> Unit,
    onSelectTranslationSource: (String) -> Unit,
    onAddTranslationSource: (name: String, url: String) -> String?,
    onUpdateTranslationSource: (id: String, name: String, url: String) -> String?,
    onDeleteTranslationSource: (String) -> Unit,
    onPullFromGithubClick: () -> Unit,
    onCheckTranslationSourceUpdateClick: () -> Unit,
    onCheckIncrementalPatchClick: () -> Unit,
    onApplyIncrementalPatchClick: (GitHubPackReleaseInfo) -> Unit,
    onManagePacksClick: () -> Unit = {},
    onImportArchiveClick: () -> Unit,
    onImportFolderClick: () -> Unit,
    onScanDropInAndRefreshClick: () -> Unit,
    onRequestDropInAccessClick: () -> Unit = {}
) {
    var showSourceDialog by remember { mutableStateOf(false) }

    val hasBasePack = cachedMeta != null || lastInstall != null
    val versionDisplay = when {
        lastInstall != null -> "v${lastInstall.version}（已激活）"
        cachedMeta != null -> "v${cachedMeta.version}（待游戏资源）"
        else -> "尚未导入"
    }
    val jsonCountDisplay = when {
        lastInstall != null -> "${lastInstall.availableSourceFiles} / ${lastInstall.candidateSourceFiles} 个文件"
        cachedMeta != null -> "${cachedMeta.jsonFileCount} 个文件（已缓存）"
        else -> "0 个文件"
    }

    Column(modifier = Modifier.fillMaxSize()) {
        if (message.isNotBlank()) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp)
                    .padding(top = 12.dp, bottom = 4.dp)
            ) {
                SystemMessage(message)
            }
        }
        Box(modifier = Modifier.weight(1f)) {
            PageColumn {
                PageHeading(
                    index = "02",
                    title = "语言覆写",
                    subtitle = "管理汉化源、增量更新、本地包与运行时索引。"
                )
                SectionCard(
                    title = "语言覆盖",
                    badge = if (translationEnabled) "汉化开启" else "原版直连"
                ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(
                    modifier = Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(2.dp)
                ) {
                    Text(
                        text = "运行时文本替换",
                        style = MaterialTheme.typography.titleMedium,
                        fontWeight = FontWeight.Bold
                    )
                    Crossfade(translationEnabled, animationSpec = tween(160), label = "Language mode") { enabled ->
                        Text(
                            text = if (enabled) "中文文本与字体注入已启用"
                            else "游戏将以官方原始语言运行",
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            style = MaterialTheme.typography.bodySmall
                        )
                    }
                }
                Switch(
                    checked = translationEnabled,
                    onCheckedChange = onToggleTranslationEnabled,
                    enabled = !busy
                )
            }
            HorizontalDivider(
                color = MaterialTheme.colorScheme.outline.copy(alpha = 0.4f)
            )
            StatusLine(label = "当前汉化版本", value = versionDisplay)
            StatusLine(label = "本地化文件", value = jsonCountDisplay)
            StatusLine(label = "中文字体", value = fontStatus)
            if (!cachedMeta?.notice.isNullOrBlank()) {
                InfoStrip(cachedMeta?.notice.orEmpty())
            }
            StatusLine(label = "公共热投递专区", value = dropInPath)
            Text(
                text = "支持直接放入任意符合官方文件结构的中文汉化包，运行时自动对齐，不改写游戏校验文件。",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall
            )
            if (!hasDropInAccess) {
                Surface(
                    shape = ControlShape,
                    color = MaterialTheme.colorScheme.errorContainer.copy(alpha = 0.4f),
                    border = BorderStroke(
                        1.dp,
                        MaterialTheme.colorScheme.error.copy(alpha = 0.55f)
                    ),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Column(
                        modifier = Modifier.padding(12.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Text(
                            text = "未获得「所有文件访问权限」：Android 11 及以上系统在重装启动器后，外部文件管理器放入该目录的汉化包将无法被检测。",
                            color = MaterialTheme.colorScheme.onSurface,
                            style = MaterialTheme.typography.bodySmall
                        )
                        MotionButton(
                            onClick = onRequestDropInAccessClick,
                            enabled = !busy,
                            shape = ControlShape,
                            modifier = Modifier.fillMaxWidth()
                        ) {
                            Text("授权访问公共热投递目录")
                        }
                    }
                }
            }
        }
                SectionCard(
                    title = "在线汉化源",
                    badge = selectedTranslationSource.name
                ) {
                    Surface(
                        onClick = { showSourceDialog = true },
                        enabled = !busy,
                        shape = ControlShape,
                        color = MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.4f),
                        border = BorderStroke(
                            1.dp,
                            MaterialTheme.colorScheme.outline.copy(alpha = 0.45f)
                        ),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 12.dp, vertical = 10.dp),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Column(
                                modifier = Modifier.weight(1f),
                                verticalArrangement = Arrangement.spacedBy(2.dp)
                            ) {
                                Text(
                                    text = selectedTranslationSource.name,
                                    style = MaterialTheme.typography.bodyMedium,
                                    fontWeight = FontWeight.Bold,
                                    color = MaterialTheme.colorScheme.onSurface,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                                Text(
                                    text = summarizeGitHubRepo(selectedTranslationSource.releaseUrl),
                                    style = MaterialTheme.typography.labelSmall,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    fontFamily = FontFamily.Monospace,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }
                            Spacer(modifier = Modifier.width(8.dp))
                            Text(
                                text = "选择 / 添加 ›",
                                style = MaterialTheme.typography.labelMedium,
                                fontWeight = FontWeight.Bold,
                                color = MaterialTheme.colorScheme.primary
                            )
                        }
                    }
                    if (selectedTranslationSource.kind == TranslationSourceKind.MEOWPHISTO) {
                        Text(
                            text = "该源同步发布全量包与增量包：此处仅下载完整全量包并全部覆盖；轻量增量尝鲜请直接使用下方增量更新。",
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            style = MaterialTheme.typography.bodySmall
                        )
                    } else {
                        Text(
                            text = "点击上方可切换内置汉化源或添加自定义 GitHub 仓库源（下载全量包会自动排除增量补丁）。",
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                            style = MaterialTheme.typography.bodySmall
                        )
                    }
                    val activeSourceCheck = when (translationSourceCheckState) {
                        is TranslationSourceCheckState.Checking ->
                            translationSourceCheckState.takeIf { it.sourceId == selectedTranslationSource.id }
                        is TranslationSourceCheckState.UpdateAvailable ->
                            translationSourceCheckState.takeIf { it.info.sourceId == selectedTranslationSource.id }
                        is TranslationSourceCheckState.UpToDate ->
                            translationSourceCheckState.takeIf { it.info.sourceId == selectedTranslationSource.id }
                        is TranslationSourceCheckState.Error ->
                            translationSourceCheckState.takeIf { it.sourceId == selectedTranslationSource.id }
                        TranslationSourceCheckState.Idle -> null
                    }
                    when (activeSourceCheck) {
                        is TranslationSourceCheckState.Checking -> {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp)
                            ) {
                                CircularProgressIndicator(
                                    modifier = Modifier.size(16.dp),
                                    strokeWidth = 2.dp
                                )
                                Text(
                                    text = "正在检查「${selectedTranslationSource.name}」最新版本...",
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    style = MaterialTheme.typography.bodySmall
                                )
                            }
                        }

                        is TranslationSourceCheckState.UpdateAvailable -> {
                            Surface(
                                shape = CutCornerShape(topEnd = 8.dp, bottomStart = 8.dp),
                                color = MaterialTheme.colorScheme.primary.copy(alpha = 0.12f),
                                border = BorderStroke(
                                    1.dp,
                                    MaterialTheme.colorScheme.primary.copy(alpha = 0.45f)
                                ),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text(
                                    text = "发现新版本：${activeSourceCheck.info.displayVersion}（${activeSourceCheck.info.assetName}），点击下方按钮即可更新。",
                                    color = MaterialTheme.colorScheme.primary,
                                    style = MaterialTheme.typography.bodySmall,
                                    fontWeight = FontWeight.SemiBold,
                                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 8.dp)
                                )
                            }
                        }

                        is TranslationSourceCheckState.UpToDate -> {
                            InfoStrip("当前已是最新全量版本（远端 ${activeSourceCheck.info.displayVersion}）")
                        }

                        is TranslationSourceCheckState.Error -> {
                            InfoStrip(activeSourceCheck.message)
                        }

                        else -> Unit
                    }
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        MotionButton(
                            onClick = onPullFromGithubClick,
                            enabled = !busy,
                            shape = ControlShape,
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("在线下载并更新全量汉化")
                        }
                        MotionOutlinedButton(
                            onClick = onCheckTranslationSourceUpdateClick,
                            enabled = !busy && activeSourceCheck !is TranslationSourceCheckState.Checking,
                            shape = ControlShape
                        ) {
                            Text("检查")
                        }
                    }
                }

                val patchBadge = when (incrementalPatchState) {
                    is IncrementalPatchUiState.Checking -> "检查中"
                    is IncrementalPatchUiState.Available -> incrementalPatchState.release.tagName
                    is IncrementalPatchUiState.Error -> incrementalPatchState.lastRelease?.tagName ?: "MEOWPHISTO"
                    is IncrementalPatchUiState.Idle -> "MEOWPHISTO"
                }
                SectionCard(
                    title = "增量汉化更新",
                    badge = patchBadge
                ) {
                    Text(
                        text = "仅覆盖 MEOWPHISTO 最新增量补丁内变动的 JSON 与版本信息，保留原底包其余文件与字体；后续导入任何全量包仍可完整覆盖。",
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        style = MaterialTheme.typography.bodySmall
                    )
                    when (incrementalPatchState) {
                        is IncrementalPatchUiState.Idle -> {
                            Text(
                                text = "尚未拉取最新增量补丁信息，点击下方「刷新检查」查看最新 Release 说明。",
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                style = MaterialTheme.typography.bodySmall
                            )
                        }

                        is IncrementalPatchUiState.Checking -> {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp)
                            ) {
                                CircularProgressIndicator(
                                    modifier = Modifier.size(16.dp),
                                    strokeWidth = 2.dp
                                )
                                Text(
                                    text = "正在检查 MEOWPHISTO 最新增量补丁...",
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    style = MaterialTheme.typography.bodySmall
                                )
                            }
                        }

                        is IncrementalPatchUiState.Available -> {
                            IncrementalReleaseBox(release = incrementalPatchState.release)
                        }

                        is IncrementalPatchUiState.Error -> {
                            if (incrementalPatchState.lastRelease != null) {
                                IncrementalReleaseBox(release = incrementalPatchState.lastRelease)
                            }
                            InfoStrip(incrementalPatchState.message)
                        }
                    }

                    val activeRelease = when (incrementalPatchState) {
                        is IncrementalPatchUiState.Available -> incrementalPatchState.release
                        is IncrementalPatchUiState.Error -> incrementalPatchState.lastRelease
                        else -> null
                    }
                    if (!hasBasePack) {
                        InfoStrip("尚未检测到全量汉化底包，请先通过上方在线源或本地导入全量汉化后再叠加增量补丁。")
                    }
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        MotionButton(
                            onClick = {
                                if (activeRelease != null) {
                                    onApplyIncrementalPatchClick(activeRelease)
                                }
                            },
                            enabled = !busy && hasBasePack && activeRelease != null &&
                                incrementalPatchState !is IncrementalPatchUiState.Checking,
                            shape = ControlShape,
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("下载并叠加增量")
                        }
                        MotionOutlinedButton(
                            onClick = onCheckIncrementalPatchClick,
                            enabled = !busy && incrementalPatchState !is IncrementalPatchUiState.Checking,
                            shape = ControlShape
                        ) {
                            Text("刷新")
                        }
                    }
                }

                SectionCard(
                    title = "汉化包管理与导入",
                    badge = "自由切换"
                ) {
                    MotionButton(
                        onClick = onManagePacksClick,
                        enabled = !busy,
                        shape = ControlShape,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Text("📑 切换 / 管理汉化包")
                    }
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        MotionOutlinedButton(
                            onClick = onImportArchiveClick,
                            enabled = !busy,
                            shape = ControlShape,
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("导入 .zip / .7z")
                        }
                        MotionOutlinedButton(
                            onClick = onImportFolderClick,
                            enabled = !busy,
                            shape = ControlShape,
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("导入文件夹")
                        }
                    }
                    MotionOutlinedButton(
                        onClick = onScanDropInAndRefreshClick,
                        enabled = !busy,
                        shape = ControlShape,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Text("扫描热投递专区并对齐")
                    }
                }
                Spacer(modifier = Modifier.height(4.dp))
            }
        }
    }

    MotionDialog(Unit.takeIf { showSourceDialog }) { _, motion ->
        TranslationSourceManageDialog(
            motion = motion,
            sources = translationSources,
            selectedSource = selectedTranslationSource,
            onDismiss = { showSourceDialog = false },
            onSelect = { id ->
                onSelectTranslationSource(id)
                showSourceDialog = false
            },
            onAdd = onAddTranslationSource,
            onUpdate = onUpdateTranslationSource,
            onDelete = onDeleteTranslationSource
        )
    }
}

@Composable
private fun IncrementalReleaseBox(release: GitHubPackReleaseInfo) {
    Column(
        modifier = Modifier.fillMaxWidth(),
        verticalArrangement = Arrangement.spacedBy(8.dp)
    ) {
        Surface(
            shape = ControlShape,
            color = MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.35f),
            border = BorderStroke(
                1.dp,
                MaterialTheme.colorScheme.outline.copy(alpha = 0.35f)
            ),
            modifier = Modifier.fillMaxWidth()
        ) {
            Column(
                modifier = Modifier.padding(horizontal = 11.dp, vertical = 9.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = release.releaseName,
                        style = MaterialTheme.typography.bodyMedium,
                        fontWeight = FontWeight.Bold,
                        color = MaterialTheme.colorScheme.onSurface,
                        modifier = Modifier.weight(1f)
                    )
                    release.sizeBytes?.let { bytes ->
                        Spacer(modifier = Modifier.width(8.dp))
                        Text(
                            text = formatPatchSize(bytes),
                            style = MaterialTheme.typography.labelSmall,
                            fontFamily = FontFamily.Monospace,
                            color = MaterialTheme.colorScheme.primary
                        )
                    }
                }
                Text(
                    text = "文件：${release.assetName}",
                    style = MaterialTheme.typography.labelSmall,
                    fontFamily = FontFamily.Monospace,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            }
        }
        ReleaseNotesMarkdownBox(markdown = release.releaseNotes)
    }
}

@Composable
private fun TranslationSourceManageDialog(
    motion: Modifier,
    sources: List<TranslationSource>,
    selectedSource: TranslationSource,
    onDismiss: () -> Unit,
    onSelect: (String) -> Unit,
    onAdd: (name: String, url: String) -> String?,
    onUpdate: (id: String, name: String, url: String) -> String?,
    onDelete: (String) -> Unit
) {
    var editingMode by remember { mutableStateOf(false) }
    var editingSourceId by remember { mutableStateOf<String?>(null) }
    var nameInput by remember { mutableStateOf("") }
    var urlInput by remember { mutableStateOf("") }
    var formError by remember { mutableStateOf<String?>(null) }

    AlertDialog(
        modifier = motion,
        onDismissRequest = onDismiss,
        shape = PanelShape,
        title = {
            Text(
                text = when {
                    editingMode && editingSourceId == null -> "添加自定义汉化源"
                    editingMode -> "编辑汉化源"
                    else -> "选择 / 管理在线汉化源"
                },
                fontWeight = FontWeight.Bold
            )
        },
        text = {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                if (editingMode) {
                    Text(
                        text = "请输入便于区分的自定义名称及公开 GitHub 仓库或 Releases 链接。",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant
                    )
                    OutlinedTextField(
                        value = nameInput,
                        onValueChange = {
                            nameInput = it
                            formError = null
                        },
                        label = { Text("汉化源名称") },
                        placeholder = { Text("例如：XX 汉化组") },
                        singleLine = true,
                        shape = ControlShape,
                        modifier = Modifier.fillMaxWidth()
                    )
                    OutlinedTextField(
                        value = urlInput,
                        onValueChange = {
                            urlInput = it
                            formError = null
                        },
                        label = { Text("GitHub 仓库 / Releases 地址") },
                        placeholder = { Text("https://github.com/owner/repo/releases") },
                        singleLine = true,
                        shape = ControlShape,
                        modifier = Modifier.fillMaxWidth()
                    )
                    if (!formError.isNullOrBlank()) {
                        Text(
                            text = formError.orEmpty(),
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.error
                        )
                    }
                } else {
                    sources.forEach { source ->
                        val isSelected = source.id == selectedSource.id
                        Surface(
                            onClick = { onSelect(source.id) },
                            shape = ControlShape,
                            color = if (isSelected) {
                                MaterialTheme.colorScheme.primary.copy(alpha = 0.14f)
                            } else {
                                MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.35f)
                            },
                            border = BorderStroke(
                                width = if (isSelected) 1.5.dp else 1.dp,
                                color = if (isSelected) {
                                    MaterialTheme.colorScheme.primary
                                } else {
                                    MaterialTheme.colorScheme.outline.copy(alpha = 0.35f)
                                }
                            ),
                            modifier = Modifier.fillMaxWidth()
                        ) {
                            Column(
                                modifier = Modifier.padding(12.dp),
                                verticalArrangement = Arrangement.spacedBy(4.dp)
                            ) {
                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Text(
                                        text = source.name,
                                        style = MaterialTheme.typography.bodyMedium,
                                        fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Medium,
                                        color = if (isSelected) {
                                            MaterialTheme.colorScheme.primary
                                        } else {
                                            MaterialTheme.colorScheme.onSurface
                                        },
                                        modifier = Modifier.weight(1f)
                                    )
                                    Text(
                                        text = when {
                                            isSelected -> "● 当前使用"
                                            source.builtIn -> "内置"
                                            else -> "自定义"
                                        },
                                        style = MaterialTheme.typography.labelSmall,
                                        fontWeight = FontWeight.Bold,
                                        color = if (isSelected) {
                                            MaterialTheme.colorScheme.primary
                                        } else {
                                            MaterialTheme.colorScheme.onSurfaceVariant
                                        }
                                    )
                                }
                                Text(
                                    text = summarizeGitHubRepo(source.releaseUrl),
                                    style = MaterialTheme.typography.labelSmall,
                                    fontFamily = FontFamily.Monospace,
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                                if (source.kind == TranslationSourceKind.MEOWPHISTO) {
                                    Text(
                                        text = "区分全量包与增量包（选择此源可下载完整全量包）",
                                        style = MaterialTheme.typography.labelSmall,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant
                                    )
                                }
                                if (!source.builtIn) {
                                    Row(
                                        horizontalArrangement = Arrangement.End,
                                        modifier = Modifier.fillMaxWidth()
                                    ) {
                                        MotionTextButton(
                                            onClick = {
                                                editingSourceId = source.id
                                                nameInput = source.name
                                                urlInput = source.releaseUrl
                                                formError = null
                                                editingMode = true
                                            }
                                        ) {
                                            Text("编辑")
                                        }
                                        MotionTextButton(
                                            onClick = { onDelete(source.id) }
                                        ) {
                                            Text("删除", color = MaterialTheme.colorScheme.error)
                                        }
                                    }
                                }
                            }
                        }
                    }
                    MotionOutlinedButton(
                        onClick = {
                            editingSourceId = null
                            nameInput = ""
                            urlInput = ""
                            formError = null
                            editingMode = true
                        },
                        shape = ControlShape,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Text("+ 添加自定义汉化源")
                    }
                }
            }
        },
        confirmButton = {
            if (editingMode) {
                MotionButton(
                    onClick = {
                        val err = if (editingSourceId == null) {
                            onAdd(nameInput, urlInput)
                        } else {
                            onUpdate(editingSourceId!!, nameInput, urlInput)
                        }
                        if (err != null) {
                            formError = err
                        } else {
                            editingMode = false
                            editingSourceId = null
                            formError = null
                        }
                    },
                    shape = ControlShape
                ) {
                    Text("保存")
                }
            } else {
                MotionTextButton(onClick = onDismiss) {
                    Text("关闭")
                }
            }
        },
        dismissButton = {
            if (editingMode) {
                MotionTextButton(
                    onClick = {
                        editingMode = false
                        editingSourceId = null
                        formError = null
                    }
                ) {
                    Text("返回列表")
                }
            }
        }
    )
}

private fun summarizeGitHubRepo(url: String): String {
    val trimmed = url.trim()
    return trimmed
        .removePrefix("https://")
        .removePrefix("http://")
        .removeSuffix("/releases")
}

private fun formatPatchSize(bytes: Long): String {
    val safe = bytes.coerceAtLeast(0L)
    return if (safe >= 1024L * 1024L) {
        String.format(java.util.Locale.US, "%.2f MB", safe / (1024.0 * 1024.0))
    } else {
        String.format(java.util.Locale.US, "%.1f KB", safe / 1024.0)
    }
}

@Composable
private fun SandboxGoogleAccountsCard(
    available: Boolean,
    refresh: Int,
    busy: Boolean,
    gameRunning: Boolean,
    readAccounts: () -> SandboxAccounts?,
    onRemove: (String, SandboxAccounts) -> Unit
) {
    var accounts by remember(available, refresh, gameRunning) { mutableStateOf<SandboxAccounts?>(null) }
    var loading by remember(available, refresh, gameRunning) { mutableStateOf(available) }
    var reload by remember { mutableStateOf(0) }
    var selected by remember(available, refresh, gameRunning, busy) { mutableStateOf<SandboxAccount?>(null) }
    var confirming by remember(available, refresh, gameRunning, busy) { mutableStateOf<SandboxAccount?>(null) }
    var changed by remember(available, refresh, gameRunning) { mutableStateOf(false) }
    LaunchedEffect(available, refresh, gameRunning, reload) {
        if (available) {
            loading = true
            val before = accounts
            val current = withContext(Dispatchers.IO) { readAccounts() }
            accounts = current
            val candidate = selected
            selected = null
            changed = false
            if (candidate != null && current != null && before != null) {
                if (current.canTarget(candidate.id, before)) confirming = candidate
                else changed = true
            }
            loading = false
        }
    }
    val snapshot = accounts
    val labels = snapshot?.rows
    val idle = !gameRunning && !busy && !loading && snapshot?.guard == AccountGuard.STOPPED
    SectionCard(
        title = "沙盒 Google 账号",
        badge = when {
            loading -> "读取中"
            labels == null -> "暂不可用"
            labels.isEmpty() -> "未添加"
            else -> "已添加 ${labels.size} 个"
        }
    ) {
        labels?.forEachIndexed { index, row ->
            androidx.compose.runtime.key(row.id) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text("账号 ${index + 1}", style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant)
                        Text(row.label, style = MaterialTheme.typography.bodySmall, fontWeight = FontWeight.Medium)
                    }
                    MotionOutlinedButton(
                        enabled = idle && !row.ambiguous,
                        onClick = { selected = row; reload++ },
                        shape = ControlShape
                    ) {
                        Text("移除账号", color = if (idle && !row.ambiguous) MaterialTheme.colorScheme.error
                            else androidx.compose.ui.graphics.Color.Unspecified)
                    }
                }
            }
        }
        Text(
            text = when {
                loading -> "正在读取沙盒账号…"
                labels == null -> "暂时无法读取沙盒账号，请稍后重新进入维护页。"
                labels.isEmpty() -> "沙盒中尚未添加 Google 账号。"
                gameRunning -> "请先完全退出游戏，再管理沙盒账号。"
                snapshot.guard == AccountGuard.BUSY -> "游戏或登录仍在进行，请结束后刷新。"
                snapshot.guard == AccountGuard.UNKNOWN -> "无法确认游戏和登录状态，暂不能移除账号。"
                changed -> "账号列表已变化，请重新核对。"
                labels.any { it.ambiguous } -> "无法通过脱敏信息区分的账号暂不能移除。"
                else -> "仅显示沙盒中已添加的账号，登录状态以游戏内为准。"
            },
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            style = MaterialTheme.typography.bodySmall
        )
        if (!busy && !loading && available && !gameRunning && snapshot?.guard != AccountGuard.STOPPED) {
            MotionTextButton(onClick = { reload++ }) { Text("刷新账号状态") }
        }
    }
    MotionDialog(confirming.takeIf { idle }) { row, motion ->
        AlertDialog(
            modifier = motion,
            shape = PanelShape,
            onDismissRequest = { confirming = null },
            title = { Text("移除沙盒 Google 账号？", fontWeight = FontWeight.Bold) },
            text = {
                Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    Text(row.label, fontWeight = FontWeight.Bold)
                    Text("此操作将清除该账号在沙盒中的本地记录和登录凭据，不会删除手机系统中的 Google 账号、游戏存档或已下载的游戏资源。")
                    Text("移除后，游戏可能仍保留当前登录状态。如需重新登录，请在游戏标题页点击「切换账号」。")
                    Text("请确保你仍能完成该账号的 Google 身份验证。")
                }
            },
            dismissButton = { MotionTextButton(onClick = { confirming = null }) { Text("取消") } },
            confirmButton = {
                MotionTextButton(onClick = {
                    if (idle && confirming?.id == row.id && snapshot != null) {
                        confirming = null
                        onRemove(row.id, snapshot)
                    }
                }) { Text("确认移除", color = MaterialTheme.colorScheme.error) }
            }
        )
    }
}

@Composable
private fun MaintenancePage(
    containerStatus: ContainerStatus,
    accountRefresh: Int,
    readGoogleAccounts: () -> SandboxAccounts?,
    onRemoveGoogleAccount: (String, SandboxAccounts) -> Unit,
    gameRunning: Boolean,
    busy: Boolean,
    message: String,
    onSyncInstalledGame: () -> Unit,
    onExportResources: () -> Unit,
    onImportResources: () -> Unit,
    onExportDebugLogs: () -> Unit
) {
    Column(modifier = Modifier.fillMaxSize()) {
        if (message.isNotBlank()) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp)
                    .padding(top = 12.dp, bottom = 4.dp)
            ) {
                SystemMessage(message)
            }
        }
        Box(modifier = Modifier.weight(1f)) {
            PageColumn {
                PageHeading(
                    index = "03",
                    title = "维护终端",
                    subtitle = "同步游戏、迁移资源并保存诊断现场。"
                )
        SectionCard(
            title = "游戏与容器",
            badge = if (containerStatus.gameImported) "数据已关联" else "等待同步"
        ) {
            Text(
                text = "重新同步只会关联宿主机正版 APK，不会清除容器内的账号、剧情进度或游戏资源。",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall
            )
            MotionOutlinedButton(
                onClick = onSyncInstalledGame,
                enabled = !busy,
                shape = ControlShape,
                modifier = Modifier.fillMaxWidth()
            ) {
                Text("手动重新同步宿主机游戏 APK")
            }
        }
        SandboxGoogleAccountsCard(containerStatus.available, accountRefresh, busy, gameRunning,
            readGoogleAccounts, onRemoveGoogleAccount)
        SectionCard(
            title = "资源迁移",
            badge = "换机备份"
        ) {
            Text(
                text = "迁移容器内热更资源，换机时可免去重新下载十几 GB 数据。",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall
            )
            Row(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                MotionOutlinedButton(
                    onClick = onExportResources,
                    enabled = containerStatus.gameImported && !busy,
                    shape = ControlShape,
                    modifier = Modifier.weight(1f)
                ) {
                    Text("迁出资源 ZIP")
                }
                MotionOutlinedButton(
                    onClick = onImportResources,
                    enabled = !busy,
                    shape = ControlShape,
                    modifier = Modifier.weight(1f)
                ) {
                    Text("迁入资源 ZIP")
                }
            }
        }
        SectionCard(
            title = "诊断与支持",
            badge = "脱敏"
        ) {
            Text(
                text = "遇到闪退或黑屏时，先导出诊断包再排查。包内包含运行日志和脱敏后的崩溃现场。",
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall
            )
            MotionOutlinedButton(
                onClick = onExportDebugLogs,
                enabled = !busy,
                shape = ControlShape,
                modifier = Modifier.fillMaxWidth()
            ) {
                Text("导出运行诊断包（ZIP）")
            }
        }
        Spacer(modifier = Modifier.height(4.dp))
            }
        }
    }
}

@Composable
private fun SettingsPage(
    busy: Boolean,
    gameRunning: Boolean,
    message: String,
    selectedAppIcon: AppIconPreset,
    onSelectAppIcon: (AppIconPreset) -> Unit,
    screenOrientationMode: Int,
    onScreenOrientationModeChange: (Int) -> Unit,
    autoCheckTranslationSourceEnabled: Boolean,
    onToggleAutoCheckTranslationSource: (Boolean) -> Unit,
    forceOpenGlEsEnabled: Boolean,
    onToggleForceOpenGlEs: (Boolean) -> Unit,
    launcherUpdateState: LauncherUpdateState,
    apkProgress: SmoothProgress,
    onCheckLauncherUpdateClick: () -> Unit,
    onDownloadLauncherUpdateClick: (LauncherUpdateRelease) -> Unit,
    onCancelLauncherUpdateDownloadClick: () -> Unit,
    onInstallLauncherUpdateClick: (File) -> Unit,
    onDismissLauncherUpdateClick: (LauncherUpdateRelease) -> Unit
) {
    val updateBadge = when (launcherUpdateState) {
        is LauncherUpdateState.Idle -> "v${BuildConfig.VERSION_NAME}"
        is LauncherUpdateState.Checking -> "检查中"
        is LauncherUpdateState.UpToDate -> "已是最新"
        is LauncherUpdateState.Available -> "有新版本"
        is LauncherUpdateState.Downloading -> "下载中"
        is LauncherUpdateState.ReadyToInstall -> if (apkProgress.finished) "100% · 待安装" else "校验通过"
        is LauncherUpdateState.Error -> "检查异常"
    }

    Column(modifier = Modifier.fillMaxSize()) {
        if (message.isNotBlank()) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp)
                    .padding(top = 12.dp, bottom = 4.dp)
            ) {
                SystemMessage(message)
            }
        }
        Box(modifier = Modifier.weight(1f)) {
            PageColumn {
                PageHeading(
                    index = "SET",
                    title = "终端设置",
                    subtitle = "管理启动器更新、汉化提醒、横屏朝向与应用图标。"
                )

                SectionCard(
                    title = "启动器更新",
                    badge = updateBadge
                ) {
                    Text(
                        text = "当前版本：v${BuildConfig.VERSION_NAME} (build ${BuildConfig.VERSION_CODE})",
                        color = MaterialTheme.colorScheme.onSurface,
                        style = MaterialTheme.typography.bodyMedium,
                        fontWeight = FontWeight.SemiBold
                    )
                    Text(
                        text = "直连 GitHub Releases 检查与下载正式版，支持应用内直接覆盖安装，保留容器内全部游戏数据。",
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        style = MaterialTheme.typography.bodySmall
                    )

                    when (launcherUpdateState) {
                        LauncherUpdateState.Idle -> {
                            MotionOutlinedButton(
                                onClick = onCheckLauncherUpdateClick,
                                enabled = !busy,
                                shape = ControlShape,
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text("检查更新")
                            }
                        }

                        LauncherUpdateState.Checking -> {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(10.dp),
                                modifier = Modifier.padding(vertical = 4.dp)
                            ) {
                                CircularProgressIndicator(
                                    strokeWidth = 2.dp,
                                    modifier = Modifier.size(18.dp)
                                )
                                Text(
                                    text = "正在连接 GitHub 检查正式版本...",
                                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    style = MaterialTheme.typography.bodySmall
                                )
                            }
                        }

                        is LauncherUpdateState.UpToDate -> {
                            InfoStrip(launcherUpdateState.checkedAtSummary)
                            MotionOutlinedButton(
                                onClick = onCheckLauncherUpdateClick,
                                enabled = !busy,
                                shape = ControlShape,
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text("重新检查更新")
                            }
                        }

                        is LauncherUpdateState.Available -> {
                            val release = launcherUpdateState.release
                            Surface(
                                shape = CutCornerShape(topEnd = 8.dp, bottomStart = 8.dp),
                                color = MaterialTheme.colorScheme.primary.copy(alpha = 0.12f),
                                border = BorderStroke(1.dp, MaterialTheme.colorScheme.primary.copy(alpha = 0.45f)),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Column(
                                    verticalArrangement = Arrangement.spacedBy(6.dp),
                                    modifier = Modifier.padding(12.dp)
                                ) {
                                    Text(
                                        text = "发现新版本：${release.displayLabel}",
                                        color = MaterialTheme.colorScheme.primary,
                                        style = MaterialTheme.typography.titleSmall,
                                        fontWeight = FontWeight.Bold
                                    )
                                    Text(
                                        text = release.releaseNotesSummary,
                                        color = MaterialTheme.colorScheme.onSurface,
                                        style = MaterialTheme.typography.bodySmall
                                    )
                                    release.sizeBytes?.let { bytes ->
                                        Text(
                                            text = release.delta?.let {
                                        "增量更新 · ${formatMegabytes(it.size)} · 节省 ${(bytes - it.size) * 100 / bytes}%"
                                    } ?: "完整更新 · ${formatMegabytes(bytes)}",
                                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                                            style = MaterialTheme.typography.labelSmall
                                        )
                                    }
                                }
                            }
                            Row(
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                MotionButton(
                                    onClick = { onDownloadLauncherUpdateClick(release) },
                                    enabled = !busy,
                                    shape = ControlShape,
                                    modifier = Modifier.weight(1.4f)
                                ) {
                                    Text(if (release.delta != null) "下载增量更新" else "应用内下载更新", fontWeight = FontWeight.Bold)
                                }
                                MotionOutlinedButton(
                                    onClick = { onDismissLauncherUpdateClick(release) },
                                    enabled = !busy,
                                    shape = ControlShape,
                                    modifier = Modifier.weight(1f)
                                ) {
                                    Text("暂不更新")
                                }
                            }
                        }

                        is LauncherUpdateState.Downloading -> {
                            val update = launcherUpdateState.progress
                            LauncherProgressBar(update, apkProgress)
                            MotionOutlinedButton(
                                onClick = onCancelLauncherUpdateDownloadClick,
                                shape = ControlShape,
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text("取消更新")
                            }
                        }

                        is LauncherUpdateState.ReadyToInstall -> {
                            if (!apkProgress.finished) {
                                LauncherProgressBar(TaskProgress("校验通过"), apkProgress)
                            } else Surface(
                                shape = CutCornerShape(topEnd = 8.dp, bottomStart = 8.dp),
                                color = LimbusSuccess.copy(alpha = 0.14f),
                                border = BorderStroke(1.dp, LimbusSuccess.copy(alpha = 0.45f)),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text(
                                    text = "${launcherUpdateState.release.displayLabel} 已下载并通过包名、版本与同签名校验，可直接覆盖安装。",
                                    color = MaterialTheme.colorScheme.onSurface,
                                    style = MaterialTheme.typography.bodySmall,
                                    modifier = Modifier.padding(12.dp)
                                )
                            }
                            MotionButton(
                                onClick = { onInstallLauncherUpdateClick(launcherUpdateState.apkFile) },
                                enabled = !busy,
                                shape = ControlShape,
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text("立即覆盖安装", fontWeight = FontWeight.Bold)
                            }
                        }

                        is LauncherUpdateState.Error -> {
                            InfoStrip(launcherUpdateState.message)
                            Row(
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                MotionOutlinedButton(
                                    onClick = onCheckLauncherUpdateClick,
                                    enabled = !busy,
                                    shape = ControlShape,
                                    modifier = Modifier.weight(1f)
                                ) {
                                    Text("重新检查")
                                }
                                launcherUpdateState.release?.let { release ->
                                    MotionButton(
                                        onClick = { onDownloadLauncherUpdateClick(release) },
                                        enabled = !busy,
                                        shape = ControlShape,
                                        modifier = Modifier.weight(1f)
                                    ) {
                                        Text("重新下载")
                                    }
                                }
                            }
                        }
                    }
                }

                SectionCard(
                    title = "汉化源更新提醒",
                    badge = if (autoCheckTranslationSourceEnabled) "已开启" else "已关闭"
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column(
                            modifier = Modifier.weight(1f),
                            verticalArrangement = Arrangement.spacedBy(2.dp)
                        ) {
                            Text(
                                text = "自动检查汉化源更新",
                                style = MaterialTheme.typography.titleMedium,
                                fontWeight = FontWeight.Bold
                            )
                            Text(
                                text = if (autoCheckTranslationSourceEnabled) {
                                    "启动时静默检查当前在线汉化源与增量补丁，有新版本将在「02 汉化」显示红点（进入即消）"
                                } else {
                                    "默认关闭，不产生红点打扰；关闭时仍可在「02 汉化」手动点击检查"
                                },
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                style = MaterialTheme.typography.bodySmall
                            )
                        }
                        Spacer(modifier = Modifier.width(12.dp))
                        Switch(
                            checked = autoCheckTranslationSourceEnabled,
                            onCheckedChange = onToggleAutoCheckTranslationSource,
                            enabled = !busy
                        )
                    }
                }

                SectionCard(
                    title = "图形兼容模式",
                    badge = if (forceOpenGlEsEnabled) "OpenGL ES" else "默认 Vulkan"
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column(
                            modifier = Modifier.weight(1f),
                            verticalArrangement = Arrangement.spacedBy(2.dp)
                        ) {
                            Text(
                                text = "强制使用 OpenGL ES 渲染",
                                style = MaterialTheme.typography.titleMedium,
                                fontWeight = FontWeight.Bold
                            )
                            Text(
                                text = if (forceOpenGlEsEnabled) {
                                    "已启用 OpenGL ES 3 兼容渲染，绕过 Adreno/Vulkan 驱动崩溃；切换后需重启游戏生效"
                                } else {
                                    "默认关闭（使用游戏原生 Vulkan）；仅在战斗或拉技能出现显卡驱动闪退时开启"
                                },
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                style = MaterialTheme.typography.bodySmall
                            )
                        }
                        Spacer(modifier = Modifier.width(12.dp))
                        Switch(
                            checked = forceOpenGlEsEnabled,
                            onCheckedChange = onToggleForceOpenGlEs,
                            enabled = !busy
                        )
                    }
                }

                SectionCard(
                    title = "横屏方向锁定",
                    badge = if (screenOrientationMode == LimbusOrientationManager.MODE_LANDSCAPE) "常规横屏" else "反向横屏"
                ) {
                    Text(
                        text = "针对手机开启竖屏锁定（系统关闭自动旋转）进行专项适配。可自由指定游戏横屏朝向，告别误触音量键与锁屏按键，进入游戏直接锁定。",
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        style = MaterialTheme.typography.bodySmall
                    )
                    Column(
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        val modes = listOf(
                            Triple(
                                LimbusOrientationManager.MODE_REVERSE_LANDSCAPE,
                                "锁定反向横屏 (推荐)",
                                "音量键始终朝上 · 避免双手握持误触按键（惯用推荐）"
                            ),
                            Triple(
                                LimbusOrientationManager.MODE_LANDSCAPE,
                                "锁定常规横屏",
                                "音量键始终朝下 · 传统原生默认方向"
                            )
                        )
                        modes.forEach { (mode, title, desc) ->
                            val selected = screenOrientationMode == mode
                            Surface(
                                onClick = { onScreenOrientationModeChange(mode) },
                                enabled = !busy,
                                shape = CutCornerShape(topEnd = 6.dp, bottomStart = 6.dp),
                                color = if (selected) MaterialTheme.colorScheme.primary.copy(alpha = 0.15f) else MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.35f),
                                border = BorderStroke(
                                    1.dp,
                                    if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outline.copy(alpha = 0.25f)
                                ),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    modifier = Modifier.padding(horizontal = 12.dp, vertical = 10.dp)
                                ) {
                                    Column(modifier = Modifier.weight(1f)) {
                                        Text(
                                            text = title,
                                            fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium,
                                            color = if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
                                            style = MaterialTheme.typography.bodyMedium
                                        )
                                        Text(
                                            text = desc,
                                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                                            style = MaterialTheme.typography.labelSmall
                                        )
                                    }
                                    if (selected) {
                                        Text(
                                            text = "● 已生效",
                                            color = MaterialTheme.colorScheme.primary,
                                            style = MaterialTheme.typography.labelSmall,
                                            fontWeight = FontWeight.Bold
                                        )
                                    }
                                }
                            }
                        }
                    }
                }

                SectionCard(
                    title = "应用图标",
                    badge = selectedAppIcon.displayName
                ) {
                    Text(
                        text = "选择后返回桌面自动生效（桌面应用名称保持不变），部分机型需等待数秒刷新。若开启了「应用抽屉」模式且主屏旧图标未刷新或提示未安装，移除主屏旧图标并从应用抽屉重新拖出即可。",
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        style = MaterialTheme.typography.bodySmall
                    )
                    if (gameRunning) {
                        InfoStrip("游戏正在后台运行中，请先退出游戏后再更换图标，避免系统刷新桌面时结束游戏进程。")
                    }
                    val switchable = !busy && !gameRunning
                    Column(
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        AppIconPreset.entries.chunked(4).forEach { rowPresets ->
                            Row(
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                rowPresets.forEach { preset ->
                                    val selected = preset == selectedAppIcon
                                    Surface(
                                        onClick = { onSelectAppIcon(preset) },
                                        enabled = switchable,
                                        shape = RoundedCornerShape(10.dp),
                                        color = if (selected) {
                                            MaterialTheme.colorScheme.primary.copy(alpha = 0.16f)
                                        } else {
                                            MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.35f)
                                        },
                                        border = BorderStroke(
                                            width = if (selected) 1.5.dp else 1.dp,
                                            color = if (selected) {
                                                MaterialTheme.colorScheme.primary
                                            } else {
                                                MaterialTheme.colorScheme.outline.copy(alpha = 0.25f)
                                            }
                                        ),
                                        modifier = Modifier.weight(1f)
                                    ) {
                                        Column(
                                            horizontalAlignment = Alignment.CenterHorizontally,
                                            verticalArrangement = Arrangement.spacedBy(6.dp),
                                            modifier = Modifier.padding(horizontal = 4.dp, vertical = 8.dp)
                                        ) {
                                            Image(
                                                painter = painterResource(preset.iconRes),
                                                contentDescription = preset.displayName,
                                                contentScale = ContentScale.Crop,
                                                modifier = Modifier
                                                    .size(50.dp)
                                                    .clip(RoundedCornerShape(10.dp))
                                            )
                                            Text(
                                                text = preset.displayName,
                                                color = if (selected) {
                                                    MaterialTheme.colorScheme.primary
                                                } else {
                                                    MaterialTheme.colorScheme.onSurface
                                                },
                                                style = MaterialTheme.typography.labelSmall,
                                                fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium,
                                                maxLines = 1,
                                                overflow = TextOverflow.Ellipsis,
                                                softWrap = false
                                            )
                                        }
                                    }
                                }
                                repeat(4 - rowPresets.size) {
                                    Spacer(modifier = Modifier.weight(1f))
                                }
                            }
                        }
                    }
                }

                Spacer(modifier = Modifier.height(4.dp))
            }
        }
    }
}

private fun formatMegabytes(bytes: Long): String {
    val mb = bytes.coerceAtLeast(0L) / (1024.0 * 1024.0)
    return String.format(java.util.Locale.US, "%.1f MB", mb)
}

@Composable
private fun PageColumn(content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 18.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp),
        content = content
    )
}

@Composable
private fun PageHeading(
    index: String,
    title: String,
    subtitle: String
) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Text(
                text = index,
                color = MaterialTheme.colorScheme.primary,
                style = MaterialTheme.typography.headlineMedium,
                fontFamily = FontFamily.Monospace,
                fontWeight = FontWeight.Black
            )
            Column {
                Text(
                    text = "SECTION $index",
                    color = MaterialTheme.colorScheme.secondary,
                    style = MaterialTheme.typography.labelSmall,
                    fontFamily = FontFamily.Monospace,
                    letterSpacing = 0.8.sp
                )
                Text(
                    text = title,
                    style = MaterialTheme.typography.headlineSmall,
                    fontWeight = FontWeight.Black
                )
            }
        }
        Text(
            text = subtitle,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            style = MaterialTheme.typography.bodyMedium
        )
    }
}

@Composable
private fun SectionCard(
    title: String,
    badge: String,
    content: @Composable ColumnScope.() -> Unit
) {
    Surface(
        shape = PanelShape,
        color = MaterialTheme.colorScheme.surface,
        border = BorderStroke(
            1.dp,
            MaterialTheme.colorScheme.outline.copy(alpha = 0.4f)
        ),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(11.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    modifier = Modifier
                        .width(3.dp)
                        .height(18.dp)
                        .background(MaterialTheme.colorScheme.primary)
                )
                Spacer(modifier = Modifier.width(9.dp))
                Text(
                    text = title,
                    modifier = Modifier.weight(1f),
                    style = MaterialTheme.typography.titleMedium,
                    fontWeight = FontWeight.Bold
                )
                Surface(
                    shape = RoundedCornerShape(4.dp),
                    color = MaterialTheme.colorScheme.secondaryContainer
                ) {
                    Text(
                        text = badge,
                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp),
                        color = MaterialTheme.colorScheme.onSecondaryContainer,
                        style = MaterialTheme.typography.labelSmall,
                        fontWeight = FontWeight.Medium
                    )
                }
            }
            content()
        }
    }
}

@Composable
private fun StatusTile(
    label: String,
    value: String,
    ready: Boolean,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier
            .clip(RoundedCornerShape(8.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.58f))
            .padding(horizontal = 10.dp, vertical = 9.dp),
        verticalArrangement = Arrangement.spacedBy(3.dp)
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            Box(
                modifier = Modifier
                    .size(6.dp)
                    .background(
                        if (ready) LimbusSuccess else MaterialTheme.colorScheme.primary,
                        RoundedCornerShape(50)
                    )
            )
            Text(
                text = label,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.labelSmall,
                fontFamily = FontFamily.Monospace
            )
        }
        Text(
            text = value,
            style = MaterialTheme.typography.bodySmall,
            fontWeight = FontWeight.Bold,
            maxLines = 2
        )
    }
}

@Composable
private fun StatusLine(label: String, value: String) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.Top,
        horizontalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Text(
            text = label,
            modifier = Modifier.weight(0.8f),
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            style = MaterialTheme.typography.bodySmall
        )
        Text(
            text = value,
            modifier = Modifier.weight(1.4f),
            color = MaterialTheme.colorScheme.onSurface,
            style = MaterialTheme.typography.bodySmall,
            fontWeight = FontWeight.Medium,
            textAlign = TextAlign.End
        )
    }
}

@Composable
private fun SystemMessage(message: String) {
    Surface(
        shape = ControlShape,
        color = MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.68f),
        border = BorderStroke(
            1.dp,
            MaterialTheme.colorScheme.outline.copy(alpha = 0.35f)
        ),
        modifier = Modifier.fillMaxWidth()
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 12.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(9.dp)
        ) {
            Text(
                text = ">",
                color = LimbusSuccess,
                style = MaterialTheme.typography.bodyMedium,
                fontFamily = FontFamily.Monospace,
                fontWeight = FontWeight.Black
            )
            Text(
                text = message,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                style = MaterialTheme.typography.bodySmall
            )
        }
    }
}

@Composable
private fun InfoStrip(text: String) {
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(6.dp))
            .background(MaterialTheme.colorScheme.secondaryContainer.copy(alpha = 0.72f))
            .padding(horizontal = 11.dp, vertical = 9.dp)
    ) {
        Text(
            text = text,
            color = MaterialTheme.colorScheme.onSecondaryContainer,
            style = MaterialTheme.typography.bodySmall
        )
    }
}

@Composable
private fun LauncherProgressBar(update: TaskProgress, progress: SmoothProgress) {
    Text(
        text = buildString {
            append("${update.stage} · ${progress.percent}%")
            if (update.total > 0 || update.completed > 0) {
                append(" · ${formatMegabytes(update.completed)}")
            }
            if (update.fraction != null) append(" / ${formatMegabytes(update.total)}")
        },
        color = MaterialTheme.colorScheme.onSurface,
        style = MaterialTheme.typography.bodySmall
    )
    LinearProgressIndicator(
        progress = { progress.value },
        modifier = Modifier.fillMaxWidth().height(6.dp).clip(RoundedCornerShape(3.dp))
    )
}

// First catch up to the start of a new phase, then ease towards its ceiling
// only when no count is available. A new report interrupts from the visible value.
private class SmoothProgress {
    private val plan = ProgressPlan()
    private val animation = Animatable(0f)
    val value get() = animation.value
    val percent by derivedStateOf { (value * 100).toInt().coerceIn(0, 100) }
    val finished by derivedStateOf { value >= 1f }

    suspend fun finish() {
        animation.animateTo(1f, tween(200, easing = LinearOutSlowInEasing))
    }

    suspend fun advance(band: ProgressBand, measured: Float?) {
        val target = plan.target(band, measured, value)
        val next = if (measured == null) band.start / 100f else target
        if (next > value) {
            val duration = maxOf(170, ((next - value) * 600).toInt())
            animation.animateTo(next, tween(duration, easing = LinearEasing))
        }
        if (target > value) {
            animation.animateTo(target, tween(12000, easing = LinearOutSlowInEasing))
        }
    }
}

@Composable
private fun rememberProgress(
    session: Any?, kind: TaskKind, update: TaskProgress?, complete: Boolean = false
): SmoothProgress {
    val progress = remember(session) { SmoothProgress() }
    val band = update?.band(kind)
    val measured = update?.fraction
    LaunchedEffect(progress, band, measured, complete) {
        if (complete) progress.finish()
        else if (band != null) progress.advance(band, measured)
    }
    return progress
}

@Composable
private fun TaskButtonSlot(
    task: ButtonTask?,
    update: TaskProgress,
    overall: SmoothProgress,
    completionMillis: () -> Float,
    onCancel: (() -> Unit)? = null,
    button: @Composable () -> Unit
) {
    // Fade onto the real button so its original border, typography and padding match exactly.
    val restoring = task?.outcome == TaskOutcome.Success
    Box {
        if (task == null || restoring) {
            Box(if (restoring) Modifier.blockInput().clearAndSetSemantics {} else Modifier) {
                button()
            }
        }
        if (task != null) {
            TaskButtonProgress(task, update, overall, completionMillis, onCancel)
        }
    }
}

@Composable
private fun TaskButtonProgress(
    task: ButtonTask,
    update: TaskProgress,
    overall: SmoothProgress,
    completionMillis: () -> Float,
    onCancel: (() -> Unit)?
) {
    val colors = MaterialTheme.colorScheme
    val running = task.outcome == null
    val success = task.outcome == TaskOutcome.Success
    val motion = task.motion
    val visibleFraction = {
        val fill = if (success) motion.fill(completionMillis()) else 0f
        overall.value + (1f - overall.value) * fill
    }
    val track = when (task.outcome) {
        TaskOutcome.Failed -> colors.errorContainer
        TaskOutcome.Cancelled -> colors.surfaceVariant
        else -> if (task.useRestartButton) colors.surface else colors.primaryContainer
    }
    val ink = if (task.outcome == TaskOutcome.Failed) colors.onErrorContainer else colors.onSurface
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .height(if (task.useRestartButton) 44.dp else 54.dp)
            .graphicsLayer { if (success) alpha = 1f - motion.restore(completionMillis()) }
            .clip(ControlShape)
            .background(track)
            .semantics {
                if (running) {
                    progressBarRangeInfo = ProgressBarRangeInfo(overall.value, 0f..1f)
                }
            },
        contentAlignment = Alignment.Center
    ) {
        if (running || success) {
            Canvas(Modifier.matchParentSize()) {
                val width = size.width * visibleFraction()
                drawRect(colors.primary, size = size.copy(width = width))
            }
        }
        val textStyle = if (task.useRestartButton) MaterialTheme.typography.titleSmall
            else MaterialTheme.typography.titleMedium
        Row(
            modifier = Modifier.fillMaxSize()
                .graphicsLayer { if (success) alpha = motion.stageAlpha(completionMillis()) }
                .then(if (success) Modifier.clearAndSetSemantics {} else Modifier),
            verticalAlignment = Alignment.CenterVertically
        ) {
            AnimatedContent(
                targetState = update,
                modifier = Modifier.weight(1f).padding(horizontal = 10.dp),
                contentAlignment = Alignment.Center,
                transitionSpec = { fadeIn(tween(125)) togetherWith fadeOut(tween(95)) },
                contentKey = { it.stage },
                label = "Task stage"
            ) { stage ->
                Text(
                    if (success && motion == CompletionMotion.Full) {
                        task.stageLabel(stage, (visibleFraction() * 100).toInt())
                    } else task.label(stage, overall.percent),
                    style = textStyle, color = ink, fontWeight = FontWeight.Bold,
                    maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center
                )
            }
            if (running && onCancel != null) {
                Box(
                    Modifier.width(68.dp).height(54.dp)
                        .background(colors.background.copy(alpha = .35f))
                        .clickable(onClick = onCancel),
                    contentAlignment = Alignment.Center
                ) {
                    Text("取消", color = colors.onSurface, fontWeight = FontWeight.Bold)
                }
            } else if (success && task.kind == TaskKind.Transfer) {
                Spacer(Modifier.width(68.dp))
            }
        }
        if (success && motion == CompletionMotion.Full) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                Canvas(Modifier.size(20.dp)) {
                    val t = motion.check(completionMillis())
                    val start = Offset(size.width * .1f, size.height * .53f)
                    val joint = Offset(size.width * .37f, size.height * .8f)
                    val end = Offset(size.width * .92f, size.height * .2f)
                    val stroke = 2.4.dp.toPx()
                    if (t > 0f) {
                        val first = (t / .32f).coerceAtMost(1f)
                        drawLine(colors.onPrimary, start, start + (joint - start) * first, stroke, StrokeCap.Round)
                    }
                    if (t > .32f) {
                        val second = (t - .32f) / .68f
                        drawLine(colors.onPrimary, joint, joint + (end - joint) * second, stroke, StrokeCap.Round)
                    }
                }
                Text(
                    task.label(update, 100),
                    modifier = Modifier.graphicsLayer { alpha = motion.check(completionMillis()) },
                    style = textStyle, color = colors.onPrimary, fontWeight = FontWeight.Bold,
                    maxLines = 1, overflow = TextOverflow.Ellipsis
                )
            }
        }
    }
}
