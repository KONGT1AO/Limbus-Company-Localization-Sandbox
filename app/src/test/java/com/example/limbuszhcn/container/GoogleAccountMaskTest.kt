package com.example.limbuszhcn.container

import org.junit.Assert.assertEquals
import org.junit.Test

class GoogleAccountMaskTest {
    @Test fun duplicatesGetOneExtraCharacterOrStayBlocked() {
        val names = listOf("ab12345f@gmail.com", "ab98765f@gmail.com")
        val ids = listOf("1", "2")
        val first = maskedSnapshot(ids, names, AccountGuard.STOPPED)
        assertEquals(listOf("ab1***f@gmail.com", "ab9***f@gmail.com"), first.rows.map { it.label })
        val reordered = maskedSnapshot(ids.reversed(), names.reversed(), AccountGuard.STOPPED)
        assertEquals(true, reordered.canTarget("1", first))
        val readded = maskedSnapshot(listOf("3", "2"), names, AccountGuard.STOPPED)
        assertEquals(false, readded.canTarget("1", first))
        val same = maskedSnapshot(ids, listOf(names.first(), "ab11111f@gmail.com"), AccountGuard.STOPPED)
        assertEquals(false, same.canTarget("1", same))
        for (state in listOf(AccountGuard.BUSY, AccountGuard.UNKNOWN)) {
            assertEquals(false, maskedSnapshot(ids, names, state).canTarget("1", first))
        }
    }

    @Test fun onlyKnownIdleAllowsTargeting() {
        val none = emptySet<Int>()
        val gms = setOf(81)
        assertEquals(AccountGuard.STOPPED, accountGuard(none, gms, gms, false))
        assertEquals(AccountGuard.STOPPED, accountGuard(none, none, none, false))
        assertEquals(AccountGuard.BUSY, accountGuard(setOf(8), gms, gms, false))
        assertEquals(AccountGuard.BUSY, accountGuard(none, gms, gms, true))
        assertEquals(AccountGuard.UNKNOWN, accountGuard(null, gms, gms, false))
        assertEquals(AccountGuard.UNKNOWN, accountGuard(none, gms, null, false))
        assertEquals(AccountGuard.UNKNOWN, accountGuard(none, gms, gms, null))
        assertEquals(AccountGuard.UNKNOWN, accountGuard(none, gms, setOf(8, 81), false))
    }

    @Test fun masksPublicAddressesAndDiscardsAliases() {
        assertEquals("ab***f@gmail.com", maskGoogleAccount("abcdef+game@GMAIL.COM"))
        assertEquals("a***@googlemail.com", maskGoogleAccount("abc@googlemail.com"))
    }

    @Test fun hidesShortNamesAndPrivateDomains() {
        assertEquals("***@gmail.com", maskGoogleAccount("a@gmail.com"))
        assertEquals("***@***", maskGoogleAccount("ab+private@school.example"))
        assertEquals("ab***f@***", maskGoogleAccount("abcdef@work.example"))
    }

    @Test fun neverEchoesUnrecognizedIdentifiers() {
        for (name in listOf("", "123456789", "a@b@gmail.com", "abc\nxyz@gmail.com", "名字@gmail.com")) {
            assertEquals("***", maskGoogleAccount(name))
        }
    }
}
