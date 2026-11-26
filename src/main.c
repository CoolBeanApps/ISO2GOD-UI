#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#include <unistd.h>
#include "converter.h"
#include "style.h"

#define APP_VERSION "1.0.1"

typedef struct {
    GtkWidget *window, *source, *output, *browse, *choose, *advanced;
    GtkWidget *title, *trim, *threads, *convert, *cancel, *open;
    GtkWidget *phase, *detail, *percent, *progress, *log, *log_expander, *save_log;
    gchar *engine, *result, *settings;
    ConverterJob *job;
    guint timer;
    gboolean closing;
    gsize log_length;
} App;

static GtkWidget *label(const gchar *text, const gchar *css_class) {
    GtkWidget *w = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(w), 0);
    if (css_class) gtk_style_context_add_class(gtk_widget_get_style_context(w), css_class);
    return w;
}

static void accessible(GtkWidget *w, const gchar *name) {
    atk_object_set_name(gtk_widget_get_accessible(w), name);
}

static void style(GtkWidget *w, const gchar *name) {
    gtk_style_context_add_class(gtk_widget_get_style_context(w), name);
}

static void set_status(App *a, const gchar *text, const gchar *detail, const gchar *kind) {
    gtk_label_set_text(GTK_LABEL(a->phase), text);
    gtk_label_set_text(GTK_LABEL(a->detail), detail ? detail : "");
    GtkStyleContext *context = gtk_widget_get_style_context(a->phase);
    gtk_style_context_remove_class(context, "success");
    gtk_style_context_remove_class(context, "failure");
    if (kind) gtk_style_context_add_class(context, kind);
}

static gboolean draw_icon(GtkWidget *widget, cairo_t *cr, gpointer unused) {
    (void)unused;
    double w = gtk_widget_get_allocated_width(widget), h = gtk_widget_get_allocated_height(widget);
    cairo_set_source_rgb(cr, .48, .89, .68);
    cairo_arc(cr, w/2, h/2, 23, 0, 2*G_PI); cairo_fill(cr);
    cairo_set_source_rgb(cr, .06, .16, .11);
    cairo_set_line_width(cr, 2.2);
    cairo_arc(cr, w/2, h/2, 14, 0, 2*G_PI); cairo_stroke(cr);
    cairo_arc(cr, w/2, h/2, 4, 0, 2*G_PI); cairo_stroke(cr);
    cairo_move_to(cr, w/2-9, h/2-9); cairo_line_to(cr, w/2-5, h/2-5); cairo_stroke(cr);
    cairo_move_to(cr, w/2+9, h/2+9); cairo_line_to(cr, w/2+5, h/2+5); cairo_stroke(cr);
    return FALSE;
}

static void save_settings(App *a) {
    GKeyFile *key = g_key_file_new();
    g_key_file_set_string(key, "Settings", "output", gtk_entry_get_text(GTK_ENTRY(a->output)));
    g_key_file_set_boolean(key, "Settings", "trim", gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->trim)));
    g_key_file_set_integer(key, "Settings", "threads", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(a->threads)));
    gchar *parent = g_path_get_dirname(a->settings);
    if (g_mkdir_with_parents(parent, 0700) == 0) g_key_file_save_to_file(key, a->settings, NULL);
    g_free(parent); g_key_file_unref(key);
}

static void load_settings(App *a) {
    GKeyFile *key = g_key_file_new();
    if (g_key_file_load_from_file(key, a->settings, G_KEY_FILE_NONE, NULL)) {
        gchar *output = g_key_file_get_string(key, "Settings", "output", NULL);
        if (output && g_file_test(output, G_FILE_TEST_IS_DIR)) gtk_entry_set_text(GTK_ENTRY(a->output), output);
        if (g_key_file_has_key(key, "Settings", "trim", NULL))
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->trim), g_key_file_get_boolean(key, "Settings", "trim", NULL));
        if (g_key_file_has_key(key, "Settings", "threads", NULL))
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->threads), CLAMP(g_key_file_get_integer(key, "Settings", "threads", NULL), 1, 32));
        g_free(output);
    }
    g_key_file_unref(key);
}

