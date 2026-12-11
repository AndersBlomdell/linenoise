/* linenoise-state.h -- VERSION 1.0
 *
 * Guerrilla line editing library against the idea that a line editing lib
 * needs to be 20,000 lines of C code.
 *
 * See linenoise.c for more information.
 *
 * ------------------------------------------------------------------------
 *
 * Copyright (c) 2010-2023, Salvatore Sanfilippo <antirez at gmail dot com>
 * Copyright (c) 2010-2013, Pieter Noordhuis <pcnoordhuis at gmail dot com>
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *  *  Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *
 *  *  Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#ifndef __LINENOISE_INTERNAL_H
#define __LINENOISE_INTERNAL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h> /* For size_t. */
#include "linenoise-core.h"

#define PASTE_FOLD_CONTEXT 8                // Context chars kept around genericfolds.

#define LINENOISE_MAX_FOLDS 16
#define REFRESH_CLEAN (1<<0)    // Clean the old prompt from the screen
#define REFRESH_WRITE (1<<1)    // Rewrite the prompt on the screen.
#define REFRESH_ALL (REFRESH_CLEAN|REFRESH_WRITE) // Do both.

struct linenoiseBuffer {
    uint8_t *buf;
    int start;
    int end;
    int length;
    int length_max;
};

/* The linenoiseState structure represents the state during line editing.
 * We pass this state to functions implementing specific editing
 * functionalities. */
struct linenoiseState {
    /* Read state machine */
    enum linenoiseCurrentState {
        IDLE,
        READ_START,
        UTF8,
        ESCAPE,
        ESCAPE_CSI,
        ESCAPE_PAR,
        ESCAPE_INT,
        READ_DONE,
        WRITE_START,
        WRITE_DONE,
        RESULT,
        EXIT
    } state;
    struct linenoiseReaderWriter reader_writer;
    uint16_t readahead;
    struct {
        uint8_t buf[4];
        int pos;
        int length;
    } code_point;
    struct {
        uint8_t buf[20];
        int pos;
        int length;
    } command;
    struct linenoiseBuffer write;
    int bracketed_paste; /* ANSI bracketed paste, commands are ignored */ 
    int brack_start;
    int maskmode; /* Show "***" instead of input. For passwords. */
    int mlmode;  /* Multi line mode. Default is single line. */
    
    /* TODO: Original stuff */
    int in_completion;  /* The user pressed TAB and we are now in completion
                         * mode, so input is handled by completeLine(). */
    size_t completion_idx; /* Index of next completion to propose. */
    int ifd;            /* Terminal stdin file descriptor. */
    int ofd;            /* Terminal stdout file descriptor. */
    char *buf;          /* Edited line buffer. */
    size_t buflen;      /* Edited line buffer size. */
    size_t buflen_max;  /* Max buffer size, or 0 if fixed. */
    const char *prompt; /* Prompt to display. */
    size_t plen;        /* Prompt length. */
    size_t pos;         /* Current cursor position. */
    size_t oldpos;      /* Previous refresh cursor position. */
    size_t len;         /* Current edited line length. */
    size_t cols;        /* Number of columns in terminal. */
    size_t oldrows;     /* Rows used by last refrehsed line (multiline mode) */
    int oldrpos;        /* Cursor row from last refresh (for multiline clearing). */
    int history_index;  /* The history index we are currently editing. */
    int fold_count;    /* Number of folded ranges. */
    size_t fold_start[LINENOISE_MAX_FOLDS]; /* Folded range start offsets. */
    size_t fold_end[LINENOISE_MAX_FOLDS];   /* Folded range end offsets. */
};

/* A fold is a display-only replacement for a range in l->buf. The edited
 * buffer always keeps the real bytes; refresh code asks linenoiseRenderBuffer()
 * for a temporary printable version plus the cursor position inside it. */
struct linenoiseFold {
    size_t start;
    size_t end;
    char display[64];
    size_t displaylen;
};

/* TODO: remove check begin */
struct linenoiseCompletions;
int linenoiseCompleteLine(struct linenoiseState *ls, int keypressed);
void linenoiseRefreshLineWithCompletion(struct linenoiseState *ls, struct linenoiseCompletions *lc, int flags);
void linenoiseBeep(struct linenoiseState *);
void linenoiseRefreshLineWithFlags(struct linenoiseState *l, int flags);
void linenoiseRefreshLine(struct linenoiseState *l);
void linenoiseFoldClear(struct linenoiseState *l);
int linenoiseEditGrow(struct linenoiseState *l, size_t needed);
void linenoiseFoldSetRenderedText(struct linenoiseFold *f, const char *buf);
void linenoiseFoldAdd(struct linenoiseState *l, size_t start, size_t end);
int linenoiseShouldFoldText(const char *buf, size_t len);
int linenoiseBuildHistoryFold(struct linenoiseState *l, struct linenoiseFold *f);
/* TODO: remove check end */

#ifdef __cplusplus
}
#endif

#endif /* __LINENOISE_INTERNAL_H */
