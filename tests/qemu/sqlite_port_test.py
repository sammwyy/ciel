#!/usr/bin/env python3
"""Exercise upstream SQLite's Unix VFS, rollback journal and process locks."""
import argparse
from pathlib import Path
import sqlite3
import subprocess
import tempfile

from accounts_test import create
from qemu_test import Ciel
from source_port import source_port


def compile_sqlite(root, tests, cc):
    fixture = sqlite3.connect(tests / "fixture.db")
    fixture.execute("PRAGMA page_size=4096")
    fixture.execute("CREATE TABLE sample(data BLOB)")
    fixture.execute("INSERT INTO sample VALUES(zeroblob(9000))")
    fixture.commit()
    fixture.close()
    probe = root / "probe.c"
    probe.write_text(r"""
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <spawn.h>
#include <unistd.h>
#include "sqlite3.h"

static sqlite3 *db;
static const sqlite3_io_methods *original;

/* Stop inside checkpoint, after the first main-file write but before
 * SQLite can finish copying the committed frames or reset the WAL. */
static int first_write(sqlite3_file *file, const void *data, int n, sqlite3_int64 at)
{
    int rc = original->xWrite(file, data, n, at);
    if (rc || original->xSync(file, SQLITE_SYNC_FULL))
        return SQLITE_IOERR;
    puts("checkpoint partially copied");
    for (;;)
        sleep(1);
}

static int scalar(const char *sql, const char *expected)
{
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL))
        return 1;
    int bad = sqlite3_step(stmt) != SQLITE_ROW ||
              strcmp((const char *)sqlite3_column_text(stmt, 0), expected);
    return sqlite3_finalize(stmt) || bad;
}

static int child(const char *mode, int expected)
{
    pid_t pid;
    int status;
    char *args[] = {"/tests/sqlite.elf", (char *)mode, NULL};
    return posix_spawn(&pid, args[0], NULL, NULL, args, NULL) ||
           waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != expected;
}

static int run(const char *sql, int expected)
{
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL);
    if (rc == expected)
        return 0;
    fprintf(stderr, "%s: %d %s\n", sql, rc, sqlite3_errmsg(db));
    return 1;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "mapped")) {
        sqlite3_file *file = NULL;
        void *page = NULL;
        if (sqlite3_open_v2("/tests/fixture.db", &db, SQLITE_OPEN_READONLY, NULL) ||
            run("PRAGMA mmap_size=65536", SQLITE_OK) ||
            sqlite3_file_control(db, "main", SQLITE_FCNTL_FILE_POINTER, &file) || !file ||
            !file->pMethods->xFetch || file->pMethods->xFetch(file, 0, 4096, &page) || !page ||
            memcmp(page, "SQLite format 3", 16) || file->pMethods->xUnfetch(file, 0, page))
            return 9;
        sqlite3_stmt *stmt;
        if (sqlite3_prepare_v2(db, "SELECT data FROM sample", -1, &stmt, NULL) ||
            sqlite3_step(stmt) != SQLITE_ROW || sqlite3_column_bytes(stmt, 0) != 9000 ||
            ((const unsigned char *)sqlite3_column_blob(stmt, 0))[8999] ||
            sqlite3_finalize(stmt) || sqlite3_close(db))
            return 10;
        return 0;
    }
    int wal = argc > 1 && !strncmp(argv[1], "wal", 3);
    const char *path = wal ? "/data/shared.db" : "/data/records.db";
    if (sqlite3_open(path, &db))
        return 1;
    if (wal) {
        if (!strcmp(argv[1], "wal-recover")) {
            if (access("/data/shared.db-wal", F_OK) ||
                scalar("SELECT group_concat(n) FROM t", "11,22") ||
                scalar("SELECT sum(length(b)) FROM t", "18000") ||
                scalar("PRAGMA integrity_check", "ok") ||
                sqlite3_wal_checkpoint_v2(db, NULL, SQLITE_CHECKPOINT_TRUNCATE, NULL, NULL) ||
                sqlite3_close(db) || sqlite3_open(path, &db) ||
                scalar("SELECT sum(n) FROM t", "33") || sqlite3_close(db) || unlink(path))
                return 20;
            return 0;
        }
        if (!strcmp(argv[1], "wal-cut") || !strcmp(argv[1], "wal-checkpoint")) {
            if (scalar("PRAGMA journal_mode=WAL", "wal") ||
                sqlite3_wal_autocheckpoint(db, 0) ||
                run("PRAGMA synchronous=FULL; CREATE TABLE t(n,b);"
                    "INSERT INTO t VALUES(11,zeroblob(9000));"
                    "INSERT INTO t VALUES(22,zeroblob(9000))", SQLITE_OK))
                return 17;
            sqlite3_file *file;
            if (!strcmp(argv[1], "wal-cut")) {
                if (run("BEGIN; DELETE FROM t; INSERT INTO t VALUES(99,zeroblob(9000))", SQLITE_OK) ||
                    sqlite3_db_cacheflush(db) ||
                    sqlite3_file_control(db, "main", SQLITE_FCNTL_JOURNAL_POINTER, &file) ||
                    !file || file->pMethods->xSync(file, SQLITE_SYNC_FULL))
                    return 18;
                puts("uncommitted WAL flushed");
                for (;;)
                    sleep(1);
            }
            if (sqlite3_file_control(db, "main", SQLITE_FCNTL_FILE_POINTER, &file) || !file)
                return 19;
            original = file->pMethods;
            sqlite3_io_methods hooked = *original;
            hooked.xWrite = first_write;
            file->pMethods = &hooked;
            sqlite3_wal_checkpoint_v2(db, NULL, SQLITE_CHECKPOINT_TRUNCATE, NULL, NULL);
            return 21;
        }
        if (!strcmp(argv[1], "wal-write"))
            return run("BEGIN IMMEDIATE; INSERT INTO t VALUES(22); COMMIT", SQLITE_OK) ||
                   sqlite3_close(db) ? 12 : 27;
        if (!strcmp(argv[1], "wal-busy"))
            return run("BEGIN IMMEDIATE", SQLITE_BUSY) || sqlite3_close(db) ? 13 : 28;
        if (scalar("PRAGMA journal_mode=WAL", "wal") ||
            run("CREATE TABLE t(n); INSERT INTO t VALUES(11); BEGIN", SQLITE_OK) ||
            scalar("SELECT sum(n) FROM t", "11") || child("wal-write", 27))
            return 14;
        if (access("/data/shared.db-shm", F_OK) || access("/data/shared.db-wal", F_OK) ||
            scalar("SELECT sum(n) FROM t", "11") || run("COMMIT", SQLITE_OK) ||
            scalar("SELECT sum(n) FROM t", "33") || run("BEGIN IMMEDIATE", SQLITE_OK) ||
            child("wal-busy", 28) || run("ROLLBACK", SQLITE_OK))
            return 15;
        if (sqlite3_wal_checkpoint_v2(db, NULL, SQLITE_CHECKPOINT_TRUNCATE, NULL, NULL) ||
            sqlite3_close(db) || sqlite3_open(path, &db) ||
            scalar("PRAGMA journal_mode", "wal") || scalar("SELECT sum(n) FROM t", "33") ||
            scalar("PRAGMA integrity_check", "ok") || sqlite3_close(db) || unlink(path))
            return 16;
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "compete")) {
        if (run("BEGIN IMMEDIATE", SQLITE_BUSY) || sqlite3_close(db))
            return 2;
        return 26;
    }
    if (argc > 1 && (!strcmp(argv[1], "interrupt") || !strcmp(argv[1], "unsynced"))) {
        sqlite3_file *file = NULL;
        if (run("PRAGMA synchronous=FULL; BEGIN IMMEDIATE; DELETE FROM t", SQLITE_OK) ||
            sqlite3_db_cacheflush(db) || access("/data/records.db-journal", F_OK) ||
            sqlite3_file_control(db, "main", SQLITE_FCNTL_FILE_POINTER, &file) || !file ||
            (!strcmp(argv[1], "interrupt") && file->pMethods->xSync(file, SQLITE_SYNC_FULL)))
            return 8;
        puts("uncommitted pages flushed");
        for (;;)
            sleep(1);
    }
    if (argc > 1 && !strcmp(argv[1], "recover"))
        goto verify;
    if (run("PRAGMA synchronous=FULL; CREATE TABLE t(id INTEGER PRIMARY KEY, b BLOB);"
            "BEGIN; INSERT INTO t VALUES(1,zeroblob(9000)); COMMIT;"
            "BEGIN IMMEDIATE; DELETE FROM t", SQLITE_OK))
        return 3;
    if (child("compete", 26))
        return 4;
    if (run("ROLLBACK", SQLITE_OK) || sqlite3_close(db) || sqlite3_open(path, &db))
        return 5;
verify:;
    sqlite3_stmt *s;
    if (sqlite3_prepare_v2(db, "SELECT length(b) FROM t", -1, &s, NULL) ||
        sqlite3_step(s) != SQLITE_ROW || sqlite3_column_int(s, 0) != 9000 ||
        sqlite3_step(s) != SQLITE_DONE || sqlite3_finalize(s))
        return 6;
    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &s, NULL) ||
        sqlite3_step(s) != SQLITE_ROW || strcmp((const char *)sqlite3_column_text(s, 0), "ok") ||
        sqlite3_finalize(s) || sqlite3_close(db))
        return 7;
    return argc > 1 && (access("/data/records.db-journal", F_OK) == 0 || unlink(path));
}
""")
    cc("-Os", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
       "-DSQLITE_OS_UNIX=1", "-DSQLITE_THREADSAFE=0",
       "-DSQLITE_MAX_MMAP_SIZE=65536", "-DSQLITE_DEFAULT_MMAP_SIZE=0",
       "-DSQLITE_OMIT_LOAD_EXTENSION", "-DSQLITE_TEMP_STORE=3",
       "-DHAVE_PREAD", "-DHAVE_PWRITE", "-DHAVE_USLEEP", "-DSQLITE_DEFAULT_CACHE_SIZE=-64",
       "-DSQLITE_DEFAULT_MEMSTATUS=0", root / "sqlite3.c", probe, "-lm", "-o", tests / "sqlite.elf")