static void inputs_changed(GtkEditable *unused, gpointer data) {
    (void)unused;
    App *a = data;
    if (a->job) return;
    gboolean ready = *gtk_entry_get_text(GTK_ENTRY(a->source)) && *gtk_entry_get_text(GTK_ENTRY(a->output));
    gtk_widget_set_sensitive(a->convert, ready);
    set_status(a, ready ? "Ready to convert" : "Ready when you are",
        ready ? "Your game will be saved in a new folder inside the output location."
              : "Choose a game ISO and an output folder to get started.", NULL);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->progress), 0);
    gtk_label_set_text(GTK_LABEL(a->percent), "0%");
}

static void select_source(App *a, const gchar *path) {
    gchar *absolute = g_canonicalize_filename(path, NULL);
    gtk_entry_set_text(GTK_ENTRY(a->source), absolute);
    gtk_widget_set_tooltip_text(a->source, absolute);
    g_free(absolute);
}

static void pick_iso(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    if (a->job) return;
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new("Select a game ISO", GTK_WINDOW(a->window),
        GTK_FILE_CHOOSER_ACTION_OPEN, "_Select ISO", "_Cancel");
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "ISO disc images (*.iso)");
    gtk_file_filter_add_pattern(filter, "*.iso");
    gtk_file_filter_add_pattern(filter, "*.ISO");
    gtk_file_filter_add_pattern(filter, "*.Iso");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
    GtkFileFilter *all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files"); gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all);
    const gchar *current = gtk_entry_get_text(GTK_ENTRY(a->source));
    if (*current) gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(dialog), current);
    else gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), g_get_home_dir());
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (path) select_source(a, path);
        g_free(path);
    }
    g_object_unref(dialog);
}

static void pick_output(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    if (a->job) return;
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new("Choose output folder", GTK_WINDOW(a->window),
        GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "_Use this folder", "_Cancel");
    const gchar *current = gtk_entry_get_text(GTK_ENTRY(a->output));
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), *current ? current : g_get_home_dir());
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (path) {
            gtk_entry_set_text(GTK_ENTRY(a->output), path);
            gtk_widget_set_tooltip_text(a->output, path);
            save_settings(a);
        }
        g_free(path);
    }
    g_object_unref(dialog);
}

static void refresh_log(App *a, const gchar *contents, gsize length) {
    if (length == a->log_length) return;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->log));
    gtk_text_buffer_set_text(buffer, contents, -1);
    GtkTextIter end; gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(a->log), &end, 0, FALSE, 0, 0);
    a->log_length = length;
    gtk_widget_set_sensitive(a->save_log, length > 0);
}

static gboolean tick(gpointer data) {
    App *a = data;
    ConverterJob *j = a->job;
    if (!j) return G_SOURCE_REMOVE;
    g_mutex_lock(&j->lock);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->progress), j->progress);
    gchar *pct = g_strdup_printf("%d%%", (int)(j->progress * 100));
    gtk_label_set_text(GTK_LABEL(a->percent), pct); g_free(pct);
    if (j->cancelled) {
        set_status(a, "Cancelling…", "Stopping the converter and removing partial files.", NULL);
    } else {
        gint64 elapsed = (g_get_monotonic_time() - j->started) / G_USEC_PER_SEC;
        gchar *subtitle = j->title_id
            ? g_strdup_printf("%s  ·  Title ID %s  ·  %lld:%02lld elapsed",
                j->game ? j->game : "Game", j->title_id, (long long)(elapsed / 60), (long long)(elapsed % 60))
            : g_strdup("Checking the disc image. This can take a moment.");
        set_status(a, j->phase, subtitle, NULL); g_free(subtitle);
    }
    refresh_log(a, j->log->str, j->log->len);
    g_mutex_unlock(&j->lock);
    return G_SOURCE_CONTINUE;
}

static void set_busy(App *a, gboolean busy) {
    gtk_widget_set_sensitive(a->source, !busy); gtk_widget_set_sensitive(a->output, !busy);
    gtk_widget_set_sensitive(a->browse, !busy); gtk_widget_set_sensitive(a->choose, !busy);
    gtk_widget_set_sensitive(a->advanced, !busy);
    gtk_widget_set_sensitive(a->convert, !busy);
    gtk_widget_set_sensitive(a->cancel, busy);
    gtk_widget_set_sensitive(a->open, !busy && a->result != NULL);
    gtk_button_set_label(GTK_BUTTON(a->convert), busy ? "Converting…" : "_Convert to GOD");
}

