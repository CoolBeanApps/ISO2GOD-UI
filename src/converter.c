#define _GNU_SOURCE
#include "converter.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

ConverterJob *converter_job_new(const gchar *engine, const gchar *source,
    const gchar *destination, const gchar *title, gboolean trim, guint threads) {
    ConverterJob *j = g_new0(ConverterJob, 1);
    g_mutex_init(&j->lock);
    j->engine = g_strdup(engine);
    j->source = g_strdup(source);
    j->destination = g_strdup(destination);
    j->title = g_strdup(title);
    j->trim = trim;
    j->threads = CLAMP(threads, 1, 32);
    j->log = g_string_new("");
    j->phase = g_strdup("Reading ISO metadata…");
    j->started = g_get_monotonic_time();
    return j;
}

void converter_job_free(ConverterJob *j) {
    if (!j) return;
    g_clear_object(&j->process);
    g_free(j->engine); g_free(j->source); g_free(j->destination);
    g_free(j->title); g_free(j->stage); g_free(j->result);
    g_free(j->error); g_free(j->phase); g_free(j->game); g_free(j->title_id);
    g_string_free(j->log, TRUE);
    g_mutex_clear(&j->lock);
    g_free(j);
}

void converter_job_cancel(ConverterJob *j) {
    g_mutex_lock(&j->lock);
    if (!j->committed) {
        j->cancelled = TRUE;
        if (j->process) g_subprocess_force_exit(j->process);
    }
    g_mutex_unlock(&j->lock);
}

static gboolean is_cancelled(ConverterJob *j) {
    g_mutex_lock(&j->lock);
    gboolean cancelled = j->cancelled;
    g_mutex_unlock(&j->lock);
    return cancelled;
}

static void fail(ConverterJob *j, const gchar *message) {
    if (!j->error) j->error = g_strdup(message);
}

