package com.lody.virtual.server.accounts;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;

/**
 * Caller holds accountsByUserId throughout each operation. All files live in the
 * same private directory. Existing Parcel bytes and filenames stay unchanged.
 * For paired writes, publishing accounts is the commit point. A leftover
 * accounts.next means the visibility change must be undone before either read.
 */
final class AccountFileStore {
    private final Path accounts, visibility, nextAccounts, nextVisibility, previous, absent;

    AccountFileStore(File accountFile, File visibilityFile) {
        accounts = accountFile.toPath();
        visibility = visibilityFile.toPath();
        nextAccounts = accounts.resolveSibling(accounts.getFileName() + ".next");
        nextVisibility = visibility.resolveSibling(visibility.getFileName() + ".next");
        previous = visibility.resolveSibling(visibility.getFileName() + ".previous");
        absent = visibility.resolveSibling(visibility.getFileName() + ".absent");
    }

    private static void stage(Path file, byte[] bytes) throws IOException {
        try (FileOutputStream out = new FileOutputStream(file.toFile())) {
            out.write(bytes);
            out.getFD().sync();
        }
    }

    private static void publish(Path source, Path target) throws IOException {
        Files.move(source, target, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }

    void recover() throws IOException {
        if (Files.exists(nextAccounts)) {
            if (Files.exists(previous)) {
                publish(previous, visibility);
            } else if (Files.exists(absent)) {
                Files.deleteIfExists(visibility);
            }
            Files.deleteIfExists(nextAccounts);
        }
        Files.deleteIfExists(previous);
        Files.deleteIfExists(absent);
        Files.deleteIfExists(nextVisibility);
    }

    byte[] readAccounts() throws IOException {
        return Files.notExists(accounts) ? null : Files.readAllBytes(accounts);
    }

    byte[] readVisibility() throws IOException {
        return Files.notExists(visibility) ? null : Files.readAllBytes(visibility);
    }

    void commit(byte[] accountBytes, byte[] visibilityBytes) throws IOException {
        recover();
        boolean paired = accountBytes != null && visibilityBytes != null;
        try {
            if (accountBytes != null) stage(nextAccounts, accountBytes);
            if (visibilityBytes != null) stage(nextVisibility, visibilityBytes);
            if (paired) {
                if (Files.notExists(visibility)) Files.createFile(absent);
                else publish(visibility, previous);
            }
            if (visibilityBytes != null) publish(nextVisibility, visibility);
            if (accountBytes != null) publish(nextAccounts, accounts);
        } catch (IOException | RuntimeException failure) {
            try {
                recover();
            } catch (IOException | RuntimeException recoveryFailure) {
                failure.addSuppressed(recoveryFailure);
            }
            throw failure;
        }
        // After publication a cleanup error must never roll back memory.
        if (paired) {
            try {
                recover();
            } catch (IOException | RuntimeException ignored) {
                // The next read/write retries cleanup before staging anything.
            }
        }
    }
}
