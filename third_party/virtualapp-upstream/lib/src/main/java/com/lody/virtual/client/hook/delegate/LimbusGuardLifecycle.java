package com.lody.virtual.client.hook.delegate;

import java.lang.ref.WeakReference;

/** Process-local state, used only by Activity and Service callbacks on the main thread. */
final class LimbusGuardLifecycle<T> {
    private static final String GAME = "com.ProjectMoon.LimbusCompany";
    private static final long LOG_INTERVAL_MS = 5000;

    enum Event { CREATED, RESUMED, AUXILIARY, OLD_INSTANCE, RECREATING, EXIT, STALE_STOP }

    private final long[] nextLog = new long[Event.values().length];
    private WeakReference<T> owner = new WeakReference<>(null);
    private boolean recreating;

    // VirtualCore launches an explicit MAIN + INFO/LAUNCHER intent. Do not resolve it
    // again over Binder on resume. Keep the verified game class for non-launcher restores.
    static boolean isEntry(String pkg, String activityClass, String componentPkg,
                           String componentClass, boolean mainLaunch) {
        return GAME.equals(pkg) && ((mainLaunch && GAME.equals(componentPkg)
                && activityClass.equals(componentClass))
                || (GAME + ".LimbusCompanyActivity").equals(activityClass));
    }

    Event enter(T activity, boolean entry, boolean created) {
        T current = owner.get();
        if (current != activity) {
            if (!entry) return Event.AUXILIARY;
            if (!created && current != null) return Event.OLD_INSTANCE;
            owner = new WeakReference<>(activity);
        }
        recreating = false;
        return created ? Event.CREATED : Event.RESUMED;
    }

    Event destroy(T activity, boolean changingConfigurations) {
        if (owner.get() != activity) return Event.OLD_INSTANCE;
        owner.clear();
        recreating = changingConfigurations;
        return recreating ? Event.RECREATING : Event.EXIT;
    }

    boolean canStop() {
        return !recreating && owner.get() == null;
    }

    void taskRemoved() {
        owner.clear();
        recreating = false;
    }

    boolean shouldLog(Event event, long now) {
        if (now < nextLog[event.ordinal()]) return false;
        nextLog[event.ordinal()] = now + LOG_INTERVAL_MS;
        return true;
    }
}
