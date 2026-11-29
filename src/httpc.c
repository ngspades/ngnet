/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 ngspades contributors */
/* HTTP through libcurl on worker threads: the caller's tick never blocks.
   One thread per call (a handful per 30 s); results come back through
   nghttp_take on the caller's thread. */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <curl/curl.h>

#include "internal.h"

typedef struct job
{
    nghttp_req_t req;
    char *method, *url, *body;
    uint32_t id;
    struct job* next;
} job_t;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static nghttp_result_t* done;
static size_t           done_n, done_cap;
static int              active;
static volatile int     stopping;
static uint32_t         next_id = 1;
static pthread_once_t   once    = PTHREAD_ONCE_INIT;

static void init_curl(void)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

typedef struct
{
    char*  p;
    size_t n;
} buf_t;

static size_t write_cb(char* d, size_t sz, size_t nm, void* ud)
{
    buf_t* b = ud;
    size_t n = sz * nm;
    if (b->n + n > (4u << 20)) {
        return 0;
    }
    char* np = realloc(b->p, b->n + n + 1);
    if (np == NULL) {
        return 0;
    }
    b->p = np;
    memcpy(np + b->n, d, n);
    b->n += n;
    np[b->n] = '\0';
    return n;
}

static int progress_cb(void* ud, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    (void) a, (void) b, (void) c, (void) d;
    volatile int* cancel = ud;
    return *cancel ? 1 : 0;
}

static volatile int never;

static long run(const char* method, const char* url, const char* body, int timeout_s, int family, volatile int* cancel,
                char** out_body, char* err, size_t err_size)
{
    pthread_once(&once, init_curl);
    CURL* c = curl_easy_init();
    if (c == NULL) {
        snprintf(err, err_size, "curl");
        return 0;
    }
    buf_t               buf = {0};
    struct curl_slist*  hl  = NULL;
    char                ebuf[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &buf);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, ebuf);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, (long) timeout_s);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "ngnet");
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress_cb);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, cancel != NULL ? cancel : &never);
    curl_easy_setopt(c, CURLOPT_IPRESOLVE,
                     family == 4 ? CURL_IPRESOLVE_V4 : family == 6 ? CURL_IPRESOLVE_V6 : CURL_IPRESOLVE_WHATEVER);
    if (body != NULL) {
        hl = curl_slist_append(hl, "Content-Type: application/json");
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long) strlen(body));
    }
    if (method != NULL && strcmp(method, "POST") != 0 && strcmp(method, "GET") != 0) {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    } else if (method != NULL && !strcmp(method, "POST") && body == NULL) {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
    }
    CURLcode rc     = curl_easy_perform(c);
    long     status = 0;
    if (rc == CURLE_OK) {
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    } else {
        snprintf(err, err_size, "%s", ebuf[0] ? ebuf : curl_easy_strerror(rc));
    }
    curl_slist_free_all(hl);
    curl_easy_cleanup(c);
    if (out_body != NULL) {
        *out_body = buf.p;
    } else {
        free(buf.p);
    }
    return status;
}

long nghttp_sync(const char* method, const char* url, const char* body, int timeout_s, char** out_body, char* err,
                 size_t err_size, volatile int* cancel)
{
    char local[96];
    if (err == NULL) {
        err      = local;
        err_size = sizeof local;
    }
    err[0] = '\0';
    return run(method, url, body, timeout_s, 0, cancel, out_body, err, err_size);
}

static void* worker(void* arg)
{
    job_t*          j = arg;
    nghttp_result_t r;
    memset(&r, 0, sizeof r);
    r.id   = j->id;
    r.lane = j->req.lane;
    r.tag  = j->req.tag;
    r.status = run(j->method, j->url, j->body, j->req.timeout_s, j->req.family,
                   j->req.abort_on_stop ? &stopping : NULL, &r.body, r.error, sizeof r.error);
    pthread_mutex_lock(&mu);
    if (done_n == done_cap) {
        size_t cap = done_cap ? done_cap * 2 : 16;
        void*  p   = realloc(done, cap * sizeof *done);
        if (p != NULL) {
            done     = p;
            done_cap = cap;
        }
    }
    if (done_n < done_cap) {
        done[done_n++] = r;
    } else {
        free(r.body);
    }
    active--;
    pthread_mutex_unlock(&mu);
    free(j->method);
    free(j->url);
    free(j->body);
    free(j);
    return NULL;
}

uint32_t nghttp_submit(const nghttp_req_t* req)
{
    job_t* j = calloc(1, sizeof *j);
    if (j == NULL) {
        return 0;
    }
    j->req    = *req;
    j->method = strdup(req->method ? req->method : "GET");
    j->url    = strdup(req->url);
    j->body   = req->body ? strdup(req->body) : NULL;
    pthread_mutex_lock(&mu);
    if (active >= 32) { /* never a thread storm */
        pthread_mutex_unlock(&mu);
        free(j->method), free(j->url), free(j->body), free(j);
        return 0;
    }
    j->id = next_id++;
    active++;
    pthread_mutex_unlock(&mu);
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    uint32_t id = j->id;
    if (pthread_create(&t, &a, worker, j) != 0) {
        pthread_mutex_lock(&mu);
        active--;
        pthread_mutex_unlock(&mu);
        free(j->method), free(j->url), free(j->body), free(j);
        id = 0;
    }
    pthread_attr_destroy(&a);
    return id;
}

int nghttp_take(int lane, nghttp_result_t* out)
{
    int found = 0;
    pthread_mutex_lock(&mu);
    for (size_t i = 0; i < done_n; i++) {
        if (done[i].lane == lane) {
            *out = done[i];
            memmove(done + i, done + i + 1, (done_n - i - 1) * sizeof *done);
            done_n--;
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&mu);
    return found;
}

void nghttp_stop(void)
{
    stopping = 1;
}

void nghttp_drain(unsigned ms)
{
    uint64_t until = ngnet_now_ns() + (uint64_t) ms * 1000000ULL;
    for (;;) {
        pthread_mutex_lock(&mu);
        int n = active;
        pthread_mutex_unlock(&mu);
        if (n == 0 || ngnet_now_ns() > until) {
            break;
        }
        ngnet_sleep_ms(10);
    }
    stopping = 0;
}
