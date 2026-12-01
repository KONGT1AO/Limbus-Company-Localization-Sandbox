package com.lody.virtual.helper.compat;

import java.util.Locale;

/**
 * 为 Limbus 登录流程提供不依赖 Android 组件实例的精确兼容策略。
 *
 * <p>该类型只判断已确认的游戏、microG 包与 Firebase Auth 回调地址，便于 Java 层、
 * Activity 跳板和本地单元测试共享同一套边界，避免把登录特例扩展到未知应用或 URI。</p>
 */
public final class LimbusAuthenticationCompat {
    private static final String LIMBUS_PACKAGE = "com.ProjectMoon.LimbusCompany";
    private static final String GMS_PACKAGE = "com.google.android.gms";
    private static final String VENDING_PACKAGE = "com.android.vending";
    private static final String FIREBASE_AUTH_HOST = "firebase.auth";
    private static final String FIREBASE_AUTH_PATH = "/";
    private static final String GENERIC_IDP_SCHEME = "genericidp";
    private static final String RECAPTCHA_SCHEME = "recaptcha";
    private static final String GENERIC_IDP_ACTIVITY =
            "com.google.firebase.auth.internal.GenericIdpActivity";
    private static final String RECAPTCHA_ACTIVITY =
            "com.google.firebase.auth.internal.RecaptchaActivity";
    private static final String FIREBASE_SESSION_LIFECYCLE_SERVICE =
            "com.google.firebase.sessions.SessionLifecycleService";
    private static final String MICROG_ASSISTED_SIGN_IN_ACTIVITY =
            "org.microg.gms.auth.signin.AssistedSignInActivity";
    private static final String MICROG_AUTH_SIGN_IN_ACTIVITY =
            "org.microg.gms.auth.signin.AuthSignInActivity";
    private static final String MICROG_LOGIN_ACTIVITY =
            "org.microg.gms.auth.login.LoginActivity";
    private static final String MICROG_CONSENT_SIGN_IN_ACTIVITY =
            "org.microg.gms.auth.consent.ConsentSignInActivity";

    private LimbusAuthenticationCompat() {
    }

    /**
     * 判断 Provider 的系统边界是否必须采用 Binder 可验证的宿主物理身份。
     *
     * @param apiLevel 当前 Android API 级别
     * @return Android 12（API 31）及以上返回 {@code true}，旧系统保留虚拟身份
     */
    public static boolean shouldUsePhysicalProviderIdentity(int apiLevel) {
        return apiLevel >= 31;
    }

    /**
     * 判断是否应让精确的 microG 登录页在当前进程内沿用系统 Activity 结果链。
     *
     * <p>AuthSignInActivity 没有 VAMS ActivityRecord，其子登录页若经过 VAMS 会丢失父
     * token 和请求码。这里只放行同 GMS 包、同虚拟进程的 LoginActivity；其它登录页
     * 或跨进程组件仍由既有路径处理，不泛化匹配 login 命名空间。</p>
     *
     * @param currentPackage 当前虚拟客户端包名
     * @param currentProcess 当前虚拟客户端的完整进程名
     * @param activityPackage 目标 Activity 所属包名
     * @param activityClass 目标 Activity 完整类名
     * @param activityProcess 已解析的目标 Activity 完整进程名
     * @return 精确命中同包同进程 LoginActivity 时返回 {@code true}
     */
    public static boolean shouldUseClientLocalMicrogLoginActivity(
            String currentPackage,
            String currentProcess,
            String activityPackage,
            String activityClass,
            String activityProcess) {
        return GMS_PACKAGE.equals(currentPackage)
                && GMS_PACKAGE.equals(activityPackage)
                && MICROG_LOGIN_ACTIVITY.equals(activityClass)
                && currentProcess != null
                && !currentProcess.isEmpty()
                && currentProcess.equals(activityProcess);
    }

