#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include "linenoise-internal.h"
#include "linenoise-history.h"

/* ================================ History ================================= */

#define LINENOISE_DEFAULT_HISTORY_MAX_LEN 100
static int history_max_len = LINENOISE_DEFAULT_HISTORY_MAX_LEN;
int linenoise_history_len = 0;
char **linenoise_history = NULL;

/* Read a newline-terminated record from fp with no fixed-size stack buffer.
 * Used for non-tty input, unsupported terminals, and history loading. */
static char *linenoiseReadLine(FILE *fp, int *err) {
    char *line = NULL;
    size_t len = 0, cap = 0;

    if (err) *err = 0;

    while(1) {
        if (len+1 >= cap) {
            size_t newcap = cap ? cap*2 : 16;
            char *oldval = line;
            if (newcap <= cap) {
                free(line);
                if (err) *err = 1;
                errno = ENOMEM;
                return NULL;
            }
            line = realloc(line,newcap);
            if (line == NULL) {
                if (oldval) free(oldval);
                if (err) *err = 1;
                return NULL;
            }
            cap = newcap;
        }
        int c = fgetc(fp);
        if (c == EOF || c == '\n') {
            if (c == EOF && len == 0) {
                free(line);
                return NULL;
            } else {
                line[len] = '\0';
                return line;
            }
        } else {
            line[len] = c;
            len++;
        }
    }
}

/* Free the history, but does not reset it. Only used when we have to
 * exit() to avoid memory leaks are reported by valgrind & co. */
static void freeHistory(void) {
    if (linenoise_history) {
        int j;

        for (j = 0; j < linenoise_history_len; j++)
            free(linenoise_history[j]);
        free(linenoise_history);
    }
}

/* At exit we'll try to fix the terminal to the initial conditions. */
void linenoiseHistoryAtExit(void) {
    freeHistory();
}

/* Substitute the currently edited line with the next or previous history
 * entry as specified by 'dir'. */
void linenoiseEditHistoryNext(struct linenoiseState *l, int dir) {
    if (linenoise_history_len > 1) {
        const char *src;
        size_t len;
        struct linenoiseFold f;

        /* Update the current history entry before to
         * overwrite it with the next one. */
        free(linenoise_history[linenoise_history_len - 1 - l->history_index]);
        linenoise_history[linenoise_history_len - 1 - l->history_index] = strdup(l->buf);
        /* Show the new entry */
        l->history_index += (dir == LINENOISE_HISTORY_PREV) ? 1 : -1;
        if (l->history_index < 0) {
            l->history_index = 0;
            return;
        } else if (l->history_index >= linenoise_history_len) {
            l->history_index = linenoise_history_len-1;
            return;
        }

        /* Copy the selected history entry into the edit buffer. With the
         * fixed-buffer API, truncate the entry if it does not fit. */
        src = linenoise_history[linenoise_history_len - 1 - l->history_index];
        len = strlen(src);
        if (linenoiseEditGrow(l,len) == -1 && len > l->buflen)
            len = l->buflen;
        memcpy(l->buf,src,len);
        l->buf[len] = '\0';
        l->len = l->pos = len;
        linenoiseFoldClear(l);

        /* History stores the real text, but not the original paste ranges.
         * If the recalled entry needs folding, create one display fold now
         * so text typed after recall remains outside the folded range. */
        if (linenoiseBuildHistoryFold(l,&f))
            linenoiseFoldAdd(l,f.start,f.end);
        linenoiseRefreshLine(l);
    }
}


/* This is the API call to add a new entry in the linenoise history.
 * It uses a fixed array of char pointers that are shifted (memmoved)
 * when the history max length is reached in order to remove the older
 * entry and make room for the new one, so it is not exactly suitable for huge
 * histories, but will work well for a few hundred of entries.
 *
 * Using a circular buffer is smarter, but a bit more complex to handle. */
int linenoiseHistoryAdd(const char *line) {
    char *linecopy;

    if (history_max_len == 0) return 0;

    /* Initialization on first call. */
    if (linenoise_history == NULL) {
        linenoise_history = malloc(sizeof(char*)*history_max_len);
        if (linenoise_history == NULL) return 0;
        memset(linenoise_history,0,(sizeof(char*)*history_max_len));
    }

    /* Don't add duplicated lines. */
    if (linenoise_history_len && !strcmp(linenoise_history[linenoise_history_len-1], line)) return 0;

    /* Add an heap allocated copy of the line in the history.
     * If we reached the max length, remove the older line. */
    linecopy = strdup(line);
    if (!linecopy) return 0;
    if (linenoise_history_len == history_max_len) {
        free(linenoise_history[0]);
        memmove(linenoise_history,linenoise_history+1,sizeof(char*)*(history_max_len-1));
        linenoise_history_len--;
    }
    linenoise_history[linenoise_history_len] = linecopy;
    linenoise_history_len++;
    return 1;
}

/* Set the maximum length for the history. This function can be called even
 * if there is already some history, the function will make sure to retain
 * just the latest 'len' elements if the new history length value is smaller
 * than the amount of items already inside the history. */
int linenoiseHistorySetMaxLen(int len) {
    char **new;

    if (len < 1) return 0;
    if (linenoise_history) {
        int tocopy = linenoise_history_len;

        new = malloc(sizeof(char*)*len);
        if (new == NULL) return 0;

        /* If we can't copy everything, free the elements we'll not use. */
        if (len < tocopy) {
            int j;

            for (j = 0; j < tocopy-len; j++) free(linenoise_history[j]);
            tocopy = len;
        }
        memset(new,0,sizeof(char*)*len);
        memcpy(new,linenoise_history+(linenoise_history_len-tocopy), sizeof(char*)*tocopy);
        free(linenoise_history);
        linenoise_history = new;
    }
    history_max_len = len;
    if (linenoise_history_len > history_max_len)
        linenoise_history_len = history_max_len;
    return 1;
}

/* Save the history in the specified file. On success 0 is returned
 * otherwise -1 is returned. */
int linenoiseHistorySave(const char *filename) {
    mode_t old_umask = umask(S_IXUSR|S_IRWXG|S_IRWXO);
    FILE *fp;
    int j;

    fp = fopen(filename,"w");
    umask(old_umask);
    if (fp == NULL) return -1;
    fchmod(fileno(fp),S_IRUSR|S_IWUSR);
    for (j = 0; j < linenoise_history_len; j++) {
        char *p = linenoise_history[j];
        /* Keep the history file newline-separated: embedded newlines in an
         * entry are stored as CR and converted back by linenoiseHistoryLoad(). */
        while (*p) {
            fputc(*p == '\n' ? '\r' : *p, fp);
            p++;
        }
        fputc('\n', fp);
    }
    fclose(fp);
    return 0;
}

/* Load the history from the specified file. If the file does not exist
 * zero is returned and no operation is performed.
 *
 * If the file exists and the operation succeeded 0 is returned, otherwise
 * on error -1 is returned. */
int linenoiseHistoryLoad(const char *filename) {
    FILE *fp = fopen(filename,"r");
    char *buf;
    int err = 0;

    if (fp == NULL) return -1;

    while ((buf = linenoiseReadLine(fp,&err)) != NULL) {
        size_t j;

        /* Rebuild embedded newlines that were saved as CR. */
        for (j = 0; buf[j]; j++) {
            if (buf[j] == '\r') buf[j] = '\n';
        }
        linenoiseHistoryAdd(buf);
        free(buf);
    }
    if (err || ferror(fp)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    return 0;
}
