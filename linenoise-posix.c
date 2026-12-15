/* linenoise-posix.h -- guerrilla line editing library against the idea that a
 * line editing lib needs to be 20,000 lines of C code.
 *
 * You can find the latest source code at:
 *
 *   http://github.com/antirez/linenoise
 *
 * Does a number of crazy assumptions that happen to be true in 99.9999% of
 * the 2010 UNIX computers around.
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
 *
 * ------------------------------------------------------------------------
 */

#include <termios.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <poll.h>
#include "linenoise-core.h"
#include "linenoise-posix.h"

static struct timespec timespec_add_ms(
    const struct timespec ts,
    const int64_t ms)
{
    struct timespec result;
    
    result.tv_sec = ts.tv_sec + ms / 1000;
    result.tv_nsec = ts.tv_nsec + (ms % 1000) * 1000000L;

    if (result.tv_nsec >= 1000000000L) {
        result.tv_sec += 1;
        result.tv_nsec -= 1000000000L;
    } else if (ts.tv_nsec < 0) {
        result.tv_sec -= 1;
        result.tv_nsec += 1000000000L;
    }
    return result;
}

struct linenoiseCondition {
    struct timespec epoch;
    struct timespec next;
    int period_ms;
} condition;

struct linenoiseReaderWriterContext {
    FILE *input;
    FILE *output;
    struct {
        int in_use;
        struct termios orig;
        struct termios raw;
    } termios;
};

static int linenoisePosixReader(
    struct linenoiseReaderWriterContext *context,
    uint8_t *buf,
    int count,
    struct linenoiseCondition *condition)
{
    int fd=fileno(context->input);
    if (condition != NULL) {
        /*
          struct pollfd fds[1] = {
          .fd=fileno(context->input),
          .events=POLLIN };
          poll(fds, 1, */
    }
    return read(fd, buf, count);
}

static int linenoisePosixWriter(
    struct linenoiseReaderWriterContext *context,
    const uint8_t *buf,
    int count,
    struct linenoiseCondition *condition)
{
    int fd=fileno(context->output);
    if (condition != NULL) {
        /*
          struct pollfd fds[1] = {
          .fd=fileno(context->input),
          .events=POLLIN };
          poll(fds, 1, */
    }
    int err = write(fd, buf, count);
    //fprintf(stderr, "Wrote %d %s -> %d\n", count, buf, err);
    return err;
}

static void linenoisePosixCreate(
    struct linenoiseReaderWriterContext *context,
    struct linenoiseState *ls)
{
    (void)ls;
    int fd = fileno(context->input);
        
    //fprintf(stderr, "\r%s %p %p)\n", __FUNCTION__, context, ls);
    /* Test mode: when LINENOISE_ASSUME_TTY is set, skip terminal setup.
     * This allows testing via pipes without a real terminal. */
    context->termios.in_use = 0;
    if (getenv("LINENOISE_ASSUME_TTY")) goto out;
    if (!isatty(fd)) goto out;
    if (tcgetattr(fd, &context->termios.orig) == -1) goto out;
    context->termios.in_use = 1;
    context->termios.raw = context->termios.orig;  /* modify the original mode */
    /* input modes: no break, no CR to NL, no parity check, no strip char,
     * no start/stop output control. */
    context->termios.raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    /* output modes - disable post processing */
    context->termios.raw.c_oflag &= ~(OPOST);
    /* control modes - set 8 bit chars */
    context->termios.raw.c_cflag |= (CS8);
    /* local modes - choing off, canonical off, no extended functions,
     * no signal chars (^Z,^C) */
    context->termios.raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    /* control chars - set return condition: min number of bytes and timer.
     * We want read to return every single byte, without timeout. */
    context->termios.raw.c_cc[VMIN] = 1; /* 1 byte */
    context->termios.raw.c_cc[VTIME] = 0; /* no timer */
out:
}    

static void linenoisePosixDestroy(
    struct linenoiseReaderWriterContext *context,
    struct linenoiseState *ls)
{
    int fd = fileno(context->input);
    (void)ls;

    //fprintf(stderr, "\r%s %p %p)\n", __FUNCTION__, context, ls);
    if (context->termios.in_use) {
        tcsetattr(fd,TCSAFLUSH,&context->termios.orig);
        /* Leave bracketed paste mode when leaving raw mode. */
        linenoiseWrite(ls, "\x1b[?2004l", 8);
    }
}    

static void linenoisePosixEnter(
    struct linenoiseReaderWriterContext *context,
    struct linenoiseState *ls)
{
    int fd = fileno(context->input);
    (void)ls;

    //fprintf(stderr, "\r%s %p %p)\n", __FUNCTION__, context, ls);
    if (context->termios.in_use) {
        tcsetattr(fd,TCSAFLUSH,&context->termios.raw);
        /* Ask the terminal to wrap paste input between ESC[200~ and ESC[201~. */
        linenoiseWrite(ls, "\x1b[?2004h", 8);
    }
}

static void linenoisePosixLeave(
    struct linenoiseReaderWriterContext *context,
    struct linenoiseState *ls)
{
    int fd = fileno(context->input);
    (void)ls;
    //fprintf(stderr, "\r%s %p %p)\n", __FUNCTION__, context, ls);
    if (context->termios.in_use) {
        tcsetattr(fd,TCSAFLUSH,&context->termios.orig);
        /* Leave bracketed paste mode when leaving raw mode. */
        linenoiseWrite(ls, "\x1b[?2004l", 8);
    }
}    

/*
  struct linenoiseCondition *condition = &result.context->condition;
        condition->period_ms = args.period_ms;
        clock_gettime(CLOCK_REALTIME, &condition->epoch);
        condition->next = timespec_add_ms(condition->epoch,
                                          condition->period_ms);
*/

struct linenoiseReaderWriter linenoisePosixReaderWriter(
    struct linenoisePosixReaderWriter args)
{
    (void) timespec_add_ms;
    struct linenoiseReaderWriter result;
    result.context = malloc(sizeof(*result.context));
    if (result.context) {
        result.context->input = args.input;
        result.context->output = args.output;
    }
    result.reader = linenoisePosixReader;
    result.writer = linenoisePosixWriter;
    result.create = linenoisePosixCreate;
    result.destroy = linenoisePosixDestroy;
    result.enter = linenoisePosixEnter;
    result.leave = linenoisePosixLeave;
    return result;
}