    /**
     * 恢复已确认的 microG 登录父子组件身份，避免新增登录页继承错误的调用方伪装。
     *
     * @param currentPackage 当前虚拟客户端包名
     * @param activityPackage 目标 Activity 所属包名
     * @param activityClass 目标 Activity 完整类名
     * @return 已确认的直接父 Activity 类名；其它组件返回 {@code null}，保留系统调用身份
     */
    public static String resolveMicrogSignInCallingActivity(
            String currentPackage,
            String activityPackage,
            String activityClass) {
        if (!GMS_PACKAGE.equals(currentPackage) || !GMS_PACKAGE.equals(activityPackage)) {
            return null;
        }
        if (MICROG_AUTH_SIGN_IN_ACTIVITY.equals(activityClass)) {
            return MICROG_ASSISTED_SIGN_IN_ACTIVITY;
        }
        if (MICROG_LOGIN_ACTIVITY.equals(activityClass)
                || MICROG_CONSENT_SIGN_IN_ACTIVITY.equals(activityClass)
                || (activityClass != null && activityClass.startsWith("org.microg.gms.auth.consent."))) {
            return MICROG_AUTH_SIGN_IN_ACTIVITY;
        }
        return null;
    }

    /**
     * 为已确认的 microG 登录与授权页面选择目标主题，避免继承宿主 Stub 的透明主题缓存。
     *
     * <p>Activity 没有单独声明主题时应继承应用主题。包含 {@code LoginActivity} 在内的登录链路均基于
     * AppCompat，若先被宿主 {@code VATheme}（透明背景）缓存主题，容易在深色模式或渲染异常时显黑。
     * 其它包或无关页面返回零，由原有 Activity 处理路径负责。</p>
     *
     * @param currentPackage 当前虚拟进程绑定的包名
     * @param activityPackage 目标 Activity 所属包名
     * @param activityClass 目标 Activity 完整类名
     * @param activityTheme Activity 自身声明的主题资源 ID，零表示未声明
     * @param applicationTheme 目标应用声明的主题资源 ID，零表示未声明
     * @return 应重建的目标主题 ID；不属于精确登录页面或无可用主题时返回零
     */
    public static int resolveMicrogSignInTheme(
            String currentPackage,
            String activityPackage,
            String activityClass,
            int activityTheme,
            int applicationTheme) {
        if (!GMS_PACKAGE.equals(currentPackage)
                || !GMS_PACKAGE.equals(activityPackage)
                || !(MICROG_ASSISTED_SIGN_IN_ACTIVITY.equals(activityClass)
                || MICROG_AUTH_SIGN_IN_ACTIVITY.equals(activityClass)
                || MICROG_LOGIN_ACTIVITY.equals(activityClass)
                || MICROG_CONSENT_SIGN_IN_ACTIVITY.equals(activityClass)
                || (activityClass != null && activityClass.startsWith("org.microg.gms.auth.consent.")))) {
            return 0;
        }
        return activityTheme != 0 ? activityTheme : applicationTheme;
    }

    /**
     * 判断是否需要为 microG 登录页补齐 Android 15+ 强制 Edge-to-Edge 下的系统栏避让。
     *
     * <p>microG 的 {@code login_assistant} 布局没有声明 {@code fitsSystemWindows}，底部“登录”按钮紧贴
     * 屏幕底边。宿主以 {@code targetSdk = 35} 运行时，Android 15+ 会将其延伸到导航栏背后导致无法点击。</p>
     */
    public static boolean shouldApplyMicrogLoginSystemBarInsets(
            String currentPackage,
            String activityPackage,
            String activityClass) {
        return GMS_PACKAGE.equals(currentPackage)
                && GMS_PACKAGE.equals(activityPackage)
                && MICROG_LOGIN_ACTIVITY.equals(activityClass);
    }

    /**
     * 判断当前虚拟进程是否需要对 {@code ConnectivityManager} 代理调用方包名与 UID。
     *
     * <p>游戏本体与容器内 microG 均会在联网判定和 Google Checkin 前查询系统网络状态，
     * 统一替换为宿主物理身份可避免 Android 13+ 厂商系统校验包名/UID 不匹配。</p>
     */
    public static boolean shouldProxyConnectivityService(String packageName) {
        return LIMBUS_PACKAGE.equals(packageName) || GMS_PACKAGE.equals(packageName);
    }

    /**
     * 判断是否应安装 Android 16+ ColorOS 的 {@code OplusActivityManager} 空服务兜底。
     *
     * <p>放行游戏本体、PendingIntent 跳板以及全部虚拟 GMS 页面，避免 microG 打开权限确认或其它
     * 辅助页时在 {@code PhoneWindow.installDecor()} 触发厂商空指针崩溃。</p>
     */
    public static boolean shouldInstallOplusActivityManagerFallback(
            int sdkInt,
            String currentPackage,
            String activityClassName) {
        if (sdkInt < 36) {
            return false;
        }
        boolean isLimbusProcess = LIMBUS_PACKAGE.equals(currentPackage);
        boolean isPendingIntentBridge = "com.lody.virtual.client.stub.ShadowPendingActivity"
                .equals(activityClassName);
        boolean isGmsProcess = GMS_PACKAGE.equals(currentPackage);
        return isLimbusProcess || isPendingIntentBridge || isGmsProcess;
    }

