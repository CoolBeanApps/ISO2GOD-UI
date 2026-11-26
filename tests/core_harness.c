#include "converter.h"
#include <stdio.h>
#include <stdlib.h>
#include <locale.h>

static gpointer run(gpointer p) { converter_job_run(p); return NULL; }

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    if (argc < 4) return 64;
    ConverterJob *j = converter_job_new(argv[1], argv[2], argv[3], argc > 4 ? argv[4] : "",
        argc > 5 ? atoi(argv[5]) : TRUE, argc > 6 ? atoi(argv[6]) : 1);
    GThread *thread = g_thread_new("converter", run, j);
    if (argc > 7) { g_usleep((gulong)atoi(argv[7]) * 1000); converter_job_cancel(j); }
    g_thread_join(thread);
    g_print("RESULT=%s\nERROR=%s\nCANCELLED=%d\nCOMMITTED=%d\nPROGRESS=%.3f\nLOG:\n%s",
        j->result ? j->result : "", j->error ? j->error : "", j->cancelled, j->committed, j->progress, j->log->str);
    int code = j->committed ? 0 : (j->cancelled && !j->error ? 2 : 1);
    converter_job_free(j);
    return code;
}
