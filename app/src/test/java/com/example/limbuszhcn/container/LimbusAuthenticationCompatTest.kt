package com.example.limbuszhcn.container

import com.lody.virtual.helper.compat.LimbusAuthenticationCompat
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 验证登录辅助进程和 Firebase Auth 浏览器回调只命中已确认的精确兼容边界。
 */
class LimbusAuthenticationCompatTest {
    /** 验证新系统的 Provider 系统边界使用物理身份，旧系统保留虚拟身份。 */
    @Test
    fun usesPhysicalProviderIdentityFromAndroid12() {
        assertFalse(LimbusAuthenticationCompat.shouldUsePhysicalProviderIdentity(30))
        assertTrue(LimbusAuthenticationCompat.shouldUsePhysicalProviderIdentity(31))
        assertTrue(LimbusAuthenticationCompat.shouldUsePhysicalProviderIdentity(33))
        assertTrue(LimbusAuthenticationCompat.shouldUsePhysicalProviderIdentity(36))
    }

    /** 验证 LoginActivity 只有在 GMS 自身同一虚拟进程中启动时，才保留系统父子结果链。 */
    @Test
    fun keepsOnlySameProcessMicrogLoginActivityClientLocal() {
        val gms = "com.google.android.gms"
        val loginActivity = "org.microg.gms.auth.login.LoginActivity"
        assertTrue(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "$gms:ui", gms, loginActivity, "$gms:ui"))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            "com.ProjectMoon.LimbusCompany", "$gms:ui", gms, loginActivity, "$gms:ui"))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "$gms:ui", "example.other", loginActivity, "$gms:ui"))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "$gms:ui", gms, loginActivity, "$gms:other"))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, null, gms, loginActivity, "$gms:ui"))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "", gms, loginActivity, ""))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "$gms:ui", gms, loginActivity, null))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            null, "$gms:ui", gms, loginActivity, "$gms:ui"))
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "$gms:ui", null, loginActivity, "$gms:ui"))
    }

    /** 验证补丁不会按 login 前缀、内部子类或相似类名扩展到其它登录组件。 */
    @Test
    fun rejectsOtherMicrogLoginActivityNames() {
        val gms = "com.google.android.gms"
        for (otherClass in listOf(
            "org.microg.gms.auth.login.LoginActivity.Other",
            "org.microg.gms.auth.login.LoginActivity\$Other",
            "org.microg.gms.auth.login.OtherActivity",
            "org.microg.gms.auth.login.LoginActivity2",
            "org.microg.gms.auth.signin.AuthSignInActivity"
        )) {
            assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
                gms, "$gms:ui", gms, otherClass, "$gms:ui"))
        }
        assertFalse(LimbusAuthenticationCompat.shouldUseClientLocalMicrogLoginActivity(
            gms, "$gms:ui", gms, null, "$gms:ui"))
    }

    /** 验证两层子页面恢复各自的直接父组件，不把 LoginActivity 的调用方误报为 Assisted 页面。 */
    @Test
    fun resolvesExactMicrogSignInParentActivities() {
        val gms = "com.google.android.gms"
        assertEquals("org.microg.gms.auth.signin.AssistedSignInActivity",
            LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
                gms, gms, "org.microg.gms.auth.signin.AuthSignInActivity"))
        assertEquals("org.microg.gms.auth.signin.AuthSignInActivity",
            LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
                gms, gms, "org.microg.gms.auth.login.LoginActivity"))
        assertNull(LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
            "com.ProjectMoon.LimbusCompany", gms, "org.microg.gms.auth.login.LoginActivity"))
        assertNull(LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
            gms, "example.other", "org.microg.gms.auth.login.LoginActivity"))
        assertNull(LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
            gms, gms, "org.microg.gms.auth.signin.AssistedSignInActivity"))
        assertNull(LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
            gms, gms, "org.microg.gms.auth.login.OtherActivity"))
        assertNull(LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
            gms, gms, "org.microg.gms.auth.login.LoginActivity\$Other"))
        assertNull(LimbusAuthenticationCompat.resolveMicrogSignInCallingActivity(
            gms, gms, null))
    }

    /** 验证 Google 登录父子页面与 LoginActivity 均重建目标主题，并保留 Activity 显式主题的优先级。 */
    @Test
    fun resolvesBothMicrogSignInThemesWithApplicationFallback() {
        for (activityClass in listOf(
            "org.microg.gms.auth.signin.AssistedSignInActivity",
            "org.microg.gms.auth.signin.AuthSignInActivity",
            "org.microg.gms.auth.login.LoginActivity",
            "org.microg.gms.auth.consent.ConsentSignInActivity"
        )) {
            assertEquals(100, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
                "com.google.android.gms", "com.google.android.gms", activityClass, 0, 100))
            assertEquals(200, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
                "com.google.android.gms", "com.google.android.gms", activityClass, 200, 100))
            assertEquals(0, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
                "com.google.android.gms", "com.google.android.gms", activityClass, 0, 0))
        }
    }

    /** 验证主题重建不会命中其它进程、目标包、同名前缀页面或无关 microG 页面。 */
    @Test
    fun keepsThemeRepairScopedToExactMicrogSignInActivities() {
        val authActivity = "org.microg.gms.auth.signin.AuthSignInActivity"
        assertEquals(0, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
            "com.ProjectMoon.LimbusCompany", "com.google.android.gms", authActivity, 200, 100))
        assertEquals(0, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
            "com.google.android.gms", "example.other", authActivity, 200, 100))
        assertEquals(0, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
            "com.google.android.gms", "com.google.android.gms", "$authActivity.Unexpected", 200, 100))
        assertEquals(0, LimbusAuthenticationCompat.resolveMicrogSignInTheme(
            "com.google.android.gms", "com.google.android.gms",
            "org.microg.gms.auth.login.OtherActivity", 200, 100))
    }

    /** 验证仅对 microG LoginActivity 启用 Android 15+ 系统栏避让，避免影响其它页面。 */
    @Test
    fun appliesSystemBarInsetsOnlyToMicrogLoginActivity() {
        val gms = "com.google.android.gms"
        val login = "org.microg.gms.auth.login.LoginActivity"
        assertTrue(LimbusAuthenticationCompat.shouldApplyMicrogLoginSystemBarInsets(gms, gms, login))
        assertFalse(LimbusAuthenticationCompat.shouldApplyMicrogLoginSystemBarInsets(
            "com.ProjectMoon.LimbusCompany", gms, login))
        assertFalse(LimbusAuthenticationCompat.shouldApplyMicrogLoginSystemBarInsets(
            gms, gms, "org.microg.gms.auth.signin.AuthSignInActivity"))
        assertFalse(LimbusAuthenticationCompat.shouldApplyMicrogLoginSystemBarInsets(
            gms, "example.other", login))
    }

    /** 验证 ConnectivityManager 身份代理覆盖游戏本体与 microG，不影响未知包。 */
    @Test
    fun proxiesConnectivityServiceForLimbusAndGmsOnly() {
        assertTrue(LimbusAuthenticationCompat.shouldProxyConnectivityService("com.ProjectMoon.LimbusCompany"))
        assertTrue(LimbusAuthenticationCompat.shouldProxyConnectivityService("com.google.android.gms"))
        assertFalse(LimbusAuthenticationCompat.shouldProxyConnectivityService("example.other"))
        assertFalse(LimbusAuthenticationCompat.shouldProxyConnectivityService(null))
    }

    /** 验证 Android 16+ ColorOS 空服务兜底覆盖游戏、跳板页及全部 microG 页面。 */
    @Test
    fun installsOplusFallbackForLimbusBridgeAndAllGmsActivitiesOnApi36Plus() {
        assertFalse(LimbusAuthenticationCompat.shouldInstallOplusActivityManagerFallback(
            35, "com.google.android.gms", "org.microg.gms.auth.login.LoginActivity"))
        assertTrue(LimbusAuthenticationCompat.shouldInstallOplusActivityManagerFallback(
            36, "com.ProjectMoon.LimbusCompany", "com.unity3d.player.UnityPlayerActivity"))
        assertTrue(LimbusAuthenticationCompat.shouldInstallOplusActivityManagerFallback(
            36, null, "com.lody.virtual.client.stub.ShadowPendingActivity"))
        assertTrue(LimbusAuthenticationCompat.shouldInstallOplusActivityManagerFallback(
            36, "com.google.android.gms", "org.microg.gms.auth.AskPermissionActivity"))
        assertFalse(LimbusAuthenticationCompat.shouldInstallOplusActivityManagerFallback(
            36, "example.other", "example.other.MainActivity"))
    }

    /** 验证非主进程分配独立 WebView 数据目录后缀，主进程保持默认目录不变。 */
    @Test
    fun resolvesWebViewDataDirectorySuffixForSecondaryProcessesOnly() {
        assertNull(LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(
            "io.limbuspe.box", "io.limbuspe.box"))
        assertEquals("p0", LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(
            "io.limbuspe.box:p0", "io.limbuspe.box"))
        assertEquals("p2", LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(
            "io.limbuspe.box:p2", "io.limbuspe.box"))
        assertEquals("x", LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(
            "io.limbuspe.box:x", "io.limbuspe.box"))
        assertEquals("ui_1", LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(
            "io.limbuspe.box:ui/1", "io.limbuspe.box"))
        assertNull(LimbusAuthenticationCompat.resolveWebViewDataDirectorySuffix(null, "io.limbuspe.box"))
    }

    /** 验证游戏、microG 与 FakeStore 均不会进入不兼容的旧式 ART VM Hook。 */
    @Test
    fun skipsLegacyVmHookOnlyForConfirmedAuthenticationPackages() {
        assertTrue(LimbusAuthenticationCompat.shouldSkipLegacyVmHook(
            "com.ProjectMoon.LimbusCompany", ""))
        assertTrue(LimbusAuthenticationCompat.shouldSkipLegacyVmHook(
            "com.google.android.gms", ""))
        assertTrue(LimbusAuthenticationCompat.shouldSkipLegacyVmHook(
            "com.android.vending", ""))
        assertTrue(LimbusAuthenticationCompat.shouldSkipLegacyVmHook(
            "example.other", "libhoudini.so"))
        assertFalse(LimbusAuthenticationCompat.shouldSkipLegacyVmHook(
            "example.other", ""))
    }

    /** 验证统计服务策略精确限定调用包、组件包和完整类名，不能影响认证和未知服务。 */
    @Test
    fun skipsOnlyLimbusFirebaseSessionLifecycleService() {
        val game = "com.ProjectMoon.LimbusCompany"
        val sessionService = "com.google.firebase.sessions.SessionLifecycleService"
        assertTrue(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, game, sessionService))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, game, "com.google.firebase.auth.api.fallback.service.FirebaseAuthFallbackService"))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            "com.google.android.gms", game, sessionService))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, "example.other", sessionService))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, game, "$sessionService.Other"))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, game, ".SessionLifecycleService"))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            null, game, sessionService))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, null, sessionService))
        assertFalse(LimbusAuthenticationCompat.shouldSkipNonCriticalFirebaseSessionService(
            game, game, null))
    }

    /** 验证只接受游戏 manifest 声明的两个 Firebase Auth 回调 URI。 */
    @Test
    fun resolvesOnlyExactFirebaseAuthRedirects() {
        assertEquals(
            "com.google.firebase.auth.internal.GenericIdpActivity",
            LimbusAuthenticationCompat.resolveFirebaseAuthRedirectActivity(
                "genericidp", "firebase.auth", "/")
        )
        assertEquals(
            "com.google.firebase.auth.internal.RecaptchaActivity",
            LimbusAuthenticationCompat.resolveFirebaseAuthRedirectActivity(
                "recaptcha", "firebase.auth", "/")
        )
        assertNull(LimbusAuthenticationCompat.resolveFirebaseAuthRedirectActivity(
            "https", "firebase.auth", "/"))
        assertNull(LimbusAuthenticationCompat.resolveFirebaseAuthRedirectActivity(
            "genericidp", "attacker.example", "/"))
        assertNull(LimbusAuthenticationCompat.resolveFirebaseAuthRedirectActivity(
            "genericidp", "firebase.auth", "/unexpected"))
    }

    /** 验证仅对受信任的 Firebase Auth / Apple OAuth HTTPS 链接放行系统浏览器外跳。 */
    @Test
    fun allowsOnlyTrustedFirebaseAuthAndAppleOAuthBrowserUrls() {
        val view = "android.intent.action.VIEW"
        assertTrue(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "limbus-company-33638194.firebaseapp.com", "/__/auth/handler"))
        assertTrue(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "limbus-company-33638194.firebaseapp.com", "/__/auth/handler/"))
        assertTrue(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "limbus-company-33638194.web.app", "/__/auth/action"))
        assertTrue(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "limbus-company-33638194.web.app", "/__/auth/iframe"))
        assertTrue(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "appleid.apple.com", "/auth/authorize"))

        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            "android.intent.action.MAIN", "https", "limbus-company-33638194.firebaseapp.com", "/__/auth/handler"))
        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "http", "limbus-company-33638194.firebaseapp.com", "/__/auth/handler"))
        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "limbus-company-33638194.firebaseapp.com", "/other"))
        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "limbus-company-33638194.firebaseapp.com", "/__/auth/../other"))
        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", ".firebaseapp.com", "/__/auth/handler"))
        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "evil.example.com", "/__/auth/handler"))
        assertFalse(LimbusAuthenticationCompat.isTrustedFirebaseAuthBrowserUrl(
            view, "https", "appleid.apple.com.evil.com", "/auth/authorize"))
    }

    /** 验证浏览器探针放行无 URI 与 http/https 且认证页类名匹配含匿名内部类。 */
    @Test
    fun matchesOnlyFirebaseAuthActivityClassNamesForBrowserProbe() {
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthActivityClassName(
            "com.google.firebase.auth.internal.GenericIdpActivity"))
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthActivityClassName(
            "com.google.firebase.auth.internal.GenericIdpActivity\$1"))
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthActivityClassName(
            "com.google.firebase.auth.internal.RecaptchaActivity"))
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthActivityClassName(
            "com.google.firebase.auth.internal.RecaptchaActivity\$zza"))
        assertFalse(LimbusAuthenticationCompat.isFirebaseAuthActivityClassName(
            "com.unity3d.player.UnityPlayerActivity"))
        assertFalse(LimbusAuthenticationCompat.isFirebaseAuthActivityClassName(null))

        val view = "android.intent.action.VIEW"
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl(view, null))
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl(view, ""))
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl(view, "http"))
        assertTrue(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl(view, "https"))
        assertFalse(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl(view, "file"))
        assertFalse(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl(view, "tel"))
        assertFalse(LimbusAuthenticationCompat.isFirebaseAuthBrowserProbeUrl("android.intent.action.MAIN", "https"))
    }

    /** 验证内置 OAuth 浏览器能精准提取 intent:// 与直连回调并剥离原版包名锁定，同时拒绝非法跳转。 */
    @Test
    fun extractsFirebaseAuthRedirectFromIntentAndDirectUris() {
        val intentUri = "intent://firebase.auth/?link=https%3A%2F%2Flimbus-company-33638194.firebaseapp.com%2F__%2Fauth%2Fcallback%3Fcode%3D123" +
            "#Intent;scheme=genericidp;package=com.ProjectMoon.LimbusCompany;S.browser_fallback_url=https%3A%2F%2Fexample.com;end"
        assertEquals(
            "genericidp://firebase.auth/?link=https%3A%2F%2Flimbus-company-33638194.firebaseapp.com%2F__%2Fauth%2Fcallback%3Fcode%3D123",
            LimbusAuthenticationCompat.extractFirebaseAuthRedirectUrl(intentUri)
        )

        val directRecaptcha = "recaptcha://firebase.auth/?token=abc"
        assertEquals(
            directRecaptcha,
            LimbusAuthenticationCompat.extractFirebaseAuthRedirectUrl(directRecaptcha)
        )

        assertNull(LimbusAuthenticationCompat.extractFirebaseAuthRedirectUrl(
            "intent://evil.example/?x=1#Intent;scheme=genericidp;package=com.ProjectMoon.LimbusCompany;end"))
        assertNull(LimbusAuthenticationCompat.extractFirebaseAuthRedirectUrl(
            "intent://firebase.auth/?x=1#Intent;scheme=https;package=com.ProjectMoon.LimbusCompany;end"))
        assertNull(LimbusAuthenticationCompat.extractFirebaseAuthRedirectUrl(
            "https://appleid.apple.com/auth/authorize"))
    }

    /** 验证内置 OAuth 浏览器仅放行 HTTPS 顶级导航并安全移除 UA 中的 WebView 标记。 */
    @Test
    fun validatesOAuthWebViewNavigationAndCleansUserAgent() {
        assertTrue(LimbusAuthenticationCompat.isAllowedOAuthWebViewNavigationUrl("https://appleid.apple.com/auth/authorize"))
        assertFalse(LimbusAuthenticationCompat.isAllowedOAuthWebViewNavigationUrl("http://appleid.apple.com"))
        assertFalse(LimbusAuthenticationCompat.isAllowedOAuthWebViewNavigationUrl("file:///etc/hosts"))
        assertFalse(LimbusAuthenticationCompat.isAllowedOAuthWebViewNavigationUrl("javascript:alert(1)"))

        assertEquals(
            "Mozilla/5.0 (Linux; Android 16; V2408A) AppleWebKit/537.36 Chrome/131.0.0.0 Mobile Safari/537.36",
            LimbusAuthenticationCompat.stripWebViewMarkerFromUserAgent(
                "Mozilla/5.0 (Linux; Android 16; V2408A; wv) AppleWebKit/537.36 Version/4.0 Chrome/131.0.0.0 Mobile Safari/537.36"
            )
        )

        assertTrue(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey("link"))
        assertTrue(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey("eventId"))
        assertTrue(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey("encryptionEnabled"))
        assertTrue(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey("firebaseError"))
        assertFalse(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey("browser_fallback_url"))
        assertFalse(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey("arbitrary_extra"))
        assertFalse(LimbusAuthenticationCompat.isAllowedFirebaseAuthCallbackExtraKey(null))
    }
}