    /**
     * 为非主进程解析独立的 WebView 数据目录后缀，防止 Android 9+ 多进程争抢同一数据目录锁。
     *
     * @param processName 当前进程名（如 {@code io.limbuspe.box:p2}）
     * @param hostPackageName 宿主主进程包名（如 {@code io.limbuspe.box}）
     * @return 非主进程返回清洗后的安全后缀；主进程或无效输入返回 {@code null}
     */
    public static String resolveWebViewDataDirectorySuffix(
            String processName,
            String hostPackageName) {
        if (processName == null || processName.isEmpty()
                || hostPackageName == null || hostPackageName.isEmpty()) {
            return null;
        }
        if (hostPackageName.equals(processName)) {
            return null;
        }
        String rawSuffix;
        int colonIndex = processName.indexOf(':');
        if (colonIndex >= 0 && colonIndex + 1 < processName.length()) {
            rawSuffix = processName.substring(colonIndex + 1);
        } else {
            rawSuffix = processName;
        }
        StringBuilder sanitized = new StringBuilder(rawSuffix.length());
        for (int i = 0; i < rawSuffix.length(); i++) {
            char ch = rawSuffix.charAt(i);
            if ((ch >= 'a' && ch <= 'z')
                    || (ch >= 'A' && ch <= 'Z')
                    || (ch >= '0' && ch <= '9')
                    || ch == '_' || ch == '-' || ch == '.') {
                sanitized.append(ch);
            } else {
                sanitized.append('_');
            }
        }
        String result = sanitized.toString();
        return result.isEmpty() ? null : result;
    }

    /**
     * 判断当前虚拟应用是否必须跳过旧式 ART 方法内存 Hook。
     *
     * <p>Limbus 与内置 microG/FakeStore 的 IO 重定向和 Binder 身份兼容均在独立层完成。
     * 继续扫描并改写现代 ART 的 {@code jmethodID} 会在 Android 13 的辅助进程中崩溃，
     * 因此只对这三个已确认包以及本来就不支持该 Hook 的 native bridge 运行时跳过。</p>
     *
     * @param packageName 当前绑定的虚拟应用包名，可为空
     * @param nativeBridge 系统声明的 native bridge 名称，可为空
     * @return 需要跳过旧式 VM Hook 时返回 {@code true}
     */
    public static boolean shouldSkipLegacyVmHook(String packageName, String nativeBridge) {
        if (LIMBUS_PACKAGE.equals(packageName)
                || GMS_PACKAGE.equals(packageName)
                || VENDING_PACKAGE.equals(packageName)) {
            return true;
        }
        String normalizedBridge = nativeBridge == null
                ? ""
                : nativeBridge.toLowerCase(Locale.ENGLISH);
        return normalizedBridge.contains("houdini") || normalizedBridge.contains("nb");
    }

    /**
     * 判断是否应拒绝 Limbus 自身非关键的 Firebase 会话统计服务绑定。
     *
     * <p>该统计服务经容器启动宿主 ShadowService，会增加 Unity 原生库同步装载期间的
     * 主线程服务执行消息。本策略沿用 Issue #2 的定向测试方案，只拒绝这一项统计组件，
     * 避免把其服务超时风险带入游戏启动；Issue #2 的最终根因仍需原设备回归确认。
     * Firebase Auth 和其他业务服务不会命中此条件。</p>
     *
     * @param currentPackage 当前虚拟客户端绑定的包名，可为空
     * @param componentPackage 显式 Service 组件所属包名，可为空
     * @param className 显式 Service 组件的完整类名，可为空
     * @return 三项均精确匹配 Limbus 自身会话统计组件时返回 {@code true}
     */
    public static boolean shouldSkipNonCriticalFirebaseSessionService(
            String currentPackage,
            String componentPackage,
            String className) {
        return LIMBUS_PACKAGE.equals(currentPackage)
                && LIMBUS_PACKAGE.equals(componentPackage)
                && FIREBASE_SESSION_LIFECYCLE_SERVICE.equals(className);
    }

