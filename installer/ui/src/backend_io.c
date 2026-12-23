/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "backend_io.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

typedef struct qnode {
    char *line;
    struct qnode *next;
} qnode_t;

static FILE *g_to;
static FILE *g_from;
static pid_t g_pid = -1;
static pthread_t g_thr;
static bool g_thr_started;
static bool g_alive = true;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static qnode_t *g_head;
static qnode_t *g_tail;

static void q_push(char *line)
{
    qnode_t *n = calloc(1, sizeof(*n));
    if (!n) {
        free(line);
        return;
    }
    n->line = line;
    pthread_mutex_lock(&g_mu);
    if (!g_tail) {
        g_head = g_tail = n;
    } else {
        g_tail->next = n;
        g_tail = n;
    }
    pthread_mutex_unlock(&g_mu);
}

char *backend_io_pop(void)
{
    pthread_mutex_lock(&g_mu);
    qnode_t *n = g_head;
    if (n) {
        g_head = n->next;
        if (!g_head) {
            g_tail = NULL;
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (!n) {
        return NULL;
    }
    char *line = n->line;
    free(n);
    return line;
}

static void *reader_main(void *arg)
{
    (void)arg;
    char *line = NULL;
    size_t cap = 0;
    while (g_from) {
        ssize_t n = getline(&line, &cap, g_from);
        if (n < 0) {
            break;
        }
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }
        if (n == 0) {
            continue;
        }
        char *copy = strdup(line);
        if (copy) {
            q_push(copy);
        }
    }
    pthread_mutex_lock(&g_mu);
    g_alive = false;
    pthread_mutex_unlock(&g_mu);
    free(line);
    return NULL;
}

static int start_reader(void)
{
    g_alive = true;
    if (pthread_create(&g_thr, NULL, reader_main, NULL) != 0) {
        return -1;
    }
    g_thr_started = true;
    return 0;
}

int backend_io_start_stdio(void)
{
    g_to = stdout;
    g_from = stdin;
    g_pid = -1;
    /* Line-buffer backend writes so the parent sees each NDJSON row. */
    setvbuf(g_to, NULL, _IOLBF, 0);
    return start_reader();
}

int backend_io_start_cmd(const char *cmd)
{
    if (!cmd || !cmd[0]) {
        return -1;
    }
    int to_child[2];
    int from_child[2];
    if (pipe(to_child) != 0 || pipe(from_child) != 0) {
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        dup2(to_child[0], STDIN_FILENO);
        dup2(from_child[1], STDOUT_FILENO);
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    g_pid = pid;
    g_to = fdopen(to_child[1], "w");
    g_from = fdopen(from_child[0], "r");
    if (!g_to || !g_from) {
        return -1;
    }
    setvbuf(g_to, NULL, _IOLBF, 0);
    return start_reader();
}

void backend_io_send_line(const char *json)
{
    if (!json || !g_to) {
        return;
    }
    flockfile(g_to);
    fputs(json, g_to);
    fputc('\n', g_to);
    fflush(g_to);
    funlockfile(g_to);
    fprintf(stderr, "ui→backend %s\n", json);
}

bool backend_io_alive(void)
{
    pthread_mutex_lock(&g_mu);
    bool a = g_alive;
    pthread_mutex_unlock(&g_mu);
    return a;
}

void backend_io_stop(void)
{
    if (g_to && g_to != stdout) {
        fclose(g_to);
        g_to = NULL;
    }
    if (g_from && g_from != stdin) {
        fclose(g_from);
        g_from = NULL;
    }
    if (g_thr_started) {
        pthread_join(g_thr, NULL);
        g_thr_started = false;
    }
    if (g_pid > 0) {
        int st = 0;
        waitpid(g_pid, &st, WNOHANG);
        g_pid = -1;
    }
}
