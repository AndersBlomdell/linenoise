/* linenoise-core.h -- VERSION 1.0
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

#ifndef __LINENOISE_CORE_H
#define __LINENOISE_CORE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h> /* For size_t. */
#include <stdint.h>
#include "linenoise-completions.h"
#include "linenoise-history.h"

extern const char *linenoiseEditMore;

/* The linenoiseState structure represents the state during line editing.
 * We pass this state to functions implementing specific editing
 * functionalities. */
struct linenoiseState;
struct linenoiseCondition;
struct linenoiseReaderWriterContext;
                                                                                 
typedef int (linenoiseReadCharsUntil)(
    struct linenoiseReaderWriterContext *context,
    uint8_t *buf,
    int count,
    struct linenoiseCondition *condition);

typedef int (linenoiseWriteCharsUntil)(
    struct linenoiseReaderWriterContext *context,
    const uint8_t *buf,
    int count,
    struct linenoiseCondition *condition);

typedef void (linenoiseReaderWriterHook)(
    struct linenoiseReaderWriterContext *context,
    struct linenoiseState *ls);

struct linenoiseReaderWriter {
    struct linenoiseReaderWriterContext *context;
    linenoiseReadCharsUntil *reader;
    linenoiseWriteCharsUntil *writer;
    linenoiseReaderWriterHook *create;
    linenoiseReaderWriterHook *destroy;
    linenoiseReaderWriterHook *enter;
    linenoiseReaderWriterHook *leave;
};

/* Non blocking API. */
struct linenoiseCreate {
    const char *prompt;
    int columns;
    /* Pass EITHER read_buffer and read_buffer_length
     * OR read_buffer_length_max */
    char *read_buffer;
    size_t read_buffer_length;
    size_t read_buffer_length_max;
    /* Pass EITHER write_buffer and write_buffer_length
     * OR write_buffer_length_max */
    char *write_buffer;
    size_t write_buffer_length;
    size_t write_buffer_length_max;
    struct linenoiseReaderWriter readerWriter;
};
struct linenoiseState *linenoiseCreate(struct linenoiseCreate);
const char *linenoiseEditUntil(struct linenoiseState *,
                               struct linenoiseCondition *);
void linenoiseDestroy(struct linenoiseState *);
int linenoiseEditStart(struct linenoiseState *l, int stdin_fd, int stdout_fd, char *buf, size_t buflen, const char *prompt);
const char *linenoiseEditFeed(struct linenoiseState *l);
void linenoiseEditStop(struct linenoiseState *l);
void linenoiseHide(struct linenoiseState *l);
void linenoiseShow(struct linenoiseState *l);

/* Blocking API. */
const char *linenoise(const char *prompt);
void linenoiseFree(const char *ptr);

/* History API. */
int linenoiseHistoryAdd(const char *line);
int linenoiseHistorySetMaxLen(int len);
int linenoiseHistorySave(const char *filename);
int linenoiseHistoryLoad(const char *filename);

/* Other utilities. */
void linenoiseClearScreen(struct linenoiseState *l);
void linenoiseSetMultiLine(int ml);
void linenoisePrintKeyCodes(void);
void linenoiseMaskModeEnable(void);
void linenoiseMaskModeDisable(void);

#ifdef __cplusplus
}
#endif

#endif /* __LINENOISE_H */