    /**
     * 把受信任的 Firebase Auth 浏览器回调映射到游戏内目标 Activity。
     *
     * @param scheme 回调 URI 的 scheme
     * @param host 回调 URI 的 host
     * @param path 回调 URI 的 path
     * @return 精确匹配时返回目标 Activity 类名，否则返回 {@code null}
     */
    public static String resolveFirebaseAuthRedirectActivity(
            String scheme,
            String host,
            String path) {
        if (!FIREBASE_AUTH_HOST.equals(host) || !FIREBASE_AUTH_PATH.equals(path)) {
            return null;
        }
        if (GENERIC_IDP_SCHEME.equals(scheme)) {
            return GENERIC_IDP_ACTIVITY;
        }
        if (RECAPTCHA_SCHEME.equals(scheme)) {
            return RECAPTCHA_ACTIVITY;
        }
        return null;
    }

    /**
     * 判断游戏发起的浏览器 Intent 是否属于受信任的 Firebase Auth / Apple OAuth 网页授权链接。
     *
     * <p>为了维持 AppSealing 宿主隔离，仅精确放行隐式 {@code ACTION_VIEW} 的 HTTPS Firebase Auth
     * 授权入口（{@code /__/auth/handler}、{@code /__/auth/action}）与 {@code appleid.apple.com}，
     * 避免向游戏暴露其它宿主应用或任意外部跳转。</p>
     */
    public static boolean isTrustedFirebaseAuthBrowserUrl(
            String action,
            String scheme,
            String host,
            String path) {
        if (!"android.intent.action.VIEW".equals(action)
                || scheme == null || !"https".equalsIgnoreCase(scheme)
                || host == null || host.isEmpty()) {
            return false;
        }
        String normalizedHost = host.toLowerCase(Locale.ENGLISH);
        if ("appleid.apple.com".equals(normalizedHost)) {
            return path == null || path.isEmpty() || path.startsWith("/");
        }
        boolean isFirebaseAuthHost = (normalizedHost.endsWith(".firebaseapp.com")
                && normalizedHost.length() > ".firebaseapp.com".length())
                || (normalizedHost.endsWith(".web.app")
                && normalizedHost.length() > ".web.app".length());
        if (!isFirebaseAuthHost) {
            return false;
        }
        if (path == null || path.contains("..")) {
            return false;
        }
        return "/__/auth/handler".equals(path)
                || "/__/auth/handler/".equals(path)
                || "/__/auth/action".equals(path)
                || "/__/auth/action/".equals(path)
                || path.startsWith("/__/auth/");
    }

    /**
     * 判断 Intent 是否属于 Firebase Auth 认证页发起的浏览器存在性探测。
     *
     * <p>覆盖无 URI 的 {@code new Intent(ACTION_VIEW)} 以及携带 {@code http}/{@code https}
     * scheme 的通用浏览器探针，调用侧需同时确认调用栈位于 Firebase Auth 认证页内。</p>
     */
    public static boolean isFirebaseAuthBrowserProbeUrl(String action, String scheme) {
        if (!"android.intent.action.VIEW".equals(action)) {
            return false;
        }
        if (scheme == null || scheme.isEmpty()) {
            return true;
        }
        return "https".equalsIgnoreCase(scheme) || "http".equalsIgnoreCase(scheme);
    }

    /**
     * 判断调用栈类名是否属于 Firebase Auth 内置网页授权入口页面（含其匿名内部类）。
     *
     * <p>Firebase Auth SDK 的 {@code GenericIdpActivity} 会先用 {@code ACTION_VIEW}
     * 探测设备是否存在浏览器；仅在调用栈确认为这两个认证页面时放行该探针，不向 AppSealing 暴露宿主包。</p>
     */
    public static boolean isFirebaseAuthActivityClassName(String className) {
        if (className == null || className.isEmpty()) {
            return false;
        }
        return GENERIC_IDP_ACTIVITY.equals(className)
                || className.startsWith(GENERIC_IDP_ACTIVITY + "$")
                || RECAPTCHA_ACTIVITY.equals(className)
                || className.startsWith(RECAPTCHA_ACTIVITY + "$");
    }