static void worker(GTask *task, gpointer object, gpointer task_data, GCancellable *cancel) {
    (void)object; (void)cancel;
    converter_job_run(task_data);
    g_task_return_boolean(task, TRUE);
}

static void finished(GObject *object, GAsyncResult *result, gpointer data) {
    (void)object;
    App *a = data;
    g_task_propagate_boolean(G_TASK(result), NULL);
    ConverterJob *j = a->job;
    if (a->timer) { g_source_remove(a->timer); a->timer = 0; }
    refresh_log(a, j->log->str, j->log->len);
    if (j->committed) {
        g_free(a->result); a->result = g_strdup(j->result);
        set_status(a, "Conversion complete", j->result, "success");
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->progress), 1);
        gtk_label_set_text(GTK_LABEL(a->percent), "100%");
    } else if (j->cancelled && !j->error) {
        set_status(a, "Conversion cancelled", "Partial files were removed. You can start another conversion.", NULL);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->progress), 0);
        gtk_label_set_text(GTK_LABEL(a->percent), "0%");
    } else {
        set_status(a, "Conversion failed", j->error ? j->error : "Open Conversion details for more information.", "failure");
        gtk_expander_set_expanded(GTK_EXPANDER(a->log_expander), TRUE);
    }
    a->job = NULL;
    set_busy(a, FALSE);
    converter_job_free(j);
    if (a->closing) gtk_widget_destroy(a->window);
}

static void start_conversion(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    if (a->job) return;
    const gchar *source = gtk_entry_get_text(GTK_ENTRY(a->source));
    const gchar *output = gtk_entry_get_text(GTK_ENTRY(a->output));
    if (!*source || !*output) return;
    save_settings(a);
    g_clear_pointer(&a->result, g_free);
    a->job = converter_job_new(a->engine, source, output, gtk_entry_get_text(GTK_ENTRY(a->title)),
        gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(a->trim)),
        gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(a->threads)));
    a->log_length = G_MAXSIZE;
    refresh_log(a, "", 0);
    gtk_expander_set_expanded(GTK_EXPANDER(a->log_expander), FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(a->progress), 0);
    gtk_label_set_text(GTK_LABEL(a->percent), "0%");
    set_status(a, "Reading ISO metadata…", "Checking the game before writing any files.", NULL);
    set_busy(a, TRUE);
    a->timer = g_timeout_add(120, tick, a);
    GTask *task = g_task_new(NULL, NULL, finished, a);
    g_task_set_task_data(task, a->job, NULL);
    g_task_run_in_thread(task, worker);
    g_object_unref(task);
}

static void cancel_conversion(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    if (!a->job) return;
    converter_job_cancel(a->job);
    gtk_widget_set_sensitive(a->cancel, FALSE);
    tick(a);
}

static void open_output(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    if (!a->result) return;
    gchar *uri = g_filename_to_uri(a->result, NULL, NULL);
    GError *error = NULL;
    if (uri && !gtk_show_uri_on_window(GTK_WINDOW(a->window), uri, GDK_CURRENT_TIME, &error)) {
        set_status(a, "Conversion complete", error->message, "success"); g_clear_error(&error);
    }
    g_free(uri);
}

static void save_log(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new("Save conversion log", GTK_WINDOW(a->window),
        GTK_FILE_CHOOSER_ACTION_SAVE, "Save log", "Cancel");
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "iso2god-conversion.log");
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->log));
        GtkTextIter begin, end; gtk_text_buffer_get_bounds(buffer, &begin, &end);
        gchar *contents = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
        GError *error = NULL;
        if (!g_file_set_contents(path, contents, -1, &error)) {
            GtkWidget *message = gtk_message_dialog_new(GTK_WINDOW(a->window), GTK_DIALOG_MODAL,
                GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "Could not save the log");
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(message), "%s", error->message);
            gtk_dialog_run(GTK_DIALOG(message)); gtk_widget_destroy(message); g_clear_error(&error);
        }
        g_free(contents); g_free(path);
    }
    g_object_unref(dialog);
}

static gboolean closing(GtkWidget *widget, GdkEvent *event, gpointer data) {
    (void)widget; (void)event;
    App *a = data;
    if (!a->job) { save_settings(a); return FALSE; }
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(a->window), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Cancel this conversion and close?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
        "The conversion is still running. Cancelling removes its partial files.");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Keep converting", GTK_RESPONSE_CANCEL,
        "Cancel and close", GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    gint response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (response == GTK_RESPONSE_ACCEPT) { a->closing = TRUE; cancel_conversion(NULL, a); }
    return TRUE;
}

