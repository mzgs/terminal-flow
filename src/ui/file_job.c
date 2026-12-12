#include "file_job.h"
#include <stdlib.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <pthread.h>
#  include <signal.h>
#endif

struct tf_file_job {
#ifdef _WIN32
    CRITICAL_SECTION lock;
#else
    pthread_mutex_t lock;
#endif
    /* Whichever side finishes second frees the job and its payload. */
    bool done;
    bool released;
    tf_sftp_conn *conn;
    void *data;
    void (*run)(void *);
    void (*cleanup)(void *);
};

static void lock_job(tf_file_job *job) {
#ifdef _WIN32
    EnterCriticalSection(&job->lock);
#else
    pthread_mutex_lock(&job->lock);
#endif
}

static void unlock_job(tf_file_job *job) {
#ifdef _WIN32
    LeaveCriticalSection(&job->lock);
#else
    pthread_mutex_unlock(&job->lock);
#endif
}

static void free_job(tf_file_job *job) {
#ifdef _WIN32
    DeleteCriticalSection(&job->lock);
#else
    pthread_mutex_destroy(&job->lock);
#endif
    job->cleanup(job->data);
    free(job);
}

#ifdef _WIN32
static DWORD WINAPI run_job(LPVOID arg) {
#else
static void *run_job(void *arg) {
    /* Cancelling ssh can close the pipe during a write. */
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &mask, NULL);
#endif
    tf_file_job *job = arg;
    job->run(job->data);
    tf_sftp_conn_worker_end(job->conn);
    lock_job(job);
    job->done = true;
    bool released = job->released;
    unlock_job(job);
    if (released) free_job(job);
    return 0;
}

tf_file_job *tf_file_job_start(tf_sftp_conn *conn, void *data,
                               void (*run)(void *), void (*cleanup)(void *)) {
    tf_file_job *job = calloc(1, sizeof *job);
    if (!job) { cleanup(data); return NULL; }
    job->conn = conn;
    job->data = data;
    job->run = run;
    job->cleanup = cleanup;
    tf_sftp_conn_worker_begin(conn);
#ifdef _WIN32
    InitializeCriticalSection(&job->lock);
    HANDLE th = CreateThread(NULL, 0, run_job, job, 0, NULL);
    if (th) { CloseHandle(th); return job; }
#else
    if (pthread_mutex_init(&job->lock, NULL) != 0) {
        tf_sftp_conn_worker_end(conn);
        cleanup(data);
        free(job);
        return NULL;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, run_job, job) == 0) {
        pthread_detach(th);
        return job;
    }
#endif
    tf_sftp_conn_worker_end(conn);
    free_job(job);
    return NULL;
}

void *tf_file_job_result(tf_file_job *job) {
    if (!job) return NULL;
    lock_job(job);
    void *result = job->done ? job->data : NULL;
    unlock_job(job);
    return result;
}

void tf_file_job_release(tf_file_job *job) {
    if (!job) return;
    lock_job(job);
    job->released = true;
    bool done = job->done;
    unlock_job(job);
    if (done) free_job(job);
}