/* Only delete our private staging tree. lstat prevents following symlinks. */
static gboolean remove_staging_tree(const gchar *path) {
    struct stat st;
    if (g_lstat(path, &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return g_unlink(path) == 0;
    GDir *dir = g_dir_open(path, 0, NULL);
    if (!dir) return FALSE;
    const gchar *name;
    gboolean okay = TRUE;
    while ((name = g_dir_read_name(dir))) {
        gchar *child = g_build_filename(path, name, NULL);
        if (!remove_staging_tree(child)) okay = FALSE;
        g_free(child);
    }
    g_dir_close(dir);
    if (g_rmdir(path) != 0) okay = FALSE;
    return okay;
}

static void parse_line(ConverterJob *j, const gchar *line, gboolean inspection) {
    g_mutex_lock(&j->lock);
    /* Keep a bounded log even if an engine produces excessive diagnostics. */
    if (j->log->len > 240000) g_string_erase(j->log, 0, 120000);
    g_string_append_printf(j->log, "%s\n", line);
    gchar *clean = g_strdup(line);
    g_strstrip(clean);
    if (g_str_has_prefix(clean, "Title ID: ")) {
        g_free(j->title_id); j->title_id = g_strdup(clean + 10);
    } else if (g_str_has_prefix(clean, "Name: ")) {
        g_free(j->game); j->game = g_strdup(clean + 6);
    } else if (g_str_has_prefix(clean, "Required bytes: ")) {
        j->required_bytes = g_ascii_strtoull(clean + 16, NULL, 10);
    }
    if (!inspection) {
        guint64 current = 0, total = 0;
        if (g_str_has_prefix(clean, "writing part files:")) {
            gchar *end = NULL;
            current = g_ascii_strtoull(clean + 19, &end, 10);
            if (end && *end == '/') total = g_ascii_strtoull(end + 1, NULL, 10);
        }
        if (total) {
            j->progress = 0.03 + 0.92 * ((gdouble)current / total);
            g_free(j->phase);
            j->phase = g_strdup_printf("Converting game data · %" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT " parts", current, total);
        } else if (g_str_has_prefix(clean, "calculating MHT")) {
            j->progress = 0.96;
            g_free(j->phase); j->phase = g_strdup("Finalizing content hashes…");
        } else if (g_str_has_prefix(clean, "writing con header")) {
            j->progress = 0.99;
            g_free(j->phase); j->phase = g_strdup("Writing game package…");
        }
    }
    g_free(clean);
    g_mutex_unlock(&j->lock);
}

static gboolean run_engine(ConverterJob *j, gboolean inspection) {
    if (is_cancelled(j)) return FALSE;
    gchar *thread_count = g_strdup_printf("%u", j->threads);
    const gchar *argv[16];
    guint n = 0;
    argv[n++] = j->engine;
    if (inspection) argv[n++] = "--dry-run";
    argv[n++] = j->trim ? "--trim=from-end" : "--trim=none";
    argv[n++] = "--num-threads"; argv[n++] = thread_count;
    if (j->title && *j->title) {
        argv[n++] = "--game-title"; argv[n++] = j->title;
    }
    argv[n++] = "--";
    argv[n++] = j->source;
    argv[n++] = inspection ? j->destination : j->stage;
    argv[n] = NULL;
    GError *error = NULL;
    GSubprocess *process = g_subprocess_newv(argv,
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE, &error);
    g_free(thread_count);
    if (!process) {
        fail(j, error->message); g_clear_error(&error); return FALSE;
    }
    g_mutex_lock(&j->lock);
    j->process = g_object_ref(process);
    if (j->cancelled) g_subprocess_force_exit(process);
    g_mutex_unlock(&j->lock);
    GDataInputStream *stream = g_data_input_stream_new(g_subprocess_get_stdout_pipe(process));
    gchar *line;
    while ((line = g_data_input_stream_read_line(stream, NULL, NULL, &error))) {
        gchar *valid = g_utf8_make_valid(line, -1);
        parse_line(j, valid, inspection);
        g_free(valid); g_free(line);
    }
    if (error) {
        fail(j, error->message); g_clear_error(&error);
        g_subprocess_force_exit(process);
    }
    gboolean okay = g_subprocess_wait_check(process, NULL, &error);
    if (!okay && !is_cancelled(j)) {
        gchar *message = g_strdup_printf("%s Open Conversion details for the converter's error.",
            inspection ? "This file could not be read as a supported Xbox game ISO." : "The conversion did not finish.");
        fail(j, message); g_free(message);
    }
    g_clear_error(&error);
    g_mutex_lock(&j->lock);
    g_clear_object(&j->process);
    g_mutex_unlock(&j->lock);
    g_object_unref(stream); g_object_unref(process);
    return okay && !j->error && !is_cancelled(j);
}

/* Commit with Linux RENAME_NOREPLACE, including the final race with other apps. */
static gboolean commit(ConverterJob *j) {
    gchar *basename = g_path_get_basename(j->source);
    gchar *dot = strrchr(basename, '.');
    if (dot && dot != basename) *dot = '\0';
    if (!*basename || !strcmp(basename, ".") || !strcmp(basename, "..")) {
        g_free(basename); basename = g_strdup("Game");
    }
    /* Leave room for the suffix on filesystems with a 255-byte name limit. */
    while (strlen(basename) > 200) {
        gchar *end = g_utf8_find_prev_char(basename, basename + strlen(basename));
        if (!end) break;
        *end = '\0';
    }
    gboolean okay = FALSE;
    g_mutex_lock(&j->lock);
    for (guint i = 1; !j->cancelled && i <= 9999; i++) {
        gchar *name = i == 1 ? g_strdup_printf("%s-GOD", basename)
                            : g_strdup_printf("%s-GOD (%u)", basename, i);
        gchar *target = g_build_filename(j->destination, name, NULL);
        g_free(name);
        if (renameat2(AT_FDCWD, j->stage, AT_FDCWD, target, RENAME_NOREPLACE) == 0) {
            j->result = target;
            j->committed = TRUE;
            j->progress = 1.0;
            okay = TRUE;
            break;
        }
        int saved_errno = errno;
        g_free(target);
        if (saved_errno != EEXIST && saved_errno != ENOTEMPTY) {
            gchar *message = g_strdup_printf("Could not publish the finished folder: %s", g_strerror(saved_errno));
            fail(j, message); g_free(message); break;
        }
    }
    if (!okay && !j->cancelled && !j->error) fail(j, "Too many folders with the same name. Choose another output folder.");
    g_mutex_unlock(&j->lock);
    g_free(basename);
    return okay;
}

void converter_job_run(ConverterJob *j) {
    struct stat st;
    if (g_stat(j->source, &st) != 0 || !S_ISREG(st.st_mode) || access(j->source, R_OK) != 0) {
        fail(j, "The selected ISO cannot be read. Choose an existing game ISO."); return;
    }
    if (!g_file_test(j->engine, G_FILE_TEST_IS_EXECUTABLE)) {
        fail(j, "The bundled converter is missing. Extract the entire app folder, then launch ISO2GOD again."); return;
    }
    if (!g_file_test(j->destination, G_FILE_TEST_IS_DIR)) {
        fail(j, "The output folder no longer exists. Choose another folder."); return;
    }
    /* Header has room for 63 UTF-16 units plus its terminator. */
    if (j->title && *j->title) {
        glong units = 0;
        gunichar2 *utf16 = g_utf8_to_utf16(j->title, -1, NULL, &units, NULL);
        g_free(utf16);
        if (units > 63) { fail(j, "The custom game title is too long. Use 63 characters or fewer (emoji count as two)."); return; }
    }
    if (!run_engine(j, TRUE)) return;
    struct statvfs space;
    if (j->required_bytes && statvfs(j->destination, &space) == 0) {
        guint64 available = (guint64)space.f_bavail * space.f_frsize;
        if (available < j->required_bytes) {
            gchar *needed = g_format_size(j->required_bytes), *free_space = g_format_size(available);
            gchar *message = g_strdup_printf("Not enough free space. This conversion needs about %s; this folder has %s available.", needed, free_space);
            fail(j, message); g_free(message); g_free(needed); g_free(free_space); return;
        }
    }
    if (is_cancelled(j)) return;
    j->stage = g_build_filename(j->destination, ".iso2god-XXXXXX", NULL);
    if (!g_mkdtemp(j->stage)) {
        gchar *message = g_strdup_printf("Cannot write to the output folder: %s", g_strerror(errno));
        fail(j, message); g_free(message); return;
    }
    if (run_engine(j, FALSE) && !is_cancelled(j)) {
        /* A zero exit without a GOD header is not a successful conversion. */
        if (j->title_id && strlen(j->title_id) == 8 && strspn(j->title_id, "0123456789ABCDEFabcdef") == 8) {
            gchar *title_path = g_build_filename(j->stage, j->title_id, NULL);
            if (g_file_test(title_path, G_FILE_TEST_IS_DIR)) commit(j);
            else fail(j, "The converter did not create its expected game folder.");
            g_free(title_path);
        } else fail(j, "The converter returned no valid game title ID.");
    }
    if (j->stage && !j->committed && !remove_staging_tree(j->stage)) {
        g_mutex_lock(&j->lock);
        g_string_append_printf(j->log, "Could not remove partial files at: %s\n", j->stage);
        if (!j->error) j->error = g_strdup_printf("Partial files could not be removed from %s. Remove this folder manually before retrying.", j->stage);
        g_mutex_unlock(&j->lock);
    }
}