if __name__ == "__main__":
    options = argparse.ArgumentParser(add_help=False)
    options.add_argument("--journal", action="store_true")
    args, rest = options.parse_known_args()
    filesystem = "EXT4" if args.journal else "EXT2"
    digest = "1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032"
    with tempfile.TemporaryDirectory() as directory:
        disk = Path(directory) / "data.img"
        identity = create(disk, journal=args.journal)
        with source_port("sqlite-amalgamation-3500400", digest, compile_sqlite,
                         disk=disk, identity=identity, argv=rest) as vm:
            assert "persistent profile active" in vm.serial(), vm.serial()
            vm.run_program("sqlite", args="mapped")
            print("SQLite 3.50.4: Unix VFS xFetch and mapped ISO database: OK")
            start = len(vm.serial())
            vm.line("run /tests/sqlite.elf wal")
            assert vm.wait_for_serial("ring 3 exit status 0\n", 40, start), vm.serial()[start:]
            for status in (27, 28):
                assert f"ring 3 exit status {status}\n" in vm.serial()[start:]
            print(f"SQLite {filesystem}: WAL snapshot isolation, writer contention and checkpoint: OK")
            start = len(vm.serial())
            vm.line("run /tests/sqlite.elf")
            assert vm.wait_for_serial("ring 3 exit status 0\n", 60, start), vm.serial()[start:]
            assert "ring 3 exit status 26\n" in vm.serial()[start:], vm.serial()[start:]
            print(f"SQLite 3.50.4: {filesystem}, contention, rollback, reopen and integrity: OK")
            mode = "unsynced" if args.journal else "interrupt"
            vm.line(f"run /tests/sqlite.elf {mode}")
            assert vm.wait_for_serial("uncommitted pages flushed", 30, start), vm.serial()[start:]
            # Only EXT2 requires an explicit xSync of the uncommitted DB.
            # SQLite still syncs its own rollback journal on both filesystems.
            vm.stop()
            reboot = Ciel(vm.iso, mem=8, verbose=False)
            try:
                reboot.start([disk], extra=("-cpu", "pentium,-apic"))
                reboot.select_boot_mode("text")
                assert reboot.wait_for_serial("text console ready"), reboot.serial()
                reboot.run_program("sqlite", args="recover")
                for mode, marker in (("wal-cut", "uncommitted WAL flushed"),
                                     ("wal-checkpoint", "checkpoint partially copied")):
                    start = len(reboot.serial())
                    reboot.line(f"run /tests/sqlite.elf {mode}")
                    assert reboot.wait_for_serial(marker, 35, start), reboot.serial()[start:]
                    reboot.stop()
                    reboot.cleanup()
                    reboot = Ciel(vm.iso, mem=8, verbose=False)
                    reboot.start([disk], extra=("-cpu", "pentium,-apic"))
                    reboot.select_boot_mode("text")
                    assert reboot.wait_for_serial("text console ready"), reboot.serial()
                    reboot.run_program("sqlite", args="wal-recover")
                    print(f"SQLite {filesystem}: recovery after {marker}: OK")
                reboot.line("shutdown")
                assert reboot.proc.wait(timeout=15) == 0
            finally:
                reboot.stop()
                reboot.cleanup()
        subprocess.run(["e2fsck", "-fn", disk], check=True)
        print(f"SQLite {filesystem} hot-journal recovery after interruption on Pentium, 8 MiB: OK")