    /**
     * 从内置 OAuth WebView 拦截到的跳转地址中提取受信任的 Firebase Auth 回调 URL。
     *
     * <p>支持两种形态：直接回调（{@code genericidp://firebase.auth/?...} / {@code recaptcha://firebase.auth/?...}）
     * 以及 Firebase 网页常用的 Android {@code intent://firebase.auth/?...#Intent;scheme=genericidp;package=...;end}。
     * 提取时会剥离显式 {@code package=} 绑定，仅保留标准回调 URI，确保回传到容器内游戏而非宿主机原版。</p>
     *
     * @param rawUrl WebView 拦截到的原始跳转字符串
     * @return 验证通过的 {@code genericidp://} 或 {@code recaptcha://} 回调 URL；不匹配时返回 {@code null}
     */
    public static String extractFirebaseAuthRedirectUrl(String rawUrl) {
        if (rawUrl == null || rawUrl.isEmpty()) {
            return null;
        }
        String candidate = rawUrl.trim();
        if (candidate.regionMatches(true, 0, "intent://", 0, "intent://".length())) {
            int marker = candidate.indexOf("#Intent;");
            if (marker <= "intent://".length()) {
                return null;
            }
            String body = candidate.substring("intent://".length(), marker);
            String fragment = candidate.substring(marker + "#Intent;".length());
            String scheme = null;
            for (String token : fragment.split(";")) {
                if (token.startsWith("scheme=")) {
                    scheme = token.substring("scheme=".length()).trim();
                    break;
                }
            }
            if (scheme == null || scheme.isEmpty()) {
                return null;
            }
            candidate = scheme + "://" + body;
        }
        int schemeEnd = candidate.indexOf("://");
        if (schemeEnd <= 0) {
            return null;
        }
        String scheme = candidate.substring(0, schemeEnd).toLowerCase(Locale.ENGLISH);
        String rest = candidate.substring(schemeEnd + 3);
        int queryOrFrag = rest.length();
        int qIdx = rest.indexOf('?');
        if (qIdx >= 0 && qIdx < queryOrFrag) {
            queryOrFrag = qIdx;
        }
        int fIdx = rest.indexOf('#');
        if (fIdx >= 0 && fIdx < queryOrFrag) {
            queryOrFrag = fIdx;
        }
        String authorityAndPath = rest.substring(0, queryOrFrag);
        int slashIdx = authorityAndPath.indexOf('/');
        String host = slashIdx >= 0 ? authorityAndPath.substring(0, slashIdx) : authorityAndPath;
        String path = slashIdx >= 0 ? authorityAndPath.substring(slashIdx) : "";
        if (resolveFirebaseAuthRedirectActivity(scheme, host, path) == null) {
            return null;
        }
        return scheme + "://" + rest;
    }

    /**
     * 判断内置 OAuth WebView 是否允许顶级导航到指定 URL（仅放行 HTTPS 网页）。
     */
    public static boolean isAllowedOAuthWebViewNavigationUrl(String url) {
        if (url == null || url.isEmpty()) {
            return false;
        }
        String trimmed = url.trim();
        return trimmed.regionMatches(true, 0, "https://", 0, "https://".length());
    }

    /**
     * 判断从 Firebase Auth {@code intent://} 回调解析出的 Extra 键是否允许安全转发到容器内游戏。
     *
     * <p>{@code GenericIdpActivity} 与 {@code RecaptchaActivity} 通过 {@code link}、{@code eventId}、
     * {@code encryptionEnabled}、{@code firebaseError} 等基本类型 Extra 接收授权结果；此处显式屏蔽
     * {@code browser_fallback_url} 等浏览器元数据，避免无关参数进入容器。</p>
     */
    public static boolean isAllowedFirebaseAuthCallbackExtraKey(String key) {
        if (key == null || key.isEmpty()) {
            return false;
        }
        return "link".equals(key)
                || "eventId".equals(key)
                || "encryptionEnabled".equals(key)
                || "firebaseError".equals(key)
                || "recaptchaToken".equals(key)
                || key.startsWith("com.google.firebase.auth.");
    }

    /**
     * 移除 Chromium WebView User-Agent 中的 {@code ; wv} 与 {@code Version/4.0 } 标记，
     * 保留真实设备型号与 Chromium 版本号，避免第三方 OAuth 页面误判拒绝内置 WebView。
     */
    public static String stripWebViewMarkerFromUserAgent(String userAgent) {
        if (userAgent == null || userAgent.isEmpty()) {
            return "";
        }
        return userAgent
                .replace("; wv)", ")")
                .replace("; wv;", ";")
                .replace("Version/4.0 ", "");
    }
}