static gboolean key_press(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    (void)widget;
    App *a = data;
    gboolean ctrl = (event->state & GDK_CONTROL_MASK) != 0;
    if (ctrl && (event->keyval == GDK_KEY_o || event->keyval == GDK_KEY_O)) {
        if (event->state & GDK_SHIFT_MASK) pick_output(NULL, a); else pick_iso(NULL, a);
        return TRUE;
    }
    if (ctrl && (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter)) {
        start_conversion(NULL, a); return TRUE;
    }
    if (event->keyval == GDK_KEY_Escape && a->job) { cancel_conversion(NULL, a); return TRUE; }
    return FALSE;
}

static void dropped(GtkWidget *widget, GdkDragContext *context, gint x, gint y,
    GtkSelectionData *selection, guint info, guint time, gpointer data) {
    (void)widget; (void)x; (void)y; (void)info;
    App *a = data;
    gboolean accepted = FALSE;
    if (!a->job) {
        gchar **uris = gtk_selection_data_get_uris(selection);
        if (uris && uris[0] && !uris[1]) {
            gchar *path = g_filename_from_uri(uris[0], NULL, NULL);
            if (path) {
                if (g_file_test(path, G_FILE_TEST_IS_DIR)) gtk_entry_set_text(GTK_ENTRY(a->output), path);
                else select_source(a, path);
                accepted = TRUE;
            }
            g_free(path);
        }
        g_strfreev(uris);
    }
    gtk_drag_finish(context, accepted, FALSE, time);
}

static void about(GtkButton *button, gpointer data) {
    (void)button;
    App *a = data;
    const gchar *authors[] = {"ISO2GOD Desktop", "Conversion engine: Ilia Pozdnyakov / iso2god-rs contributors", NULL};
    gtk_show_about_dialog(GTK_WINDOW(a->window), "program-name", "ISO2GOD Desktop", "version", APP_VERSION,
        "comments", "Convert Xbox 360 and original Xbox game ISOs into Games on Demand content.\n\nSelect an ISO, choose an output folder, then convert.\nDrag a file or folder onto the window to select it.\n\nCtrl+O: select ISO\nCtrl+Shift+O: output folder\nCtrl+Enter: convert\nEsc: cancel",
        "authors", authors, "license-type", GTK_LICENSE_MIT_X11,
        "website", "https://github.com/iliazeus/iso2god-rs", "website-label", "Original conversion engine", NULL);
}

static GtkWidget *path_card(App *a, gboolean source) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10); style(card, "card");
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_pack_start(GTK_BOX(top), label(source ? "01" : "02", "step"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), label(source ? "Game ISO" : "Output folder", "card-title"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), top, FALSE, FALSE, 0);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *entry = gtk_entry_new(); style(entry, "path");
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), source ? "Choose an Xbox game disc image…" : "Choose where to save converted games…");
    gtk_editable_set_editable(GTK_EDITABLE(entry), FALSE);
    gtk_widget_set_hexpand(entry, TRUE);
    accessible(entry, source ? "Selected ISO path" : "Selected output folder");
    GtkWidget *button = gtk_button_new_with_mnemonic(source ? "_Select ISO…" : "_Output folder…");
    gtk_widget_set_size_request(button, 152, -1);
    gtk_box_pack_start(GTK_BOX(row), entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(card), label(source ? "Select a file, or drop it anywhere in this window."
        : "Each conversion gets its own folder. Existing files are kept.", "hint"), FALSE, FALSE, 0);
    if (source) { a->source = entry; a->browse = button; g_signal_connect(button, "clicked", G_CALLBACK(pick_iso), a); }
    else { a->output = entry; a->choose = button; g_signal_connect(button, "clicked", G_CALLBACK(pick_output), a); }
    g_signal_connect(entry, "changed", G_CALLBACK(inputs_changed), a);
    return card;
}

