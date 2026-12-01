#include "vice.h"
#include "archdep.h"
#include "lib.h"
#include "log.h"
#include "render_thread.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

log_t log_open(const char *id) { return LOG_DEFAULT; }
int log_verbose(log_t log, const char *format, ...) { return 0; }
int log_message(log_t log, const char *format, ...) { return 0; }
int log_error(log_t log, const char *format, ...) { abort(); }
void archdep_vice_exit(int code) { abort(); }

static void count_jobs(void *job_data, void *context)
{
    int *counts = context;
    int job = vice_ptr_to_int(job_data);
    counts[job]++;
}

int main(void)
{
    int a[4] = {0}, b[4] = {0};
    render_thread_t first = render_thread_create(count_jobs, a);
    render_thread_t second = render_thread_create(count_jobs, b);
    for (int i = 0; i < 10; i++) {
        render_thread_push_job(first, render_thread_render);
        render_thread_initiate_shutdown(first);
        render_thread_join(first);
        assert(a[render_thread_init] == i + 1);
        assert(a[render_thread_render] == i + 1);
        assert(a[render_thread_shutdown] == i + 1);
        first = render_thread_create(count_jobs, a);
        render_thread_push_job(second, render_thread_render);
    }
    render_thread_shutdown_and_join_all();
    assert(a[render_thread_init] == 11 && a[render_thread_shutdown] == 11);
    assert(b[render_thread_init] == 1 && b[render_thread_shutdown] == 1);
    assert(b[render_thread_render] == 10);
    puts("render threads: two canvases and repeated backend replacement passed");
    return 0;
}
