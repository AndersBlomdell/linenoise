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
struct linenoiseEditResult {
    enum linenoiseEditResultState {
        LINENOISE_EDIT_DONE = 0x01,
        LINENOISE_EDIT_READ_PENDING = 0x02,
        LINENOISE_EDIT_WRITE_PENDING = 0x04,
        LINENOISE_EDIT_EXIT = 0x8
    } state;
    const char *data;
};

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
    uint8_t *read_buffer;
    size_t read_buffer_length;
    size_t read_buffer_length_max;
    /* Pass EITHER write_buffer and write_buffer_length
     * OR write_buffer_length_max */
    uint8_t *write_buffer;
    size_t write_buffer_length;
    size_t write_buffer_length_max;
    struct linenoiseReaderWriter readerWriter;
};
struct linenoiseState *linenoiseCreate(struct linenoiseCreate);
void linenoiseDestroy(struct linenoiseState *);
volatile const struct linenoiseEditResult *linenoiseEditUntil(
    struct linenoiseState *,
    struct linenoiseCondition *);
void linenoiseHide(struct linenoiseState *); /* TODO: do we need this */
void linenoiseShow(struct linenoiseState *); /* TODO: do we need this */
int linenoiseWrite(struct linenoiseState *ls, const void *buf, size_t count);

/* Other utilities. */
void linenoiseClearScreen(struct linenoiseState *);
void linenoiseSetMultiLine(struct linenoiseState *, int);
void linenoiseMaskModeEnable(struct linenoiseState *);
void linenoiseMaskModeDisable(struct linenoiseState *);

#ifdef __cplusplus
}
#endif

#endif /* __LINENOISE_H */
