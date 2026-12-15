#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include "linenoise-core.h"
#include "linenoise-keycodes.h"
#include "linenoise-posix.h"

void completion(const uint8_t *buf, linenoiseCompletions *lc) {
    if (buf[0] == 'h') {
        linenoiseAddCompletion(lc,"hello");
        linenoiseAddCompletion(lc,"hello there");
    }
}

char *hints(const uint8_t *buf, int *color, int *bold) {
    if (!strcasecmp((char *)buf,"hello")) {
        *color = 35;
        *bold = 0;
        return " World";
    }
    return NULL;
}

int main(int argc, char **argv) {
    volatile const struct linenoiseEditResult *edit_result;
    char *prgname = argv[0];
    int async = 0;
    const char *prompt = "hello> ";
    uint8_t rbuf[400];
    uint8_t wbuf[400];
    (void) async;
    int multiline = 0;
    
    /* Parse options, with --multiline we enable multi line editing. */
    while(argc > 1) {
        argc--;
        argv++;
        if (!strcmp(*argv,"--multiline")) {
            multiline = 1;
            printf("Multi-line mode enabled.\n");
        } else if (!strcmp(*argv,"--keycodes")) {
            linenoisePrintKeyCodes();
            exit(0);
        } else if (!strcmp(*argv,"--async")) {
            async = 1;
        } else if (!strcmp(*argv,"--ansi-prompt")) {
            /* "red" in red, "green" in green, then "> " in default color.
             * Visible width is 10 columns; the raw string contains ANSI
             * CSI escape sequences that must be treated as zero-width. */
            prompt = "\x1b[31mred\x1b[32mgreen\x1b[0m> ";
        } else {
            fprintf(stderr, "Usage: %s [--multiline] [--keycodes] [--async] [--ansi-prompt]\n", prgname);
            exit(1);
        }
    }

    /* Set the completion callback. This will be called every time the
     * user uses the <tab> key. */
    linenoiseSetCompletionCallback(completion);
    linenoiseSetHintsCallback(hints);

    /* Load history from file. The history file is just a plain text file
     * where entries are separated by newlines. */
    linenoiseHistoryLoad("history.txt"); /* Load the history at startup */

    struct linenoiseState *ls = linenoiseCreate(
        (struct linenoiseCreate) {
            .prompt=prompt,
            .columns=80,
            .read_buffer=rbuf,
            .read_buffer_length=sizeof(rbuf),
            .write_buffer=wbuf,
            .write_buffer_length=sizeof(wbuf),
            .readerWriter=linenoisePosixReaderWriter(
                (struct linenoisePosixReaderWriter) {
                    .input=stdin,
                    .output=stdout}),
        });
    linenoiseSetMultiLine(ls, multiline);

    for (;;) {
        edit_result = linenoiseEditUntil(ls, NULL);
        //fprintf(stderr, "GOT: %p\n", line);
        if (edit_result->state == LINENOISE_EDIT_EXIT) break;
        // linenoiseHide(ls);
        // printf("Async output %d.\n", counter++);
        // linenoiseShow(ls);
        if (edit_result->state == LINENOISE_EDIT_DONE) {
            const char *line = edit_result->data;
            /* Do something with the string. */
            if (line[0] != '\0' && line[0] != '/') {
                printf("echo: '%s'\n", line);
                linenoiseHistoryAdd(line); /* Add to the history. */
                linenoiseHistorySave("history.txt"); /* Save the history on disk. */
            } else if (!strncmp(line,"/historylen",11)) {
                /* The "/historylen" command will change the history len. */
                int len = atoi(line+11);
                linenoiseHistorySetMaxLen(len);
            } else if (!strncmp(line, "/mask", 5)) {
                linenoiseMaskModeEnable(ls);
            } else if (!strncmp(line, "/unmask", 7)) {
                linenoiseMaskModeDisable(ls);
            } else if (line[0] == '/') {
                printf("Unreconized command: %s\n", line);
            }
        }
    }
    //fprintf(stderr, "DONE: %p\n", line);
    linenoiseDestroy(ls);
    return 0;
}
