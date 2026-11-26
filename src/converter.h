#ifndef ISO2GOD_CONVERTER_H
#define ISO2GOD_CONVERTER_H
#include <gio/gio.h>

typedef struct {
    GMutex lock;
    gchar *engine, *source, *destination, *title;
    gboolean trim, cancelled, committed;
    guint threads;
    GSubprocess *process;
    gchar *stage, *result, *error, *phase, *game, *title_id;
    GString *log;
    gdouble progress;
    gint64 started;
    guint64 required_bytes;
} ConverterJob;

ConverterJob *converter_job_new(const gchar *engine, const gchar *source,
    const gchar *destination, const gchar *title, gboolean trim, guint threads);
void converter_job_free(ConverterJob *job);
void converter_job_cancel(ConverterJob *job);
void converter_job_run(ConverterJob *job);
#endif
