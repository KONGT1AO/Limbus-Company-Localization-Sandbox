package com.lody.virtual.client.hook.delegate;

import org.junit.Test;

import static com.lody.virtual.client.hook.delegate.LimbusGuardLifecycle.Event.*;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class LimbusGuardLifecycleTest {
    private static final String GAME = "com.ProjectMoon.LimbusCompany";
    private static final String MAIN = GAME + ".LimbusCompanyActivity";
    private static final String HIDDEN = "androidx.credentials.playservices.HiddenActivity";
    private final LimbusGuardLifecycle<Object> guard = new LimbusGuardLifecycle<>();
    private final Object main = new Object();

    @Test public void explicitGameEntryAndRestore() {
        String updated = GAME + ".NewGame";
        assertTrue(LimbusGuardLifecycle.isEntry(GAME, updated, GAME, updated, true));
        assertTrue(LimbusGuardLifecycle.isEntry(GAME, MAIN, null, null, false));
        assertFalse(LimbusGuardLifecycle.isEntry(GAME, HIDDEN, GAME, HIDDEN, false));
        assertFalse(LimbusGuardLifecycle.isEntry(GAME, HIDDEN, GAME, MAIN, true));
        assertFalse(LimbusGuardLifecycle.isEntry(GAME, updated, "other", updated, true));
        assertFalse(LimbusGuardLifecycle.isEntry("other", MAIN, GAME, MAIN, true));
    }

    @Test public void twoCredentialReturnsDoNotStopMainOrReplaceSession() {
        assertEquals(CREATED, guard.enter(main, true, true));
        assertEquals(RESUMED, guard.enter(main, true, false));
        for (int i = 0; i < 2; i++) {
            Object helper = new Object();
            assertEquals(AUXILIARY, guard.enter(helper, false, true));
            assertEquals(AUXILIARY, guard.enter(helper, false, false));
            assertEquals(RESUMED, guard.enter(main, true, false));
            assertEquals(OLD_INSTANCE, guard.destroy(helper, false));
            assertFalse(guard.canStop());
        }
        assertEquals(EXIT, guard.destroy(main, false));
        assertTrue(guard.canStop());
    }

    @Test public void cancelBeforeMainResumesKeepsOwnerEvenAfterIntentChanges() {
        Object helper = new Object();
        guard.enter(main, true, true);
        assertEquals(AUXILIARY, guard.enter(helper, false, true));
        assertEquals(OLD_INSTANCE, guard.destroy(helper, false));
        assertFalse(guard.canStop());
        assertEquals(RESUMED, guard.enter(main, false, false));
        assertEquals(EXIT, guard.destroy(main, false));
    }

    @Test public void auxiliaryAloneCannotStartOrRequestStop() {
        Object helper = new Object();
        assertEquals(AUXILIARY, guard.enter(helper, false, false));
        assertEquals(OLD_INSTANCE, guard.destroy(helper, false));
        assertTrue(guard.canStop());
    }

    @Test public void olderCallbacksDoNotDisplaceReplacement() {
        Object replacement = new Object();
        guard.enter(main, true, true);
        guard.enter(replacement, true, true);
        assertEquals(OLD_INSTANCE, guard.enter(main, true, false));
        assertEquals(OLD_INSTANCE, guard.destroy(main, false));
        assertFalse(guard.canStop());
        assertEquals(EXIT, guard.destroy(replacement, false));
        assertEquals(OLD_INSTANCE, guard.destroy(replacement, false));
    }

    @Test public void configurationGapRetainsGuardUntilReplacementExits() {
        Object replacement = new Object();
        guard.enter(main, true, true);
        assertEquals(RECREATING, guard.destroy(main, true));
        assertFalse(guard.canStop());
        assertEquals(CREATED, guard.enter(replacement, true, true));
        assertFalse(guard.canStop());
        assertEquals(EXIT, guard.destroy(replacement, false));
        assertTrue(guard.canStop());
    }

    @Test public void delayedStopIsRejectedAsEarlyAsNewCreation() {
        Object next = new Object();
        guard.enter(main, true, true);
        assertEquals(EXIT, guard.destroy(main, false));
        assertTrue(guard.canStop());
        guard.enter(next, true, true);
        assertFalse(guard.canStop());
        assertEquals(RESUMED, guard.enter(next, true, false));
        assertFalse(guard.canStop());
    }

    @Test public void taskRemovalClearsOwnerAndRecreationGap() {
        guard.enter(main, true, true);
        guard.taskRemoved();
        assertTrue(guard.canStop());
        assertEquals(OLD_INSTANCE, guard.destroy(main, false));
        guard.enter(main, true, true);
        guard.destroy(main, true);
        guard.taskRemoved();
        assertTrue(guard.canStop());
    }

    @Test public void rateLimitIsIndependentPerEvent() {
        assertTrue(guard.shouldLog(RESUMED, 0));
        assertFalse(guard.shouldLog(RESUMED, 4999));
        assertTrue(guard.shouldLog(AUXILIARY, 4999));
        assertTrue(guard.shouldLog(RESUMED, 5000));
        assertTrue(guard.shouldLog(STALE_STOP, 5000));
        assertFalse(guard.shouldLog(STALE_STOP, 5001));
    }
}
