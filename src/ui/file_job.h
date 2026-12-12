#ifndef TF_FILE_JOB_H
#define TF_FILE_JOB_H

#include "sftp_client.h"

typedef struct tf_file_job tf_file_job;

/* Takes ownership of data, even on failure. The worker must not access UI state. */
tf_file_job *tf_file_job_start(tf_sftp_conn *conn, void *data,
                               void (*run)(void *), void (*cleanup)(void *));
void *tf_file_job_result(tf_file_job *job); /* NULL until finished, valid until release */
void tf_file_job_release(tf_file_job *job);

#endif
