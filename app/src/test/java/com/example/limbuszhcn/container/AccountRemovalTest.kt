package com.example.limbuszhcn.container

import org.junit.Assert.assertEquals
import org.junit.Test

class AccountRemovalTest {
    private fun list(vararg ids: String, state: AccountGuard = AccountGuard.STOPPED) =
        maskedSnapshot(ids.toList(), ids.map { "testaccount$it@gmail.com" }, state)

    private val confirmed = list("1", "2")

    @Test fun reorderedListRemovesOnlyConfirmedInstance() {
        val reads = listOf(list("2", "1"), list("2")).iterator()
        var requests = 0
        val result = removeConfirmedAccount("1", confirmed, reads::next) { id, ids ->
            requests++
            assertEquals("1", id)
            assertEquals(setOf("1", "2"), ids.toSet())
            "REMOVED"
        }
        assertEquals(AccountRemovalResult.REMOVED, result)
        assertEquals(1, requests)
    }

    @Test fun changesAndAmbiguousMasksNeverReachService() {
        val ambiguous = maskedSnapshot(listOf("1", "2"),
            listOf("ab11111f@gmail.com", "ab11112f@gmail.com"), AccountGuard.STOPPED)
        for (invalid in listOf(list("1"), list("1", "3"), list("1", "2", "3"), ambiguous,
            maskedSnapshot(listOf("1", "2"), listOf("changed@gmail.com", "testaccount2@gmail.com"), AccountGuard.STOPPED))) {
            assertEquals(AccountRemovalResult.CHANGED, removeConfirmedAccount("1", confirmed, { invalid }) { _, _ ->
                error("Unexpected removal")
            })
        }
    }

    @Test fun busyUnknownAndFailedReadDoNotDispatch() {
        for (guard in listOf(AccountGuard.BUSY, AccountGuard.UNKNOWN)) {
            assertEquals(AccountRemovalResult.BUSY, removeConfirmedAccount("1", confirmed,
                { list("1", "2", state = guard) }) { _, _ -> error("Unexpected removal") })
        }
        assertEquals(AccountRemovalResult.UNAVAILABLE, removeConfirmedAccount("1", confirmed,
            { null }) { _, _ -> error("Unexpected removal") })
    }

    @Test fun failuresNeverRetryOrReportSuccess() {
        for (reply in listOf("UNAVAILABLE", "SAVE_FAILED", "CHANGED", "BUSY", null, "UNKNOWN")) {
            var requests = 0
            val result = removeConfirmedAccount("1", confirmed, { confirmed }) { _, _ -> requests++; reply }
            assertEquals(1, requests)
            val expected = AccountRemovalResult.values().firstOrNull { it.name == reply } ?: AccountRemovalResult.UNCERTAIN
            assertEquals(expected, result)
        }
    }

    @Test fun sameAddressAddedAgainCannotBeRemovedWithStaleConfirmation() {
        val replacement = maskedSnapshot(listOf("3", "2"),
            listOf("testaccount1@gmail.com", "testaccount2@gmail.com"), AccountGuard.STOPPED)
        assertEquals(confirmed.rows.first().label, replacement.rows.first().label)
        assertEquals(AccountRemovalResult.CHANGED,
            removeConfirmedAccount("1", confirmed, { replacement }) { _, _ -> error("Stale confirmation") })
    }

    @Test fun cannotRemoveUsingRowNumberOrMaskedAddress() {
        val snapshot = maskedSnapshot(listOf("record-a"), listOf("testaccount1@gmail.com"), AccountGuard.STOPPED)
        for (wrongId in listOf("1", snapshot.rows.first().label, "")) {
            assertEquals(AccountRemovalResult.CHANGED,
                removeConfirmedAccount(wrongId, snapshot, { snapshot }) { _, _ -> error("Invalid identity") })
        }
    }

    @Test fun savedRemovalIsNotConfirmedWhenAnotherAccountIsReplaced() {
        val replaced = maskedSnapshot(listOf("3"), listOf("testaccount2@gmail.com"), AccountGuard.STOPPED)
        val reads = listOf(confirmed, replaced).iterator()
        assertEquals(AccountRemovalResult.UNCERTAIN,
            removeConfirmedAccount("1", confirmed, reads::next) { _, _ -> "REMOVED" })
    }

    @Test fun mustReadBackExactRemainderIncludingLastAccount() {
        for (after in listOf(confirmed, list("1"), list(), list("2", "3"), null)) {
            val reads = listOf(confirmed, after).iterator()
            assertEquals(AccountRemovalResult.UNCERTAIN,
                removeConfirmedAccount("1", confirmed, reads::next) { _, _ -> "REMOVED" })
        }
        val reads = listOf(list("1"), list()).iterator()
        assertEquals(AccountRemovalResult.REMOVED,
            removeConfirmedAccount("1", list("1"), reads::next) { _, _ -> "REMOVED" })
    }
}