static void build_window(App *a) {
    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(a->window), "ISO2GOD Desktop");
    gtk_window_set_default_size(GTK_WINDOW(a->window), 780, 750);
    gtk_window_set_position(GTK_WINDOW(a->window), GTK_WIN_POS_CENTER);
    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(header), "ISO2GOD Desktop");
    gtk_window_set_titlebar(GTK_WINDOW(a->window), header);
    GtkWidget *help = gtk_button_new_with_label("About"); style(help, "small");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), help);
    g_signal_connect(help, "clicked", G_CALLBACK(about), a);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(a->window), scroll);
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(body), 28);
    gtk_container_add(GTK_CONTAINER(scroll), body);

    GtkWidget *hero = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
    gtk_widget_set_margin_bottom(hero, 7);
    GtkWidget *icon = gtk_drawing_area_new(); gtk_widget_set_size_request(icon, 54, 68);
    g_signal_connect(icon, "draw", G_CALLBACK(draw_icon), NULL);
    gtk_box_pack_start(GTK_BOX(hero), icon, FALSE, FALSE, 0);
    GtkWidget *headings = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_box_pack_start(GTK_BOX(headings), label("ISO TO GAMES ON DEMAND", "eyebrow"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(headings), label("Your games, converted.", "headline"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(headings), label("Choose an ISO. Pick a folder. You're ready to go.", "subtitle"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hero), headings, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(body), hero, FALSE, FALSE, 0);

    /* Create every referenced control before changed signals can run. */
    a->convert = gtk_button_new_with_mnemonic("_Convert to GOD"); style(a->convert, "primary");
    a->phase = label("Ready when you are", "status-title");
    a->detail = label("Choose a game ISO and an output folder to get started.", "hint");
    gtk_label_set_line_wrap(GTK_LABEL(a->detail), TRUE);
    gtk_label_set_selectable(GTK_LABEL(a->detail), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(a->detail), 80);
    a->progress = gtk_progress_bar_new();
    a->percent = label("0%", "percent");
    gtk_box_pack_start(GTK_BOX(body), path_card(a, TRUE), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), path_card(a, FALSE), FALSE, FALSE, 0);

    a->advanced = gtk_expander_new("Conversion options");
    GtkWidget *options = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(options, 10); gtk_widget_set_margin_bottom(options, 8);
    gtk_box_pack_start(GTK_BOX(options), label("Game title (optional)", "hint"), FALSE, FALSE, 0);
    a->title = gtk_entry_new(); gtk_entry_set_max_length(GTK_ENTRY(a->title), 63);
    gtk_entry_set_placeholder_text(GTK_ENTRY(a->title), "Use the title from the built-in game database");
    accessible(a->title, "Custom game title");
    gtk_box_pack_start(GTK_BOX(options), a->title, FALSE, FALSE, 0);
    GtkWidget *opts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    a->trim = gtk_check_button_new_with_label("Trim unused space from the end");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->trim), TRUE);
    gtk_box_pack_start(GTK_BOX(opts), a->trim, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(opts), label("Worker threads", "hint"), FALSE, FALSE, 0);
    a->threads = gtk_spin_button_new_with_range(1, 32, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->threads), 1);
    gtk_widget_set_tooltip_text(a->threads, "1 is the safest default for hard drives. More threads may help on an SSD.");
    accessible(a->threads, "Worker threads");
    gtk_box_pack_start(GTK_BOX(opts), a->threads, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(options), opts, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(a->advanced), options);
    gtk_box_pack_start(GTK_BOX(body), a->advanced, FALSE, FALSE, 0);

    GtkWidget *status = gtk_box_new(GTK_ORIENTATION_VERTICAL, 11); style(status, "card");
    GtkWidget *status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_pack_start(GTK_BOX(status_row), a->phase, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(status_row), a->percent, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status), status_row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status), a->progress, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status), a->detail, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), status, FALSE, FALSE, 0);

    a->log_expander = gtk_expander_new("Conversion details");
    GtkWidget *log_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *log_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(log_scroll, -1, 125);
    a->log = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(a->log), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(a->log), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(a->log), 10);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(a->log), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(a->log), 8);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(a->log), 8);
    accessible(a->log, "Conversion log");
    gtk_container_add(GTK_CONTAINER(log_scroll), a->log);
    gtk_box_pack_start(GTK_BOX(log_box), log_scroll, TRUE, TRUE, 0);
    a->save_log = gtk_button_new_with_label("Save log…"); style(a->save_log, "small");
    gtk_widget_set_halign(a->save_log, GTK_ALIGN_END);
    gtk_widget_set_sensitive(a->save_log, FALSE);
    g_signal_connect(a->save_log, "clicked", G_CALLBACK(save_log), a);
    gtk_box_pack_start(GTK_BOX(log_box), a->save_log, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(a->log_expander), log_box);
    gtk_box_pack_start(GTK_BOX(body), a->log_expander, FALSE, FALSE, 0);

    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    a->open = gtk_button_new_with_label("Open output folder");
    a->cancel = gtk_button_new_with_label("Cancel");
    gtk_widget_set_sensitive(a->open, FALSE); gtk_widget_set_sensitive(a->cancel, FALSE);
    gtk_widget_set_sensitive(a->convert, FALSE);
    gtk_box_pack_start(GTK_BOX(actions), a->open, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(actions), a->convert, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(actions), a->cancel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), actions, FALSE, FALSE, 0);
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(footer, 5);
    gtk_box_pack_start(GTK_BOX(footer), label("Runs locally · No uploads · Original ISO kept", "footer"), TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(footer), label("v" APP_VERSION, "footer"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(body), footer, FALSE, FALSE, 0);
    g_signal_connect(a->convert, "clicked", G_CALLBACK(start_conversion), a);
    g_signal_connect(a->cancel, "clicked", G_CALLBACK(cancel_conversion), a);
    g_signal_connect(a->open, "clicked", G_CALLBACK(open_output), a);
    g_signal_connect(a->window, "delete-event", G_CALLBACK(closing), a);
    g_signal_connect(a->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(a->window, "key-press-event", G_CALLBACK(key_press), a);
    GtkTargetEntry targets[] = {{"text/uri-list", 0, 0}};
    gtk_drag_dest_set(a->window, GTK_DEST_DEFAULT_ALL, targets, 1, GDK_ACTION_COPY);
    g_signal_connect(a->window, "drag-data-received", G_CALLBACK(dropped), a);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--version")) { g_print("ISO2GOD Desktop %s\n", APP_VERSION); return 0; }
    gchar *initial_iso = NULL, *initial_output = NULL;
    GOptionEntry entries[] = {
        {"iso", 0, 0, G_OPTION_ARG_FILENAME, &initial_iso, "Preselect a game ISO", "FILE"},
        {"output", 0, 0, G_OPTION_ARG_FILENAME, &initial_output, "Preselect an output folder", "FOLDER"},
        {NULL, 0, 0, 0, NULL, NULL, NULL}
    };
    GOptionContext *context = g_option_context_new("[ISO file] - graphical ISO to GOD converter");
    g_option_context_add_main_entries(context, entries, NULL);
    g_option_context_add_group(context, gtk_get_option_group(TRUE));
    GError *error = NULL;
    if (!g_option_context_parse(context, &argc, &argv, &error)) {
        g_printerr("%s\n", error->message); g_clear_error(&error); g_option_context_free(context); return 1;
    }
    g_option_context_free(context);
    if (!initial_iso && argc == 2) initial_iso = g_strdup(argv[1]);
    g_set_application_name("ISO2GOD Desktop");
    g_set_prgname("iso2god-desktop");
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, app_css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    App a = {0};
    gchar executable[4096];
    ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable)-1);
    if (length <= 0) return 1;
    executable[length] = '\0';
    gchar *appdir = g_path_get_dirname(executable);
    a.engine = g_build_filename(appdir, "iso2god-engine", NULL);
    gchar *icon_path = g_build_filename(appdir, "iso2god.png", NULL);
    gtk_window_set_default_icon_from_file(icon_path, NULL);
    g_free(icon_path); g_free(appdir);
    a.settings = g_build_filename(g_get_user_config_dir(), "iso2god-desktop", "settings.ini", NULL);
    build_window(&a);
    load_settings(&a);
    if (initial_iso) select_source(&a, initial_iso);
    if (initial_output) {
        gchar *absolute = g_canonicalize_filename(initial_output, NULL);
        gtk_entry_set_text(GTK_ENTRY(a.output), absolute); g_free(absolute);
    }
    inputs_changed(NULL, &a);
    gtk_widget_show_all(a.window);
    gtk_widget_grab_focus(a.browse);
    gtk_main();
    g_free(initial_iso); g_free(initial_output);
    g_free(a.engine); g_free(a.result); g_free(a.settings);
    return 0;
}
