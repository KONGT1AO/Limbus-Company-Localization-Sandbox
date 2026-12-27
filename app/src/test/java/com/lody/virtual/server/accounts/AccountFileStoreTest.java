package com.lody.virtual.server.accounts;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

import static org.junit.Assert.*;

public class AccountFileStoreTest {
    @Rule public TemporaryFolder tmp = new TemporaryFolder();
    private final byte[] original = {1,0,0,0,0,0,0,0,4,0,0,0,0,0,0,0};
    private final byte[] replacement = {1,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0};

    private Path path(String name) { return new File(tmp.getRoot(), name).toPath(); }
    private AccountFileStore open() throws IOException {
        AccountFileStore store = new AccountFileStore(path("a").toFile(), path("v").toFile());
        store.recover();
        return store;
    }

    @Test public void readsLegacyFilesUnmodifiedAndCommitsSingleAndPairedUpdates() throws Exception {
        Files.write(path("a"), original);
        Files.write(path("v"), replacement);
        AccountFileStore store = open();
        assertArrayEquals(original, store.readAccounts());
        assertArrayEquals(replacement, store.readVisibility());
        store.commit(replacement, null);
        assertArrayEquals(replacement, open().readAccounts());
        assertArrayEquals(replacement, open().readVisibility());
        store.commit(null, original);
        assertArrayEquals(original, open().readVisibility());
        store.commit(original, replacement);
        assertArrayEquals(original, open().readAccounts());
        assertArrayEquals(replacement, open().readVisibility());
        assertEquals(2, tmp.getRoot().list().length);
    }

    @Test public void interruptedBeforeAccountsPublicationRestoresBothFiles() throws Exception {
        open().commit(original, original);
        Files.write(path("a.next"), replacement);
        Files.move(path("v"), path("v.previous"));
        Files.write(path("v"), replacement);
        assertArrayEquals(original, open().readAccounts());
        assertArrayEquals(original, open().readVisibility());
        assertEquals(2, tmp.getRoot().list().length);
    }

    @Test public void interruptedFirstWriteRestoresAbsence() throws Exception {
        Files.write(path("a.next"), replacement);
        Files.createFile(path("v.absent"));
        Files.write(path("v"), replacement);
        assertNull(open().readAccounts());
        assertNull(open().readVisibility());
        assertEquals(0, tmp.getRoot().list().length);
    }

    @Test public void interruptedAfterCommitKeepsNewPair() throws Exception {
        open().commit(replacement, replacement);
        Files.write(path("v.previous"), original);
        assertArrayEquals(replacement, open().readAccounts());
        assertArrayEquals(replacement, open().readVisibility());
        assertEquals(2, tmp.getRoot().list().length);
    }

    @Test public void failedLastRenameUndoesPublishedVisibility() throws Exception {
        AccountFileStore store = open();
        Files.createDirectory(path("a"));
        Files.write(path("v"), original);
        try {
            store.commit(replacement, replacement);
            fail("Cannot replace a directory with a file");
        } catch (IOException expected) {
            assertArrayEquals(original, open().readVisibility());
            assertTrue(Files.isDirectory(path("a")));
            assertEquals(2, tmp.getRoot().list().length);
        }
    }
}
